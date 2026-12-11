/* ============================================================================
 * KALIBRASI SENSOR pH (2 TITIK: pH 4.00 & pH 7.00) — ESP32 HIDROPONIK
 * Board   : ESP32 Dev Module (ESP32 Arduino Core 3.x)
 * Sensor  : PH-4502C -> Pembagi 10k/20k (x1.5) -> ADS1115 A0 (I2C 0x48, SDA=21, SCL=22)
 *           (Otomatis fallback ke ADC internal GPIO34 jika ADS1115 tidak terpasang saat boot)
 * Serial  : 115200 baud, line ending: Newline
 * NVS     : Menyimpan langsung ke namespace "hydro_fresh" (kompatibel 100% dengan HidroponikESP32)
 *           tanpa menghapus setpoint, kalibrasi TDS, maupun kalibrasi pompa yang sudah ada.
 * ============================================================================ */

#include <Arduino.h>
#include <Preferences.h>
#include <Wire.h>
#include <driver/gpio.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

// ===================== KONFIGURASI HARDWARE & BUFFER ========================
namespace cfg {
constexpr uint32_t SERIAL_BAUD     = 115200;
constexpr uint32_t I2C_HZ          = 100000;
constexpr uint8_t  PIN_SDA         = 21;
constexpr uint8_t  PIN_SCL         = 22;
constexpr uint8_t  PIN_PH_ADC      = 34;     // Jalur fallback ADC internal jika ADS1115 tidak ada
constexpr uint8_t  ADS1115_ADDR    = 0x48;   // ADDR -> GND (0x49=VDD, 0x4A=SDA, 0x4B=SCL)
constexpr uint8_t  ADS1115_PH_CH   = 0;      // Channel A0 (sesuai HidroponikESP32/setting.h)

// Pembagi tegangan PCB: R1 = 10k, R2 = 20k => V_PO = V_ADC * 1.5
constexpr float    PH_DIVIDER      = (10.0f + 20.0f) / 20.0f;

// Nilai larutan buffer kalibrasi 2 titik (pH 4 dan pH 7)
// Catatan: ubah PH_BUFFER_4 ke 4.01f jika sachet buffer Anda bertuliskan 4.01
constexpr float    PH_BUFFER_7     = 7.00f;
constexpr float    PH_BUFFER_4     = 4.00f;

// Batas validasi tegangan & stabilitas (selaras dengan HidroponikESP32)
constexpr float    PH_ADC_MIN_MV   = 100.0f;
constexpr float    PH_ADC_MAX_MV   = 3050.0f;
constexpr float    PH_STABLE_SPAN  = 0.025f; // Maks selisih 5 sampel berturut-turut (Volt V_PO)
constexpr float    PH_MIN_DIFF_V   = 0.08f;  // ph4V harus lebih tinggi dari ph7V minimal 0.08 V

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
  uint32_t phPoints      = 0;  // 0=default, 1=baru pH7, 3=lengkap (pH7 & pH4)
  uint32_t tdsCalibrated = 0;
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
      s.tdsK < 0.2f || s.tdsK > 5.0f) {
    return false;
  }
  if (s.phPoints != 0 && s.phPoints != 1 && s.phPoints != 3) return false;
  if (s.tdsCalibrated > 1) return false;
  if (s.phPoints != 1 && (s.ph4V - s.ph7V) < cfg::PH_MIN_DIFF_V) return false;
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
static bool useAds1115 = false;
static bool nvsLoaded  = false;

static float pendingPh7V = NAN;
static float pendingPh4V = NAN;

static float    vWindow[5]   = {};
static unsigned winCount     = 0;
static unsigned winIdx       = 0;
static float    lastAdcMv    = NAN;
static float    lastPoV      = NAN;
static float    lastSpanV    = NAN;
static bool     lastRawOk    = false;
static bool     lastStable   = false;
static unsigned long lastSampleMs = 0;

static float computePh(float vPo, float v7, float v4) {
  if (!isfinite(vPo) || !isfinite(v7) || !isfinite(v4) || (v4 - v7) < cfg::PH_MIN_DIFF_V) {
    return NAN;
  }
  return cfg::PH_BUFFER_7 + (cfg::PH_BUFFER_4 - cfg::PH_BUFFER_7) * (vPo - v7) / (v4 - v7);
}

static void printHelp() {
  Serial.println();
  Serial.println("==================== PERINTAH KALIBRASI pH ====================");
  Serial.println("  PH7    : Simpan tegangan buffer pH 7.00 (tunggu [STABIL])");
  Serial.println("  PH4    : Simpan tegangan buffer pH 4.00 (tunggu [STABIL])");
  Serial.println("  HASIL  : Tampilkan konstanta tersimpan & snippet setting.h");
  Serial.println("  RESET  : Batalkan titik kalibrasi sementara (belum tersimpan)");
  Serial.println("  HELP   : Tampilkan bantuan ini");
  Serial.println("---------------------------------------------------------------");
  Serial.println("Urutan disarankan: bilas probe -> celup pH 7 -> tunggu [STABIL] -> ketik PH7");
  Serial.println("                   bilas probe -> celup pH 4 -> tunggu [STABIL] -> ketik PH4");
  Serial.println("(Urutan PH4 lalu PH7 juga didukung; otomatis tersimpan saat keduanya lengkap)");
  Serial.println("===============================================================");
}

