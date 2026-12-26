/* HidroponikESP32_V2 — Firmware Generasi Baru (Kompatibel 100% PCB 100x100, NVS 52-byte & Firebase v1)
 * Board  : ESP32 Dev Module (ESP32 Arduino Core 3.3.x), Partition Scheme: Minimal SPIFFS (1.9MB APP with OTA/190KB SPIFFS), Erase All Flash: Disabled
 * Fitur V2:
 *  - Quiet-Window Sampling (QUIET_SAMPLE_R5=true) untuk setup 1 PSU: jeda R5 20 dtk tiap 3 menit & akhir MIX/WARMUP
 *    agar pembacaan pH & TDS bersih dari gangguan motor 12V, tanpa salah dosing pH Up.
 *  - Filter ADS1115 10 sampel @ 24 ms (12 siklus penuh 50 Hz PLN) + trimmed-mean 8 tengah (tolak 50/100 Hz 97,6%).
 *  - Anti-spike EMA (konfirmasi 2 sampel sebelum snap) + debounce glitch I2C ADS1115 + pembaca DHT22 IRAM toleran glitch.
 *  - ArduinoOTA Wi-Fi aman (password di secrets.h, otomatis paksa semua relay OFF & jeda WDT saat flashing).
 *  - LCD 1602 pintar (pH:CAL / TDS:CAL, UKUR TENANG..., auto-recovery I2C), Watchdog 15 dtk, HTTP Keep-Alive.
 *  - Kontrol Dosing TinyML On-Device: MLP Neural Network (4->12->8->1) + Uncertainty-Aware MPC + Online 1D RLS.
 *  - Mode Siklus DFT adaptif siang/malam (DFT_CYCLE_ENABLED=true): siang 15 mnt ON/15 mnt OFF, malam 15 mnt ON/45 mnt OFF.
 *  - Proteksi anti-dosing-sia-sia (3x dosing gagal/berlawanan arah otomatis mengunci dosing di DOSE LIMIT).
 *  - Diagnostik Serial lokal: INFO / STATUS, QUIET:1 / QUIET:0, DFT:1 / DFT:0, MLPH:6.8:0.8, MLTDS:800:1.5.
 */
#include <Arduino.h>
#include <esp_system.h>
#include <esp_task_wdt.h>
#include <string.h>
#include <time.h>
#include "controller.h"
#include "hardware.h"
#include "shared.h"
#include "cloud.h"
#include "dosing_diagnostics.h"

#if !defined(CONFIG_IDF_TARGET_ESP32) || CONFIG_FREERTOS_UNICORE
#error "Firmware requires the classic dual-core ESP32 (ESP32 Dev Module)."
#endif

static hydro::Controller controller;
static hydro::Sensors sensors;
static_assert(sizeof(StackType_t) == 1, "ESP-IDF task stack depth is in bytes");
constexpr uint32_t CONTROL_STACK_BYTES = 8192;
constexpr uint32_t CLOUD_STACK_BYTES   = 16384;

static int8_t currentLocalHour(const shared::NetworkStatus& net) {
  if (!net.ntp) return -1;
  const time_t epoch = time(nullptr);
  if (epoch < 1704067200L) return -1;
  const int64_t localSec = static_cast<int64_t>(epoch) +
                           static_cast<int64_t>(config::LOCAL_TZ_OFFSET_HOURS) * 3600LL;
  int64_t secOfDay = localSec % 86400LL;
  if (secOfDay < 0) secOfDay += 86400LL;
  return static_cast<int8_t>(secOfDay / 3600LL);
}

