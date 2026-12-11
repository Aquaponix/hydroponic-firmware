/* ============================================================================
 * KALIBRASI SENSOR TDS (LARUTAN STANDAR 1382 ppm) — ESP32 HIDROPONIK
 * Board   : ESP32 Dev Module (ESP32 Arduino Core 3.x)
 * Sensor  : Gravity TDS V1.0 (SEN0244) -> ADS1115 A1 (I2C 0x48, SDA=21, SCL=22)
 *           (Otomatis fallback ke ADC internal GPIO35 jika ADS1115 tidak terpasang saat boot)
 * Serial  : 115200 baud, line ending: Newline
 * NVS     : Menyimpan langsung ke namespace "hydro_fresh" (kompatibel 100% dengan HidroponikESP32)
 *           tanpa menghapus setpoint, kalibrasi pH, maupun kalibrasi pompa yang sudah ada.
 * ============================================================================ */

#include <Arduino.h>
#include <Preferences.h>
#include <Wire.h>
#include <driver/gpio.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

// ===================== KONFIGURASI HARDWARE & STANDAR =======================
namespace cfg {
constexpr uint32_t SERIAL_BAUD          = 115200;
constexpr uint32_t I2C_HZ               = 100000;
constexpr uint8_t  PIN_SDA              = 21;
constexpr uint8_t  PIN_SCL              = 22;
constexpr uint8_t  PIN_TDS_ADC          = 35;      // Jalur fallback ADC internal jika ADS1115 tidak ada
constexpr uint8_t  ADS1115_ADDR         = 0x48;    // ADDR -> GND
constexpr uint8_t  ADS1115_TDS_CH       = 1;       // Channel A1 (sesuai HidroponikESP32/setting.h)

// Larutan kalibrasi standar default sesuai kebutuhan pengguna: 1382 ppm
constexpr float    DEFAULT_STD_TDS_PPM  = 1382.0f;
// Asumsi suhu AIR larutan uji (25.0 C sesuai HidroponikESP32/setting.h; bisa diubah via TEMP:<suhu>)
constexpr float    DEFAULT_WATER_TEMP_C = 25.0f;

// Rentang validasi tegangan & stabilitas
constexpr float    TDS_ADC_MIN_MV       = 20.0f;
constexpr float    TDS_ADC_MAX_MV       = 3150.0f; // Dilonggarkan dari 2300 mV agar larutan 1382 ppm terbaca
constexpr float    TDS_SAT_WARN_MV      = 2280.0f; // Peringatan saturasi SEN0244 (batas spek 3.3V ~2.30 V)
constexpr float    TDS_STABLE_SPAN      = 0.020f;  // Maks selisih 5 sampel berturut-turut (Volt)
constexpr float    TDS_STD_MIN_PPM      = 50.0f;
constexpr float    TDS_STD_MAX_PPM      = 3000.0f;
constexpr float    TDS_K_MIN            = 0.2f;    // Sesuai validSettings() di HidroponikESP32/model.cpp
constexpr float    TDS_K_MAX            = 5.0f;

// Semua 8 kanal relay PCB (terpisah per modul: true = Active-LOW, false = Active-HIGH)
constexpr uint8_t  RELAYS[8]            = {16, 17, 18, 19, 25, 26, 27, 13};
constexpr bool     RELAY_1_4_ACTIVE_LOW = true;   // Relay 4 ch pompa dosing (J5: R1..R4)
constexpr bool     RELAY_5_8_ACTIVE_LOW = false;  // Relay pompa sirkulasi & cadangan (J11: R5..R8)
}  // namespace cfg

// ================ LAYOUT NVS KOMPATIBEL DENGAN HidroponikESP32 ==============
struct HydroSettings {
  float    spPh          = 6.0f;
  float    spTds         = 1000.0f;
  float    ph7V          = 2.50f;
  float    ph4V          = 3.00f;
  float    tdsK          = 1.0f;
  float    pumpMl10[4]   = {20.0f, 20.0f, 20.0f, 20.0f};
  uint32_t phPoints      = 0;
  uint32_t tdsCalibrated = 0;  // 0=belum, 1=sudah dikalibrasi
};