static void printResults() {
  Serial.println();
  Serial.println("---------------- HASIL KALIBRASI pH TERSIMPAN -----------------");
  if (settings.phPoints == 3 && (settings.ph4V - settings.ph7V) >= cfg::PH_MIN_DIFF_V) {
    const float slopeMvPerPh =
        ((settings.ph4V - settings.ph7V) * 1000.0f) / (cfg::PH_BUFFER_7 - cfg::PH_BUFFER_4);
    Serial.printf("Status NVS (hydro_fresh): LENGKAP (phPoints=3)\n");
    Serial.printf("  ph7V (pH %.2f) = %.4f V\n", cfg::PH_BUFFER_7, settings.ph7V);
    Serial.printf("  ph4V (pH %.2f) = %.4f V\n", cfg::PH_BUFFER_4, settings.ph4V);
    Serial.printf("  Selisih V      = %.4f V (%.1f mV/pH)\n",
                  settings.ph4V - settings.ph7V, slopeMvPerPh);
    Serial.println("Opsional (jika ingin update default di HidroponikESP32/setting.h):");
    Serial.printf("  constexpr float DEFAULT_PH7_VOLTS = %.4ff;\n", settings.ph7V);
    Serial.printf("  constexpr float DEFAULT_PH4_VOLTS = %.4ff;\n", settings.ph4V);
  } else {
    Serial.println("Status NVS (hydro_fresh): BELUM DIKALIBRASI LENGKAP");
    Serial.printf("  Default saat ini: ph7V=%.4f V, ph4V=%.4f V (phPoints=%lu)\n",
                  settings.ph7V, settings.ph4V, static_cast<unsigned long>(settings.phPoints));
  }
  if (isfinite(pendingPh7V) || isfinite(pendingPh4V)) {
    Serial.print("Titik sementara (belum lengkap): ");
    if (isfinite(pendingPh7V)) Serial.printf("PH7=%.4f V ", pendingPh7V);
    if (isfinite(pendingPh4V)) Serial.printf("PH4=%.4f V ", pendingPh4V);
    Serial.println();
  }
  Serial.println("---------------------------------------------------------------");
}

static void tryCommitPair() {
  if (!isfinite(pendingPh7V) || !isfinite(pendingPh4V)) return;

  if ((pendingPh4V - pendingPh7V) < cfg::PH_MIN_DIFF_V) {
    Serial.printf("[DITOLAK] Selisih pH4 - pH7 terlalu kecil / terbalik (pH7=%.4f V, pH4=%.4f V).\n",
                  pendingPh7V, pendingPh4V);
    Serial.println("          Pada modul PH-4502C, tegangan pH 4 harus >= pH 7 + 0.08 V.");
    Serial.println("          Cek buffer jangan tertukar, probe terpasang, atau ketik RESET lalu ulangi.");
    return;
  }

  HydroSettings candidate = settings;
  candidate.ph7V     = pendingPh7V;
  candidate.ph4V     = pendingPh4V;
  candidate.phPoints = 3;

  if (!saveHydroSettings(candidate)) {
    Serial.println("[GAGAL] Tidak bisa menyimpan kalibrasi ke NVS (hydro_fresh).");
    return;
  }

  settings    = candidate;
  pendingPh7V = NAN;
  pendingPh4V = NAN;
  Serial.println("[BERHASIL] Pasangan kalibrasi pH 7 & pH 4 TERSIMPAN ke NVS (hydro_fresh)!");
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
  if (cmd == "RESET") {
    pendingPh7V = NAN;
    pendingPh4V = NAN;
    Serial.println("[INFO] Titik kalibrasi sementara dibersihkan.");
    return;
  }
  if (cmd != "PH7" && cmd != "PH4") {
    Serial.printf("[INFO] Perintah tidak dikenal: '%s'. Ketik PH7, PH4, HASIL, RESET, atau HELP.\n",
                  cmd.c_str());
    return;
  }

  if (!lastRawOk || !isfinite(lastPoV)) {
    Serial.println("[DITOLAK] Pembacaan sensor belum valid / di luar rentang (100..3050 mV).");
    return;
  }
  if (!lastStable) {
    Serial.printf("[DITOLAK] Tegangan belum stabil (var=%.4f V > %.3f V, sampel %u/5). Tunggu [STABIL].\n",
                  lastSpanV, cfg::PH_STABLE_SPAN, winCount);
    return;
  }

  if (cmd == "PH7") {
    pendingPh7V = lastPoV;
    Serial.printf("[OK] Titik pH %.2f terekam: V_PO = %.4f V (V_ADC = %.4f V)\n",
                  cfg::PH_BUFFER_7, pendingPh7V, lastAdcMv / 1000.0f);
    if (!isfinite(pendingPh4V)) {
      Serial.println("     Selanjutnya: bilas probe -> celup ke buffer pH 4 -> tunggu [STABIL] -> ketik PH4.");
    }
  } else {
    pendingPh4V = lastPoV;
    Serial.printf("[OK] Titik pH %.2f terekam: V_PO = %.4f V (V_ADC = %.4f V)\n",
                  cfg::PH_BUFFER_4, pendingPh4V, lastAdcMv / 1000.0f);
    if (!isfinite(pendingPh7V)) {
      Serial.println("     Selanjutnya: bilas probe -> celup ke buffer pH 7 -> tunggu [STABIL] -> ketik PH7.");
    }
  }

  tryCommitPair();
}