static void printDiagnostics(const hydro::Snapshot& snap, const shared::NetworkStatus& net) {
  const auto& s = snap.settings;
  const float slopeMv = (s.ph4V - s.ph7V) / (config::CAL_PH7_VALUE - config::CAL_PH4_VALUE) * 1000.0f;
  const int8_t hourWib = currentLocalHour(net);
  Serial.println("================ INFO HIDROPONIK ESP32 V2 ================");
  Serial.printf("Reset=%s | Heap=%lu B (min=%lu B) | LCD=0x%02X | Quiet=%u | DFT=%u\n",
                hardware::resetReasonName(),
                static_cast<unsigned long>(ESP.getFreeHeap()),
                static_cast<unsigned long>(ESP.getMinFreeHeap()),
                hardware::lcdI2cAddress(),
                controller.quietMode() ? 1u : 0u,
                controller.dftCycleMode() ? 1u : 0u);
  Serial.printf("Target: pH=%.2f TDS=%.0f ppm | State=%s | R5=%u | QuietNow=%u | DftRest=%u(%lum) | FaultLock=%u\n",
                s.spPh, s.spTds, snap.state, snap.relay[4] ? 1u : 0u,
                snap.quietSampling ? 1u : 0u, snap.dftResting ? 1u : 0u,
                static_cast<unsigned long>((snap.dftRemaining + 59) / 60),
                controller.doseFaultLocked() ? 1u : 0u);
  Serial.printf("Kalibrasi pH: pts=%lu ph7V=%.3f V ph4V=%.3f V (slope=%.1f mV/pH)\n",
                static_cast<unsigned long>(s.phPoints), s.ph7V, s.ph4V, slopeMv);
  Serial.printf("Kalibrasi TDS: cal=%lu tdsK=%.4f | Pompa mL/10s: %.1f, %.1f, %.1f, %.1f\n",
                static_cast<unsigned long>(s.tdsCalibrated), s.tdsK,
                s.pumpMl10[0], s.pumpMl10[1], s.pumpMl10[2], s.pumpMl10[3]);
  Serial.printf("TinyML (MLP 4-12-8-1 + MPC + RLS): alpha pH+=%.2f(n=%u) pH-=%.2f(n=%u) AB=%.2f(n=%u)\n",
                controller.tinymlPhUp().alpha, static_cast<unsigned>(controller.tinymlPhUp().observations),
                controller.tinymlPhDown().alpha, static_cast<unsigned>(controller.tinymlPhDown().observations),
                controller.tinymlTds().alpha, static_cast<unsigned>(controller.tinymlTds().observations));
  Serial.printf("Cloud: wifi=%u NTP=%u(jam=%d) ready=%u HTTP=%d dropped=%lu | IP=%s | OTA=%s\n",
                net.wifi ? 1u : 0u, net.ntp ? 1u : 0u, static_cast<int>(hourWib), net.ready ? 1u : 0u,
                net.http, static_cast<unsigned long>(snap.eventsDropped + net.dropped),
                net.ip[0] ? net.ip : "-",
                net.otaReady ? config::OTA_HOSTNAME : "OFF");
  Serial.println("Perintah Serial lokal: INFO | QUIET:1/0 | DFT:1/0 | MLPH:6.97:45 | MLTDS:850:10");
  Serial.println("==========================================================");
}

static bool handleLocalSerial(const char* input) {
  if (!strcmp(input, "INFO") || !strcmp(input, "STATUS")) {
    const hydro::Snapshot snap = controller.snapshot(hardware::monotonicMs());
    shared::NetworkStatus net{};
    xQueuePeek(shared::network, &net, 0);
    printDiagnostics(snap, net);
    return true;
  }
  if (!strcmp(input, "QUIET:1") || !strcmp(input, "QUIET:0")) {
    const bool enable = input[6] == '1';
    controller.setQuietMode(enable, hardware::monotonicMs());
    Serial.printf("[CFG] Quiet-Window Sampling R5 = %s\n", enable ? "ON (1 PSU)" : "OFF (2 PSU)");
    return true;
  }
  if (!strcmp(input, "DFT:1") || !strcmp(input, "DFT:0")) {
    const bool enable = input[4] == '1';
    controller.setDftCycleMode(enable, hardware::monotonicMs());
    Serial.printf("[CFG] Mode Siklus DFT R5 = %s\n",
                  enable ? "ON (Siang 15/15m, Malam 15/45m)" : "OFF (Kontinu 24 jam)");
    return true;
  }
  char response[64];
  int length = 0;
  if (!dosing_diagnostics::formatResponse(input, response, sizeof(response), length)) return false;
  if (length > 0 && length < static_cast<int>(sizeof(response)) && Serial.availableForWrite() >= length) {
    Serial.write(reinterpret_cast<const uint8_t*>(response), static_cast<size_t>(length));
  }
  return true;
}