struct StoredV2 {
  uint32_t      version;
  HydroSettings settings;
  uint32_t      crc;
};

struct StoredV1 {
  uint32_t version;
  float    spPh, spTds, ph7V, ph4V, tdsK;
  float    pumpMl10[4];
  uint32_t phPoints, crc;
};

static_assert(sizeof(StoredV2) == 52, "Layout StoredV2 harus sama persis dengan HidroponikESP32");
static_assert(offsetof(StoredV2, crc) == 48, "Offset CRC StoredV2 harus 48 byte");
static_assert(sizeof(StoredV1) == 48, "Layout StoredV1 berubah");

static uint32_t crc32Bytes(const void* data, size_t len) {
  uint32_t crc = 0xffffffffu;
  const uint8_t* p = reinterpret_cast<const uint8_t*>(data);
  for (size_t i = 0; i < len; ++i) {
    crc ^= p[i];
    for (unsigned b = 0; b < 8; ++b) {
      crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
  }
  return ~crc;
}

static bool validSettings(const HydroSettings& s) {
  const float vals[] = {s.spPh, s.spTds, s.ph7V, s.ph4V, s.tdsK};
  for (float v : vals) {
    if (!isfinite(v)) return false;
  }
  if (s.spPh < 4.5f || s.spPh > 7.5f || s.spTds < 300.0f || s.spTds > 2500.0f ||
      s.ph7V < 0.15f || s.ph7V > 4.5f || s.ph4V < 0.15f || s.ph4V > 4.5f ||
      s.tdsK < cfg::TDS_K_MIN || s.tdsK > cfg::TDS_K_MAX) {
    return false;
  }
  if (s.phPoints != 0 && s.phPoints != 1 && s.phPoints != 3) return false;
  if (s.tdsCalibrated > 1) return false;
  if (s.phPoints != 1 && (s.ph4V - s.ph7V) < 0.08f) return false;
  for (float v : s.pumpMl10) {
    if (!isfinite(v) || v < 1.0f || v > 150.0f) return false;
  }
  return true;
}

static bool loadHydroSettings(HydroSettings& out) {
  Preferences pref;
  if (!pref.begin("hydro_fresh", true)) return false;
  const size_t size = pref.getBytesLength("settings");
  if (size == sizeof(StoredV1)) {
    StoredV1 legacy{};
    const bool ok = pref.getBytes("settings", &legacy, sizeof(legacy)) == sizeof(legacy);
    pref.end();
    if (!ok || legacy.version != 1 || legacy.crc != crc32Bytes(&legacy, offsetof(StoredV1, crc))) return false;
    HydroSettings migrated;
    migrated.spPh = legacy.spPh;
    migrated.spTds = legacy.spTds;
    memcpy(migrated.pumpMl10, legacy.pumpMl10, sizeof(migrated.pumpMl10));
    if (!validSettings(migrated)) return false;
    out = migrated;
    return true;
  }
  StoredV2 rec{};
  const bool ok = (size == sizeof(rec)) &&
                  (pref.getBytes("settings", &rec, sizeof(rec)) == sizeof(rec));
  pref.end();
  if (!ok || rec.version != 2 || rec.crc != crc32Bytes(&rec, offsetof(StoredV2, crc)) || !validSettings(rec.settings)) {
    return false;
  }
  out = rec.settings;
  return true;
}

static bool saveHydroSettings(const HydroSettings& s) {
  if (!validSettings(s)) return false;
  StoredV2 rec{};
  rec.version  = 2;
  rec.settings = s;
  rec.crc      = crc32Bytes(&rec, offsetof(StoredV2, crc));
  Preferences pref;
  if (!pref.begin("hydro_fresh", false)) return false;
  const bool ok = pref.putBytes("settings", &rec, sizeof(rec)) == sizeof(rec);
  pref.end();
  return ok;
}

// ===================== DRIVER RELAY AMAN (CORE 3.x) =========================
static void relaysAllOff() {
  for (unsigned i = 0; i < 8; ++i) {
    const uint8_t pin = cfg::RELAYS[i];
    const bool activeLow = (i < 4) ? cfg::RELAY_1_4_ACTIVE_LOW : cfg::RELAY_5_8_ACTIVE_LOW;
    const uint8_t off = activeLow ? HIGH : LOW;
    // Pre-set latch OFF via ESP-IDF sebelum pinMode() agar bebas glitch di ESP32 Core 3.x
    gpio_set_level(static_cast<gpio_num_t>(pin), off);
    pinMode(pin, OUTPUT);
    digitalWrite(pin, off);
  }
}

// =================== DRIVER ADS1115 + FALLBACK ADC ==========================
namespace ads {
constexpr uint8_t  REG_CONV           = 0x00;
constexpr uint8_t  REG_CFG            = 0x01;
constexpr uint16_t OS_BIT             = 0x8000;
constexpr uint16_t SINGLE_SHOT_128SPS = 0x0383; // +/-4.096 V, single-shot, comparator OFF
constexpr float    MV_PER_COUNT       = 0.125f;
constexpr unsigned SAMPLE_COUNT       = 9;

static bool readReg(uint8_t reg, uint16_t& val) {
  Wire.beginTransmission(cfg::ADS1115_ADDR);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0 ||
      Wire.requestFrom(cfg::ADS1115_ADDR, static_cast<uint8_t>(2)) != 2) {
    return false;
  }
  const int hi = Wire.read();
  const int lo = Wire.read();
  if (hi < 0 || lo < 0) return false;
  val = static_cast<uint16_t>((hi << 8) | lo);
  return true;
}

static bool probe() {
  uint16_t dummy = 0;
  return readReg(REG_CFG, dummy);
}

static bool readChannelMedianMv(uint8_t ch, float& outMv) {
  int16_t buf[SAMPLE_COUNT];
  const uint16_t cfgBase = static_cast<uint16_t>(((4u + ch) << 12) | SINGLE_SHOT_128SPS);
  const uint16_t cfgStart = cfgBase | OS_BIT;

  for (unsigned i = 0; i < SAMPLE_COUNT; ++i) {
    Wire.beginTransmission(cfg::ADS1115_ADDR);
    Wire.write(REG_CFG);
    Wire.write(static_cast<uint8_t>(cfgStart >> 8));
    Wire.write(static_cast<uint8_t>(cfgStart & 0xFF));
    if (Wire.endTransmission() != 0) return false;

    delay(9);
    const unsigned long start = millis();
    uint16_t status = 0;
    while (true) {
      if (!readReg(REG_CFG, status) || (status & ~OS_BIT) != cfgBase) return false;
      if (status & OS_BIT) break;
      if (millis() - start >= 50) return false;
      delay(1);
    }

    uint16_t raw = 0;
    if (!readReg(REG_CONV, raw)) return false;
    const int32_t signedRaw = raw < 0x8000 ? raw : static_cast<int32_t>(raw) - 0x10000;
    const int16_t val = static_cast<int16_t>(signedRaw);

    unsigned pos = i;
    while (pos > 0 && val < buf[pos - 1]) {
      buf[pos] = buf[pos - 1];
      --pos;
    }
    buf[pos] = val;
  }

  outMv = static_cast<float>(buf[SAMPLE_COUNT / 2]) * MV_PER_COUNT;
  return true;
}
}  // namespace ads