static void pollSensor() {
  float adcMv = NAN;
  bool ok = false;
  if (useAds1115) {
    ok = ads::readChannelMedianMv(cfg::ADS1115_PH_CH, adcMv);
  } else {
    adcMv = readInternalAdcMedianMv(cfg::PIN_PH_ADC);
    ok = isfinite(adcMv);
  }

  if (!ok) {
    lastRawOk = false;
    lastStable = false;
    lastAdcMv = lastPoV = lastSpanV = NAN;
    winCount = winIdx = 0;
    Serial.println("[FAULT] Gagal membaca ADS1115 (0x48)! Cek kabel I2C SDA=21, SCL=22, dan suplai 3.3V.");
    return;
  }

  lastAdcMv = adcMv;
  lastPoV   = (adcMv / 1000.0f) * cfg::PH_DIVIDER;
  lastRawOk = (adcMv >= cfg::PH_ADC_MIN_MV && adcMv < cfg::PH_ADC_MAX_MV);

  if (lastRawOk) {
    vWindow[winIdx] = lastPoV;
    winIdx = (winIdx + 1) % 5;
    if (winCount < 5) ++winCount;
    float lo = vWindow[0], hi = vWindow[0];
    for (unsigned i = 1; i < winCount; ++i) {
      lo = fminf(lo, vWindow[i]);
      hi = fmaxf(hi, vWindow[i]);
    }
    lastSpanV  = hi - lo;
    lastStable = (winCount >= 5) && (lastSpanV <= cfg::PH_STABLE_SPAN);
  } else {
    lastSpanV  = NAN;
    lastStable = false;
    winCount = winIdx = 0;
  }

  Serial.printf("[%s] V_ADC=%.4f V | V_PO=%.4f V",
                useAds1115 ? "ADS1115 A0" : "ADC GPIO34",
                lastAdcMv / 1000.0f, lastPoV);

  if (!lastRawOk) {
    Serial.print(" | [DI LUAR RENTANG 0.10-3.05V]");
  } else {
    Serial.printf(" | var=%.4f V %s",
                  lastSpanV,
                  lastStable ? "[STABIL]" : "[MENUNGGU STABIL]");
    if (settings.phPoints == 3) {
      const float ph = computePh(lastPoV, settings.ph7V, settings.ph4V);
      if (isfinite(ph) && ph >= 0.0f && ph <= 14.0f) {
        Serial.printf(" | pH=%.2f", ph);
      } else {
        Serial.print(" | pH=DI LUAR RENTANG");
      }
    } else {
      const float phPreview = computePh(lastPoV, settings.ph7V, settings.ph4V);
      Serial.printf(" | pH~%.2f (default)", phPreview);
    }
  }

  if (isfinite(pendingPh7V) && !isfinite(pendingPh4V)) Serial.print(" | [Menunggu PH4]");
  if (isfinite(pendingPh4V) && !isfinite(pendingPh7V)) Serial.print(" | [Menunggu PH7]");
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
    analogSetPinAttenuation(cfg::PIN_PH_ADC, ADC_11db);
  }

  nvsLoaded = loadHydroSettings(settings);

  Serial.println("\n===============================================================");
  Serial.println("  ESP32 KALIBRASI SENSOR pH (BUFFER pH 4.00 & pH 7.00)");
  Serial.println("===============================================================");
  Serial.printf("[SAFE] Semua 8 relay OFF (R1-R4=%s, R5-R8=%s).\n",
                cfg::RELAY_1_4_ACTIVE_LOW ? "Active-LOW" : "Active-HIGH",
                cfg::RELAY_5_8_ACTIVE_LOW ? "Active-LOW" : "Active-HIGH");
  if (useAds1115) {
    Serial.printf("[ADC]  ADS1115 terdeteksi di 0x%02X -> membaca Channel A0 (divider x%.2f).\n",
                  cfg::ADS1115_ADDR, cfg::PH_DIVIDER);
  } else {
    Serial.printf("[WARN] ADS1115 (0x%02X) TIDAK terdeteksi di SDA=%u/SCL=%u!\n",
                  cfg::ADS1115_ADDR, cfg::PIN_SDA, cfg::PIN_SCL);
    Serial.printf("       Fallback ke ADC internal GPIO%u (divider x%.2f).\n",
                  cfg::PIN_PH_ADC, cfg::PH_DIVIDER);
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