static void execute(const hydro::Command& command) {
  controller.command(command, hardware::monotonicMs());
  if (controller.takeFilterReset()) hardware::resetFilters();
  hydro::Snapshot snap = controller.snapshot(hardware::monotonicMs());
  hardware::writeRelays(snap.relay);
  if (controller.takeDirty()) {
    if (!hardware::save(controller.settings())) controller.persistenceFailed(hardware::monotonicMs());
    else controller.confirmSaved(hardware::monotonicMs());
    snap = controller.snapshot(hardware::monotonicMs());
    hardware::writeRelays(snap.relay);
  }
  bool r5Requested = false;
  if (controller.takePumpStateDirty(r5Requested)) {
    hardware::savePumpResume(r5Requested);
  }
  if (command.fromCloud) xQueueOverwrite(shared::acknowledgements, &snap);
  Serial.printf("[CMD] %s: %s\n", snap.lastCommand, snap.commandStatus);
}

static void serialInput() {
  static char input[hydro::COMMAND_SIZE];
  static size_t length = 0;
  static bool overflow = false;
  for (unsigned count = 0; count < 32 && Serial.available(); ++count) {
    const int c = Serial.read();
    if (c == '\r') continue;
    if (c == '\n') {
      if (overflow) Serial.println("[CMD] Ditolak: perintah terlalu panjang");
      else if (length) {
        input[length] = 0;
        if (!handleLocalSerial(input)) {
          hydro::Command command;
          hydro::parseCommand(input, command);
          execute(command);
        }
      }
      length = 0; overflow = false;
    } else if (!overflow) {
      if (length + 1 < sizeof(input)) input[length++] = static_cast<char>(c);
      else overflow = true;
    }
  }
}