static float readInternalAdcMedianMv(uint8_t pin) {
  constexpr unsigned N = 31;
  uint32_t mv[N];
  for (unsigned i = 0; i < N; ++i) {
    mv[i] = analogReadMilliVolts(pin);
    delay(5);
  }
  for (unsigned i = 1; i < N; ++i) {
    const uint32_t key = mv[i];
    unsigned j = i;
    while (j > 0 && mv[j - 1] > key) {
      mv[j] = mv[j - 1];
      --j;
    }
    mv[j] = key;
  }
  return static_cast<float>(mv[N / 2]);
}

// ============================ STATE KALIBRASI ===============================
static HydroSettings settings;
static bool  useAds1115 = false;
static bool  nvsLoaded  = false;
static float waterTempC = cfg::DEFAULT_WATER_TEMP_C;

static float    vWindow[5]   = {};
static unsigned winCount     = 0;
static unsigned winIdx       = 0;
static float    lastAdcMv    = NAN;
static float    lastVolts    = NAN;
static float    lastBasePpm  = NAN;
static float    lastSpanV    = NAN;
static bool     lastRawOk    = false;
static bool     lastStable   = false;
static unsigned long lastSampleMs = 0;

// Polinomial DFRobot Gravity TDS SEN0244 (identik dengan HidroponikESP32/model.cpp)
static float tdsBaseFromVoltage(float volts, float tempC) {
  const float compCoef = 1.0f + 0.02f * (tempC - 25.0f);
  const float v = volts / compCoef;
  return fmaxf(0.0f, (133.42f * v * v * v - 255.86f * v * v + 857.39f * v) * 0.5f);
}

