/* ============================================================================
 * KALIBRASI TEGANGAN OFFSET SENSOR pH (PH-4502C -> TARGET 2.500 V)
 * Board   : ESP32 Dev Module (ESP32 Arduino Core 3.x)
 * Hardware: PH-4502C -> Pembagi 10k/20k (x1.5) -> ADS1115 A0 (I2C 0x48, SDA=21, SCL=22)
 *           (Otomatis fallback ke ADC internal GPIO34 jika ADS1115 tidak terdeteksi)
 * Relay   : Seluruh 8 kanal relay dipaksa OFF aman saat boot (R1..R4 Active-LOW, R5..R8 Active-HIGH)
 * Serial  : 115200 baud
 *
 * CARA PAKAI:
 *   1. Lepas probe pH, lalu hubungkan singkat (short) pin tengah soket BNC ke bodi luar BNC
 *      dengan kabel jumper (ATAU celupkan probe pH di larutan buffer pH 7.00).
 *   2. Putar trimpot OFFSET (yang PALING DEKAT dengan soket BNC) perlahan sambil melihat
 *      Serial Monitor sampai V_PO = 2.500 V (V_ADC = 1.667 V) berstatus [PAS].
 *   3. Catatan: Program ini TIDAK mengubah/menghapus kalibrasi NVS.
 *      Namun setelah trimpot diputar, wajib lakukan ulang CALPH7 & CALPH4 pada firmware utama.
 * ============================================================================ */

#include <Arduino.h>
#include <Wire.h>
#include <driver/gpio.h>
#include <math.h>
#include <stdint.h>

namespace cfg {
constexpr uint32_t SERIAL_BAUD          = 115200;
constexpr uint32_t I2C_HZ               = 100000;
constexpr uint8_t  PIN_SDA              = 21;
constexpr uint8_t  PIN_SCL              = 22;
constexpr uint8_t  PIN_PH_ADC           = 34;     // Fallback jika ADS1115 tidak terpasang
constexpr uint8_t  ADS1115_ADDR         = 0x48;
constexpr uint8_t  ADS1115_PH_CH        = 0;      // Channel A0

// Pembagi tegangan PCB: R1 = 10k, R2 = 20k => V_PO = V_ADC * 1.5
constexpr float    PH_DIVIDER           = (10.0f + 20.0f) / 20.0f;
constexpr float    TARGET_V_PO          = 2.500f; // Target tegangan tengah PH-4502C (Volt)
constexpr float    TARGET_TOLERANCE_V   = 0.015f; // Rentang dianggap PAS: 2.485..2.515 V

// Semua 8 kanal relay PCB (terpisah per modul)
constexpr uint8_t  RELAYS[8]            = {16, 17, 18, 19, 25, 26, 27, 13};
constexpr bool     RELAY_1_4_ACTIVE_LOW = true;   // J5: R1..R4 pompa dosing
constexpr bool     RELAY_5_8_ACTIVE_LOW = false;  // J11: R5..R8 sirkulasi & cadangan
}  // namespace cfg

static bool useAds1115 = false;

static void relaysAllOff() {
  for (unsigned i = 0; i < 8; ++i) {
    const uint8_t pin = cfg::RELAYS[i];
    const uint8_t off = (i < 4 ? cfg::RELAY_1_4_ACTIVE_LOW : cfg::RELAY_5_8_ACTIVE_LOW) ? HIGH : LOW;
    gpio_set_level(static_cast<gpio_num_t>(pin), off);
    pinMode(pin, OUTPUT);
    digitalWrite(pin, off);
  }
}

static bool probeAds1115() {
  Wire.beginTransmission(cfg::ADS1115_ADDR);
  return Wire.endTransmission() == 0;
}