static void controlTask(void*) {
  Serial.begin(config::SERIAL_BAUD);
  esp_task_wdt_config_t wdtCfg{};
  wdtCfg.timeout_ms = config::WDT_TIMEOUT_MS;
  wdtCfg.idle_core_mask = 0;
  wdtCfg.trigger_panic = true;
  if (esp_task_wdt_reconfigure(&wdtCfg) == ESP_ERR_INVALID_STATE) {
    esp_task_wdt_init(&wdtCfg);
  }
  esp_task_wdt_add(nullptr);

  hydro::Settings settings;
  const bool restored = hardware::load(settings);
  const bool resumeR5 = config::AUTO_RESUME_R5_ON_BOOT && hardware::loadPumpResume();
  hardware::beginSensors();
  hardware::beginLcd();
  controller.begin(settings, hardware::monotonicMs(), shared::captureEvent, nullptr,
                   resumeR5, config::QUIET_SAMPLE_R5, config::DFT_CYCLE_ENABLED);
  hardware::writeRelays(controller.snapshot(hardware::monotonicMs()).relay);

  Serial.printf("[BOOT] HidroponikESP32 V2 | rst=%s | NVS=%s | LCD=0x%02X | WDT=%lus | R5=%s | Quiet=%u | DFT=%u | heap=%lu\n",
                hardware::resetReasonName(),
                restored ? "valid" : "defaults",
                hardware::lcdI2cAddress(),
                static_cast<unsigned long>(config::WDT_TIMEOUT_MS / 1000),
                controller.snapshot(hardware::monotonicMs()).relay[4] ? "AUTO-ON" : "OFF",
                controller.quietMode() ? 1u : 0u,
                controller.dftCycleMode() ? 1u : 0u,
                static_cast<unsigned long>(ESP.getFreeHeap()));

  uint64_t lastLog = 0;
  TickType_t wake = xTaskGetTickCount();
  for (;;) {
    esp_task_wdt_reset();
    if (shared::otaPauseRequested()) {
      hardware::safeOutputs();
      shared::setControlPausedForOta(true);
      while (shared::otaPauseRequested()) {
        esp_task_wdt_reset();
        hardware::safeOutputs();
        vTaskDelay(pdMS_TO_TICKS(50));
      }
      // If OTA aborted without reboot, clear any interrupted dosing/test state before resuming.
      controller.abortForOta(hardware::monotonicMs());
      if (controller.takeFilterReset()) hardware::resetFilters();
      hardware::writeRelays(controller.snapshot(hardware::monotonicMs()).relay);
      shared::setControlPausedForOta(false);
      wake = xTaskGetTickCount();
      continue;
    }
    shared::NetworkStatus net{};
    xQueuePeek(shared::network, &net, 0);
    const int8_t localHour = currentLocalHour(net);

    uint64_t now = hardware::monotonicMs();
    controller.tick(sensors, now, localHour);
    if (controller.takeFilterReset()) hardware::resetFilters();
    hydro::Snapshot snap = controller.snapshot(now);
    hardware::writeRelays(snap.relay);

    hardware::readSensors(controller.settings(), now, sensors);
    controller.tick(sensors, hardware::monotonicMs(), localHour);
    if (controller.takeFilterReset()) hardware::resetFilters();
    snap = controller.snapshot(hardware::monotonicMs());
    hardware::writeRelays(snap.relay);

    hydro::Command command;
    if (xQueueReceive(shared::commands, &command, 0) == pdTRUE) execute(command);
    serialInput();

    snap = controller.snapshot(hardware::monotonicMs());
    hardware::writeRelays(snap.relay);
    snap.eventsDropped = shared::droppedEvents();
    xQueueOverwrite(shared::snapshots, &snap);

    xQueuePeek(shared::network, &net, 0);
    hardware::updateLcd(snap, net.wifi, hardware::monotonicMs());

    if (now - lastLog >= 5000 && !controller.dosingOn()) {
      lastLog = now;
      Serial.printf("[DATA] pH=%.2f(v=%.3fV,ok=%u,st=%u%s) TDS=%.0f(v=%.3fV,ok=%u,st=%u) T=%.1f H=%.1f(ok=%u) state=%s R5=%u Q=%u DFT=%u wifi=%u NTP=%u HTTP=%d heap=%lu\n",
                    snap.sensors.ph, snap.sensors.vPh, snap.sensors.phOk ? 1u : 0u, snap.sensors.phStable ? 1u : 0u,
                    snap.latchedReading ? ",L" : "",
                    snap.sensors.tds, snap.sensors.vTds, snap.sensors.tdsOk ? 1u : 0u, snap.sensors.tdsStable ? 1u : 0u,
                    snap.sensors.temp, snap.sensors.hum, snap.sensors.dhtOk ? 1u : 0u,
                    snap.state, snap.relay[4] ? 1u : 0u, snap.quietSampling ? 1u : 0u, snap.dftResting ? 1u : 0u,
                    net.wifi ? 1u : 0u, net.ntp ? 1u : 0u, net.http,
                    static_cast<unsigned long>(ESP.getFreeHeap()));
    }
    vTaskDelayUntil(&wake, pdMS_TO_TICKS(config::CONTROL_TICK_MS));
  }
}

void setup() {
  hardware::safeOutputs();
  shared::bootId = esp_random();
  if (!shared::begin()) { hardware::safeOutputs(); for (;;) delay(1000); }
  const BaseType_t control = xTaskCreatePinnedToCore(controlTask, "HydroControl", CONTROL_STACK_BYTES, nullptr, 3, nullptr, 1);
  const BaseType_t cloud   = xTaskCreatePinnedToCore(cloudTask, "HydroCloud", CLOUD_STACK_BYTES, nullptr, 1, nullptr, 0);
  if (control != pdPASS || cloud != pdPASS) { hardware::safeOutputs(); for (;;) delay(1000); }
}

void loop() { vTaskDelay(portMAX_DELAY); }