static void printHelp() {
  Serial.println();
  Serial.println("=================== PERINTAH KALIBRASI TDS ====================");
  Serial.printf("  CAL          : Kalibrasi langsung dengan standar %.0f ppm\n", cfg::DEFAULT_STD_TDS_PPM);
  Serial.println("  CAL:<ppm>    : Kalibrasi dengan standar lain (mis. CAL:1382 atau CAL:691)");
  Serial.println("  TEMP:<suhu>  : Set suhu AIR larutan uji (mis. TEMP:26.5; default 25.0 C)");
  Serial.println("  HASIL        : Tampilkan tdsK tersimpan & snippet setting.h");
  Serial.println("  HELP         : Tampilkan bantuan ini");
  Serial.println("---------------------------------------------------------------");
  Serial.println("Langkah: bilas probe -> celup ke larutan 1382 ppm -> tunggu [STABIL] -> ketik CAL");
  Serial.println("Catatan SEN0244 (suplai 3.3V): batas datasheet 0-2.3V (0-1000 ppm).");
  Serial.println("  Jika V_TDS mentok/datar >= 2.28 V (saturasi), encerkan larutan 1382 ppm");
  Serial.println("  1:1 dengan aquades/air RO 0 ppm -> 691 ppm, lalu ketik: CAL:691");
  Serial.println("===============================================================");
}

static void printResults() {
  Serial.println();
  Serial.println("---------------- HASIL KALIBRASI TDS TERSIMPAN ----------------");
  Serial.printf("Status NVS (hydro_fresh): %s\n",
                settings.tdsCalibrated ? "TERKALIBRASI (tdsCalibrated=1)" : "BELUM DIKALIBRASI (default)");
  Serial.printf("  tdsK          = %.6f\n", settings.tdsK);
  Serial.printf("  Suhu air uji  = %.1f C (firmware utama memakai 25.0 C)\n", waterTempC);
  Serial.println("Opsional (jika ingin update default di HidroponikESP32/setting.h):");
  Serial.printf("  constexpr float DEFAULT_TDS_FACTOR = %.6ff;\n", settings.tdsK);
  Serial.println("---------------------------------------------------------------");
}