static bool readAdsSingle(uint8_t ch, int16_t& rawOut) {
  // Single-shot, PGA +/-4.096V (0.125 mV/LSB), 128 SPS, comparator OFF
  const uint16_t configWord = static_cast<uint16_t>(0x8000u | ((4u + ch) << 12) | 0x0383u);
  Wire.beginTransmission(cfg::ADS1115_ADDR);
  Wire.write(0x01);
  Wire.write(static_cast<uint8_t>(configWord >> 8));
  Wire.write(static_cast<uint8_t>(configWord & 0xFF));
  if (Wire.endTransmission(true) != 0) return false;

  delay(12); // 12 ms per sampel x 10 sampel = 120 ms = 6 siklus penuh 50 Hz PLN

  Wire.beginTransmission(cfg::ADS1115_ADDR);
  Wire.write(0x00);
  if (Wire.endTransmission(true) != 0) return false;
  if (Wire.requestFrom(cfg::ADS1115_ADDR, static_cast<uint8_t>(2)) != 2) return false;
  const int hi = Wire.read();
  const int lo = Wire.read();
  if (hi < 0 || lo < 0) return false;
  rawOut = static_cast<int16_t>((hi << 8) | lo);
  return true;
}

static bool readPhAdcMv(float& mvOut) {
  constexpr unsigned N = 10;
  float buf[N];
  if (useAds1115) {
    for (unsigned i = 0; i < N; ++i) {
      int16_t raw = 0;
      if (!readAdsSingle(cfg::ADS1115_PH_CH, raw)) return false;
      buf[i] = static_cast<float>(raw) * 0.125f;
    }
  } else {
    for (unsigned i = 0; i < N; ++i) {
      buf[i] = static_cast<float>(analogReadMilliVolts(cfg::PIN_PH_ADC));
      delay(12);
    }
  }

  // Insertion sort lalu buang 1 terendah & 1 tertinggi (trimmed-mean 8 sampel tengah)
  for (unsigned i = 1; i < N; ++i) {
    const float key = buf[i];
    int j = static_cast<int>(i) - 1;
    while (j >= 0 && buf[j] > key) {
      buf[j + 1] = buf[j];
      --j;
    }
    buf[j + 1] = key;
  }
  float sum = 0.0f;
  for (unsigned i = 1; i < N - 1; ++i) sum += buf[i];
  mvOut = sum / static_cast<float>(N - 2);
  return true;
}

void setup() {
  relaysAllOff();
  Serial.begin(cfg::SERIAL_BAUD);
  delay(400);

  Wire.begin(cfg::PIN_SDA, cfg::PIN_SCL, cfg::I2C_HZ);
  Wire.setTimeOut(50);
  useAds1115 = probeAds1115();

  if (!useAds1115) {
    analogReadResolution(12);
    analogSetPinAttenuation(cfg::PIN_PH_ADC, ADC_11db);
  }

  Serial.println();
  Serial.println("================================================================");
  Serial.println("  KALIBRASI TEGANGAN OFFSET SENSOR pH (PH-4502C -> 2.500 V)");
  Serial.println("================================================================");
  Serial.printf("Sumber ADC   : %s\n", useAds1115 ? "ADS1115 A0 (I2C 0x48)" : "Internal GPIO34 (fallback)");
  Serial.printf("Target V_PO  : %.3f V (+/- %.3f V) | Target V_ADC = %.3f V\n",
                cfg::TARGET_V_PO, cfg::TARGET_TOLERANCE_V, cfg::TARGET_V_PO / cfg::PH_DIVIDER);
  Serial.println("Langkah      : Short pin tengah BNC ke bodi luar (atau celup buffer pH 7),");
  Serial.println("               lalu putar trimpot DEKAT konektor BNC hingga status [PAS].");
  Serial.println("================================================================\n");
}

void loop() {
  float adcMv = 0.0f;
  if (!readPhAdcMv(adcMv)) {
    Serial.println("[ERR] Gagal membaca ADS1115 (cek kabel SDA=21, SCL=22, VCC, GND)");
    delay(500);
    return;
  }

  const float vAdc = adcMv / 1000.0f;
  const float vPo  = vAdc * cfg::PH_DIVIDER;
  const float diff = vPo - cfg::TARGET_V_PO;

  const char* guide = "[   PAS 2.500 V!   ]";
  if (diff > cfg::TARGET_TOLERANCE_V) {
    guide = "[<<< TURUNKAN V_PO ]";
  } else if (diff < -cfg::TARGET_TOLERANCE_V) {
    guide = "[ NAIKKAN V_PO >>> ]";
  }

  Serial.printf("V_ADC=%.3f V | V_PO=%.3f V | Selisih=%+.3f V | %s\n",
                vAdc, vPo, diff, guide);
  delay(200);
}