static void performCalibration(float stdPpm) {
  if (!isfinite(stdPpm) || stdPpm < cfg::TDS_STD_MIN_PPM || stdPpm > cfg::TDS_STD_MAX_PPM) {
    Serial.printf("[DITOLAK] Standar ppm harus antara %.0f sampai %.0f.\n",
                  cfg::TDS_STD_MIN_PPM, cfg::TDS_STD_MAX_PPM);
    return;
  }
  if (!lastRawOk || !isfinite(lastBasePpm) || lastBasePpm < 20.0f) {
    Serial.println("[DITOLAK] Pembacaan TDS belum valid / probe belum tercelup larutan.");
    return;
  }
  if (!lastStable) {
    Serial.printf("[DITOLAK] Tegangan belum stabil (var=%.4f V > %.3f V, sampel %u/5). Tunggu [STABIL].\n",
                  lastSpanV, cfg::TDS_STABLE_SPAN, winCount);
    return;
  }

  if (lastAdcMv >= cfg::TDS_SAT_WARN_MV) {
    Serial.printf("[PERINGATAN] V_TDS = %.4f V (>= 2.28 V) mendekati/mencapai batas saturasi SEN0244 3.3V!\n",
                  lastVolts);
    Serial.println("             Jika hasil ukur di bawah 1000 ppm nanti terbaca terlalu tinggi,");
    Serial.println("             encerkan 1382 ppm 1:1 dengan aquades (0 ppm) -> 691 ppm lalu kirim CAL:691.");
  }

  const float newK = stdPpm / lastBasePpm;
  if (!isfinite(newK) || newK < cfg::TDS_K_MIN || newK > cfg::TDS_K_MAX) {
    Serial.printf("[DITOLAK] Faktor K=%.4f di luar batas aman (%.1f..%.1f). Cek wiring/probe/larutan.\n",
                  newK, cfg::TDS_K_MIN, cfg::TDS_K_MAX);
    return;
  }

  HydroSettings candidate = settings;
  candidate.tdsK          = newK;
  candidate.tdsCalibrated = 1;

  if (!saveHydroSettings(candidate)) {
    Serial.println("[GAGAL] Tidak bisa menyimpan kalibrasi ke NVS (hydro_fresh).");
    return;
  }

  settings = candidate;
  Serial.printf("[BERHASIL] Kalibrasi TDS (standar %.0f ppm) TERSIMPAN ke NVS (hydro_fresh)!\n", stdPpm);
  Serial.printf("           V_TDS=%.4f V | TDS_base=%.1f ppm | tdsK=%.6f\n",
                lastVolts, lastBasePpm, settings.tdsK);
  Serial.println("           Saat Anda upload ulang HidroponikESP32.ino, kalibrasi otomatis terbaca.");
  printResults();
}

static void handleCommand(String cmd) {
  cmd.trim();
  cmd.toUpperCase();
  if (cmd.isEmpty()) return;

  if (cmd == "HELP") {
    printHelp();
    return;
  }
  if (cmd == "HASIL") {
    printResults();
    return;
  }
  if (cmd == "CAL") {
    performCalibration(cfg::DEFAULT_STD_TDS_PPM);
    return;
  }
  if (cmd.startsWith("CAL:")) {
    const char* arg = cmd.c_str() + 4;
    char* end = nullptr;
    const float val = strtof(arg, &end);
    if (end == arg || *end != '\0') {
      Serial.println("[DITOLAK] Format salah. Gunakan CAL atau CAL:1382");
      return;
    }
    performCalibration(val);
    return;
  }
  if (cmd.startsWith("TEMP:")) {
    const char* arg = cmd.c_str() + 5;
    char* end = nullptr;
    const float t = strtof(arg, &end);
    if (end == arg || *end != '\0' || !isfinite(t) || t < 5.0f || t > 50.0f) {
      Serial.println("[DITOLAK] Suhu air harus antara 5.0 sampai 50.0 C (mis. TEMP:25.0).");
      return;
    }
    waterTempC = t;
    Serial.printf("[OK] Suhu air larutan diset ke %.1f C.\n", waterTempC);
    return;
  }

  Serial.printf("[INFO] Perintah tidak dikenal: '%s'. Ketik CAL, CAL:1382, TEMP:25.0, HASIL, atau HELP.\n",
                cmd.c_str());
}

static void pollSensor() {
  float adcMv = NAN;
  bool ok = false;
  if (useAds1115) {
    ok = ads::readChannelMedianMv(cfg::ADS1115_TDS_CH, adcMv);
  } else {
    adcMv = readInternalAdcMedianMv(cfg::PIN_TDS_ADC);
    ok = isfinite(adcMv);
  }

  if (!ok) {
    lastRawOk = false;
    lastStable = false;
    lastAdcMv = lastVolts = lastBasePpm = lastSpanV = NAN;
    winCount = winIdx = 0;
    Serial.println("[FAULT] Gagal membaca ADS1115 (0x48)! Cek kabel I2C SDA=21, SCL=22, dan suplai 3.3V.");
    return;
  }

  lastAdcMv   = adcMv;
  lastVolts   = adcMv / 1000.0f;
  lastRawOk   = (adcMv >= cfg::TDS_ADC_MIN_MV && adcMv <= cfg::TDS_ADC_MAX_MV);
  lastBasePpm = tdsBaseFromVoltage(lastVolts, waterTempC);

  if (lastRawOk) {
    vWindow[winIdx] = lastVolts;
    winIdx = (winIdx + 1) % 5;
    if (winCount < 5) ++winCount;
    float lo = vWindow[0], hi = vWindow[0];
    for (unsigned i = 1; i < winCount; ++i) {
      lo = fminf(lo, vWindow[i]);
      hi = fmaxf(hi, vWindow[i]);
    }
    lastSpanV  = hi - lo;
    lastStable = (winCount >= 5) && (lastSpanV <= cfg::TDS_STABLE_SPAN);
  } else {
    lastSpanV  = NAN;
    lastStable = false;
    winCount = winIdx = 0;
  }

  Serial.printf("[%s] V_TDS=%.4f V",
                useAds1115 ? "ADS1115 A1" : "ADC GPIO35",
                lastVolts);

  if (!lastRawOk) {
    Serial.print(" | [DI LUAR RENTANG 0.02-3.15V / PROBE KERING]");
  } else {
    const float calibratedPpm = lastBasePpm * settings.tdsK;
    Serial.printf(" | var=%.4f V %s | Base=%.1f ppm | TDS=%.1f ppm%s",
                  lastSpanV,
                  lastStable ? "[STABIL]" : "[MENUNGGU STABIL]",
                  lastBasePpm,
                  calibratedPpm,
                  settings.tdsCalibrated ? "" : " (belum kal)");
    if (lastAdcMv >= cfg::TDS_SAT_WARN_MV) {
      Serial.print(" | [WARN: >=2.28V CEK SATURASI]");
    }
  }
  Serial.println();
}

void setup() {
  relaysAllOff();
  Serial.begin(cfg::SERIAL_BAUD);
  Serial.setTimeout(50);
  delay(200);

  Wire.begin(cfg::PIN_SDA, cfg::PIN_SCL, cfg::I2C_HZ);
  Wire.setTimeOut(10);
  useAds1115 = ads::probe();
  if (!useAds1115) {
    analogReadResolution(12);
    analogSetPinAttenuation(cfg::PIN_TDS_ADC, ADC_11db);
  }

  nvsLoaded = loadHydroSettings(settings);

  Serial.println("\n===============================================================");
  Serial.printf("  ESP32 KALIBRASI SENSOR TDS (STANDAR %.0f ppm)\n", cfg::DEFAULT_STD_TDS_PPM);
  Serial.println("===============================================================");
  Serial.printf("[SAFE] Semua 8 relay OFF (R1-R4=%s, R5-R8=%s).\n",
                cfg::RELAY_1_4_ACTIVE_LOW ? "Active-LOW" : "Active-HIGH",
                cfg::RELAY_5_8_ACTIVE_LOW ? "Active-LOW" : "Active-HIGH");
  if (useAds1115) {
    Serial.printf("[ADC]  ADS1115 terdeteksi di 0x%02X -> membaca Channel A1 (suhu=%.1f C).\n",
                  cfg::ADS1115_ADDR, waterTempC);
  } else {
    Serial.printf("[WARN] ADS1115 (0x%02X) TIDAK terdeteksi di SDA=%u/SCL=%u!\n",
                  cfg::ADS1115_ADDR, cfg::PIN_SDA, cfg::PIN_SCL);
    Serial.printf("       Fallback ke ADC internal GPIO%u (suhu=%.1f C).\n",
                  cfg::PIN_TDS_ADC, waterTempC);
    Serial.println("       Catatan: Jika PCB memakai ADS1115, pasang ADS1115 agar kalibrasi cocok 100%.");
  }
  Serial.printf("[NVS]  Namespace 'hydro_fresh': %s\n", nvsLoaded ? "data lama ditemukan (dipertahankan)" : "kosong (pakai default)");
  printResults();
  printHelp();
}

void loop() {
  if (Serial.available()) {
    handleCommand(Serial.readStringUntil('\n'));
  }
  if (millis() - lastSampleMs >= 1000) {
    lastSampleMs = millis();
    pollSensor();
  }
}
