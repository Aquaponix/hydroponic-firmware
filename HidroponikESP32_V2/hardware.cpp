#include "hardware.h"
#include "ads1115.h"
#include "pins.h"
#include <Arduino.h>
#include <Wire.h>
#include <Preferences.h>
#include <driver/gpio.h>
#include <esp_attr.h>
#include <esp_rom_sys.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/portmacro.h>
#include <soc/gpio_reg.h>
#include <soc/soc.h>
#include <string.h>

namespace hardware {
static_assert(pins::DHT < 32, "DHT22 GPIO must be in 0..31 for fast IRAM register reads");
static portMUX_TYPE dhtMux = portMUX_INITIALIZER_UNLOCKED;
static uint64_t dhtLast = 0;
static bool dhtPolled = false;
static uint8_t dhtFailStreak = 0;
static uint8_t adsFaultStreak = 0;

static float phWindow[5] = {}, tdsWindow[5] = {};
static unsigned windowCount = 0, windowIndex = 0;
static float emaPhV = NAN, emaTdsV = NAN;
static bool emaPhInit = false, emaTdsInit = false;
// Require 2 consecutive large jumps before snapping EMA so a single EMI spike cannot jump pH to 8 or 5.
static uint8_t phJumpStreak = 0, tdsJumpStreak = 0;

static inline bool relayIsActiveLow(unsigned index) {
  return index < 4 ? pins::RELAY_1_4_ACTIVE_LOW : pins::RELAY_5_8_ACTIVE_LOW;
}
static inline uint8_t relayOnLevel(unsigned index) {
  return relayIsActiveLow(index) ? LOW : HIGH;
}
static inline uint8_t relayOffLevel(unsigned index) {
  return relayIsActiveLow(index) ? HIGH : LOW;
}

uint64_t monotonicMs() { return static_cast<uint64_t>(esp_timer_get_time()) / 1000ULL; }

const char* resetReasonName() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON:   return "POWERON";
    case ESP_RST_SW:        return "SW";
    case ESP_RST_PANIC:     return "PANIC";
    case ESP_RST_INT_WDT:   return "INT_WDT";
    case ESP_RST_TASK_WDT:  return "TASK_WDT";
    case ESP_RST_WDT:       return "WDT";
    case ESP_RST_BROWNOUT:  return "BROWNOUT";
    case ESP_RST_EXT:       return "EXT";
    default:                return "OTHER";
  }
}

void safeOutputs() {
  for (unsigned i = 0; i < 8; ++i) {
    const uint8_t pin = pins::RELAYS[i];
    const uint8_t off = relayOffLevel(i);
    gpio_set_level(static_cast<gpio_num_t>(pin), off);
    pinMode(pin, OUTPUT);
    digitalWrite(pin, off);
  }
}

void writeRelays(const bool (&on)[5]) {
  for (unsigned i = 0; i < 8; ++i) if (i >= 5 || !on[i]) digitalWrite(pins::RELAYS[i], relayOffLevel(i));
  for (unsigned i = 0; i < 5; ++i) if (on[i]) digitalWrite(pins::RELAYS[i], relayOnLevel(i));
}

struct Stored { uint32_t version; hydro::Settings settings; uint32_t crc; };
struct StoredV1 {
  uint32_t version;
  float spPh, spTds, ph7V, ph4V, tdsK;
  float pumpMl10[4];
  uint32_t phPoints, crc;
};
static_assert(sizeof(Stored) == 52, "Layout NVS StoredV2 harus tetap 52 byte agar kalibrasi lama terbaca");
static_assert(offsetof(Stored, crc) == 48, "Offset CRC StoredV2 harus 48 byte");
static_assert(sizeof(StoredV1) == 48, "Original ESP32-ADC record layout changed");

template<class Record>
static uint32_t checksum(const Record& data) {
  uint32_t crc = 0xffffffff;
  const uint8_t* p = reinterpret_cast<const uint8_t*>(&data);
  for (size_t i = 0; i < offsetof(Record, crc); ++i) {
    crc ^= p[i];
    for (unsigned b = 0; b < 8; ++b) crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
  }
  return ~crc;
}

bool load(hydro::Settings& s) {
  Preferences pref;
  if (!pref.begin("hydro_fresh", true)) return false;
  const size_t size = pref.getBytesLength("settings");
  if (size == sizeof(StoredV1)) {
    StoredV1 legacy{};
    const bool read = pref.getBytes("settings", &legacy, sizeof(legacy)) == sizeof(legacy);
    pref.end();
    if (!read || legacy.version != 1 || legacy.crc != checksum(legacy)) return false;
    hydro::Settings migrated;
    migrated.spPh = legacy.spPh;
    migrated.spTds = legacy.spTds;
    memcpy(migrated.pumpMl10, legacy.pumpMl10, sizeof(migrated.pumpMl10));
    if (!hydro::validSettings(migrated)) return false;
    s = migrated;
    return true;
  }
  Stored record{};
  const bool read = size == sizeof(record) && pref.getBytes("settings", &record, sizeof(record)) == sizeof(record);
  pref.end();
  if (!read || record.version != 2 || record.crc != checksum(record) || !hydro::validSettings(record.settings)) return false;
  s = record.settings;
  return true;
}

bool save(const hydro::Settings& s) {
  if (!hydro::validSettings(s)) return false;
  Stored record{};
  record.version = 2; record.settings = s; record.crc = checksum(record);
  Preferences pref;
  if (!pref.begin("hydro_fresh", false)) return false;
  const bool written = pref.putBytes("settings", &record, sizeof(record)) == sizeof(record);
  pref.end();
  return written;
}

bool loadPumpResume() {
  Preferences pref;
  if (!pref.begin("hydro_fresh", true)) return false;
  const bool enabled = pref.getBool("r5_on", false);
  pref.end();
  return enabled;
}

void savePumpResume(bool enabled) {
  Preferences pref;
  if (!pref.begin("hydro_fresh", false)) return;
  pref.putBool("r5_on", enabled);
  pref.end();
}

static void initDhtPin() {
  gpio_config_t conf{};
  conf.pin_bit_mask = 1ULL << pins::DHT;
  conf.mode = GPIO_MODE_INPUT_OUTPUT_OD;
  conf.pull_up_en = GPIO_PULLUP_ENABLE;
  conf.pull_down_en = GPIO_PULLDOWN_DISABLE;
  conf.intr_type = GPIO_INTR_DISABLE;
  gpio_config(&conf);
  gpio_set_level(static_cast<gpio_num_t>(pins::DHT), 1);
}

void beginSensors() {
  Wire.begin(pins::SDA, pins::SCL, config::I2C_HZ);
  Wire.setTimeOut(50);
  initDhtPin();
}

void resetFilters() {
  emaPhInit = emaTdsInit = false;
  emaPhV = emaTdsV = NAN;
  phJumpStreak = tdsJumpStreak = 0;
  windowCount = windowIndex = 0;
}

static bool stable(const float* values, float tolerance) {
  if (windowCount < 5) return false;
  float lo = values[0], hi = values[0];
  for (unsigned i = 0; i < 5; ++i) { lo = fminf(lo, values[i]); hi = fmaxf(hi, values[i]); }
  return hi - lo <= tolerance;
}

static void updateEmaSafe(float raw, bool rawOk, float jumpThreshold,
                          float& ema, bool& init, uint8_t& jumpStreak) {
  if (!rawOk) {
    init = false;
    jumpStreak = 0;
    ema = raw;
    return;
  }
  if (!init) {
    ema = raw;
    init = true;
    jumpStreak = 0;
    return;
  }
  const float diff = fabsf(raw - ema);
  if (diff > jumpThreshold) {
    // Reject single-sample EMI/ripple spike; snap immediately if real buffer change persists 2 cycles.
    if (++jumpStreak >= 2) {
      ema = raw;
      jumpStreak = 0;
    }
  } else {
    jumpStreak = 0;
    ema += config::SENSOR_EMA_ALPHA * (raw - ema);
  }
}

// Deglitched level wait: requires 3 consecutive opposite samples (~1-2 us) before accepting an edge,
// rejecting sub-microsecond EMI spikes induced by 12V DC pump motors on the DHT22 wire.
static inline int16_t IRAM_ATTR dhtWaitLevel(uint32_t mask, bool level, int64_t timeoutUs) {
  const int64_t start = esp_timer_get_time();
  unsigned changed = 0;
  for (;;) {
    const bool current = (REG_READ(GPIO_IN_REG) & mask) != 0;
    if (current != level) {
      if (++changed >= 3) {
        return static_cast<int16_t>(esp_timer_get_time() - start);
      }
    } else {
      changed = 0;
    }
    if (esp_timer_get_time() - start > timeoutUs) return -1;
  }
}

// Native IRAM-safe DHT22 reader using open-drain GPIO + esp_timer_get_time() microseconds.
// Avoids ESP32 Core 3.x pinMode/periman overhead and Flash cache jitter from Core 0 Wi-Fi/TLS.
static bool IRAM_ATTR readDht22Timing(uint32_t mask, int16_t (&lowUs)[40], int16_t (&highUs)[40]) {
  bool ok = true;
  portENTER_CRITICAL(&dhtMux);
  REG_WRITE(GPIO_OUT_W1TS_REG, mask); // Release open-drain line to HIGH via pull-up.
  if (dhtWaitLevel(mask, false, 50) < 0) ok = false;
  if (ok && dhtWaitLevel(mask, true, 120) < 0) ok = false;
  if (ok && dhtWaitLevel(mask, false, 150) < 0) ok = false;
  if (ok && dhtWaitLevel(mask, true, 150) < 0) ok = false;
  if (ok) {
    for (unsigned i = 0; i < 40; ++i) {
      lowUs[i] = dhtWaitLevel(mask, false, 120);
      highUs[i] = lowUs[i] >= 0 ? dhtWaitLevel(mask, true, 120) : -1;
      if (lowUs[i] < 0 || highUs[i] < 0) {
        ok = false;
        break;
      }
    }
  }
  portEXIT_CRITICAL(&dhtMux);
  return ok;
}

static bool readDht22(float& tempOut, float& humOut, bool recoveryPulse) {
  const gpio_num_t pin = static_cast<gpio_num_t>(pins::DHT);
  const uint32_t mask = 1u << pins::DHT;

  if (recoveryPulse) {
    initDhtPin();
    esp_rom_delay_us(2000);
  }
  gpio_set_level(pin, 1);
  esp_rom_delay_us(250);
  if ((REG_READ(GPIO_IN_REG) & mask) == 0) return false;

  // AM2302/DHT22 start signal: 1.5 ms normal, 3.0 ms during recovery after EMI glitch.
  gpio_set_level(pin, 0);
  esp_rom_delay_us(recoveryPulse ? 3000 : 1500);

  int16_t lowUs[40];
  int16_t highUs[40];
  if (!readDht22Timing(mask, lowUs, highUs)) return false;

  uint8_t data[5] = {};
  for (unsigned i = 0; i < 40; ++i) {
    data[i >> 3] <<= 1;
    if (highUs[i] > lowUs[i]) data[i >> 3] |= 1;
  }
  // Reject all-zero frame (shorted bus passes checksum 0+0+0+0 == 0).
  if (data[0] == 0 && data[1] == 0 && data[2] == 0 && data[3] == 0) return false;
  const uint8_t sum = static_cast<uint8_t>(data[0] + data[1] + data[2] + data[3]);
  if (sum != data[4]) return false;

  const float h = static_cast<float>((static_cast<uint16_t>(data[0]) << 8) | data[1]) * 0.1f;
  const uint16_t rawT = (static_cast<uint16_t>(data[2] & 0x7Fu) << 8) | data[3];
  float t = static_cast<float>(rawT) * 0.1f;
  if (data[2] & 0x80u) t = -t;

  if (!std::isfinite(t) || !std::isfinite(h) || t < -40.0f || t > 80.0f || h < 0.0f || h > 100.0f) {
    return false;
  }
  tempOut = t;
  humOut = h;
  return true;
}

static void pollDht(uint64_t now, hydro::Sensors& s) {
  if (!dhtPolled && now < config::DHT_BOOT_WAIT_MS) return;
  const uint32_t interval = dhtFailStreak >= config::DHT_MAX_FAILS ? config::DHT_BACKOFF_MS : config::DHT_MS;
  if (dhtPolled && now - dhtLast < interval) return;
  dhtPolled = true;
  dhtLast = now;

  float t = NAN, h = NAN;
  if (readDht22(t, h, dhtFailStreak >= 2)) {
    dhtFailStreak = 0;
    s.dhtOk = true;
    s.temp = t;
    s.hum = h;
    s.dhtMs = now;
    return;
  }

  if (dhtFailStreak < 255) ++dhtFailStreak;
  // Hold last valid air temperature/humidity through brief EMI/1-wire glitches before marking invalid.
  const bool canHold = s.dhtOk &&
                       dhtFailStreak < config::DHT_MAX_FAILS &&
                       now >= s.dhtMs &&
                       (now - s.dhtMs) <= config::DHT_STALE_MS;
  if (!canHold) {
    if (dhtFailStreak == config::DHT_MAX_FAILS) {
      Serial.println("[DHT] Gagal baca DHT22 berturut-turut; cek konektor J4 / GPIO4");
    }
    s.dhtOk = false;
    s.temp = NAN;
    s.hum = NAN;
  }
}

void readSensors(const hydro::Settings& cfg, uint64_t now, hydro::Sensors& s) {
  float phMv, tdsMv;
  const AdcResult adc = pollAds1115(now, phMv, tdsMv);
  if (adc == AdcResult::Pending) {
    if (s.sampledMs == 0 || now - s.sampledMs > config::SENSOR_STALE_MS) pollDht(now, s);
    return;
  }
  if (adc == AdcResult::Fault) {
    if (adsFaultStreak < 255) ++adsFaultStreak;
    if (adsFaultStreak <= 3 || (adsFaultStreak % 10) == 0) {
      Serial.printf("[ADC] ADS1115 I2C fault #%u\n", static_cast<unsigned>(adsFaultStreak));
    }
    if (adsFaultStreak >= 3) {
      s.phOk = s.tdsOk = s.phRawOk = s.tdsRawOk = s.phStable = s.tdsStable = false;
      s.ph = s.tds = s.vPh = s.vTds = s.tdsBase = NAN;
      resetFilters();
    }
    pollDht(now, s);
    return;
  }
  adsFaultStreak = 0;

  const float rawVPh = (phMv / 1000.0f) * pins::PH_DIVIDER;
  const float rawVTds = tdsMv / 1000.0f;
  s.phRawOk = phMv >= 100 && phMv < 3050;
  s.tdsRawOk = tdsMv >= 20 && tdsMv <= 3150;

  updateEmaSafe(rawVPh, s.phRawOk, 0.25f, emaPhV, emaPhInit, phJumpStreak);
  updateEmaSafe(rawVTds, s.tdsRawOk, 0.20f, emaTdsV, emaTdsInit, tdsJumpStreak);

  s.vPh = emaPhV;
  s.vTds = emaTdsV;
  const float ph = hydro::phFromVoltage(s.vPh, cfg);
  s.tdsBase = hydro::tdsFromVoltage(s.vTds);
  const float tds = s.tdsBase * cfg.tdsK;

  s.phOk = cfg.phPoints == 3 && s.phRawOk && std::isfinite(ph) && ph >= 0 && ph <= 14;
  s.tdsOk = cfg.tdsCalibrated == 1 && s.tdsRawOk && std::isfinite(tds) && tds >= 0 && tds <= 5000;
  s.ph = s.phOk ? ph : NAN;
  s.tds = s.tdsOk ? tds : NAN;

  phWindow[windowIndex] = s.vPh;
  tdsWindow[windowIndex] = s.vTds;
  windowIndex = (windowIndex + 1) % 5;
  if (windowCount < 5) ++windowCount;

  s.phStable = s.phRawOk && stable(phWindow, .025f);
  s.tdsStable = s.tdsRawOk && stable(tdsWindow, .020f);
  s.sampledMs = now;
  pollDht(now, s);
}

// PCF8574 backpack: P0=RS, P1=RW, P2=EN, P3=backlight, P4..7=D4..7.
static uint8_t lcdAddress = 0;
static bool lcdOnline = false;
static uint8_t lcdErrors = 0;
static char desired[32], shown[32];
static uint64_t lcdLast = 0, lcdRetryAt = 0;

static bool expander(uint8_t value) {
  Wire.beginTransmission(lcdAddress); Wire.write(value);
  return Wire.endTransmission() == 0;
}
static bool nibble(uint8_t value) {
  const uint8_t low  = static_cast<uint8_t>((value | 0x08) & ~0x04);
  const uint8_t high = static_cast<uint8_t>(value | 0x08 | 0x04);
  Wire.beginTransmission(lcdAddress);
  Wire.write(low);
  Wire.write(high);
  Wire.write(low);
  return Wire.endTransmission() == 0;
}
static bool lcdByte(uint8_t value, bool data) {
  const bool ok = nibble((value & 0xf0) | (data ? 1 : 0)) && nibble((value << 4) | (data ? 1 : 0));
  if (ok) delayMicroseconds(50);
  return ok;
}
uint8_t lcdI2cAddress() { return lcdAddress; }

void beginLcd() {
  lcdAddress = 0;
  lcdOnline = false;
  lcdErrors = 0;
  for (uint8_t address : config::LCD_I2C_ADDRESSES) {
    if (address == config::ADS1115_ADDRESS) continue;
    lcdAddress = address; if (expander(0x08)) break; lcdAddress = 0;
  }
  if (!lcdAddress) {
    for (uint8_t addr = 0x20; addr <= 0x3F; ++addr) {
      if (addr > 0x27 && addr < 0x38) continue;
      if (addr == config::ADS1115_ADDRESS) continue;
      lcdAddress = addr; if (expander(0x08)) break; lcdAddress = 0;
    }
  }
  if (!lcdAddress) return;
  delay(50);
  nibble(0x30); delay(5);
  nibble(0x30); delayMicroseconds(200);
  nibble(0x30); delayMicroseconds(200);
  nibble(0x20); delayMicroseconds(200);
  lcdByte(0x28, false);
  lcdByte(0x08, false);
  lcdByte(0x01, false); delay(3);
  lcdByte(0x06, false);
  lcdByte(0x0c, false);
  memset(desired, ' ', 32); memset(shown, 0, 32);
  lcdOnline = true;
}

static void copyLine16(char* dest, const char* src) {
  size_t len = strlen(src);
  if (len > 16) len = 16;
  memcpy(dest, src, len);
}

void updateLcd(const hydro::Snapshot& s, bool wifiOk, uint64_t now) {
  if (!lcdOnline) {
    if (now < lcdRetryAt) return;
    beginLcd();
    if (!lcdOnline) { lcdRetryAt = now + config::LCD_RETRY_MS; return; }
  }
  if (now - lcdLast >= 500) {
    lcdLast = now;
    char a[32], b[32], ph[12], tds[12];
    if (s.sensors.phOk) {
      const bool compactPh = s.sensors.ph >= 10.0f && s.sensors.tdsOk && s.sensors.tds >= 999.5f;
      snprintf(ph, sizeof(ph), compactPh ? "%.1f" : "%.2f", s.sensors.ph);
    } else if (s.settings.phPoints != 3 && s.sensors.phRawOk) {
      snprintf(ph, sizeof(ph), "CAL");
    } else {
      snprintf(ph, sizeof(ph), "ERR");
    }
    if (s.sensors.tdsOk) {
      snprintf(tds, sizeof(tds), "%.0f", s.sensors.tds);
    } else if (s.settings.tdsCalibrated == 0 && s.sensors.tdsRawOk) {
      snprintf(tds, sizeof(tds), "CAL");
    } else {
      snprintf(tds, sizeof(tds), "ERR");
    }
    snprintf(a, sizeof(a), "pH:%s TDS:%s", ph, tds);

    if (s.mixRemaining) {
      snprintf(b, sizeof(b), "%-7.7s %lus", s.state, static_cast<unsigned long>(s.mixRemaining));
    } else if (s.testRemaining) {
      snprintf(b, sizeof(b), "%-9.9s %lus", s.state, static_cast<unsigned long>(s.testRemaining));
    } else if (s.quietSampling) {
      snprintf(b, sizeof(b), "UKUR TENANG...");
    } else if (s.dftResting && ((now / 4000) % 2 == 0)) {
      const unsigned long remMin = static_cast<unsigned long>((s.dftRemaining + 59) / 60);
      snprintf(b, sizeof(b), "DFT JEDA %lum", remMin);
    } else if ((now / 4000) % 2 == 0) {
      snprintf(b, sizeof(b), "%-16.16s", s.state);
    } else if (s.sensors.dhtOk) {
      snprintf(b, sizeof(b), "T:%.1fC H:%.0f%%", s.sensors.temp, s.sensors.hum);
    } else {
      snprintf(b, sizeof(b), "WiFi:%s R5:%s", wifiOk ? "OK" : "--", s.relay[4] ? "ON" : "OFF");
    }
    memset(desired, ' ', 32);
    copyLine16(desired, a); copyLine16(desired + 16, b);
  }
  unsigned writes = 0;
  for (unsigned i = 0; i < 32 && writes < 2; ++i) if (shown[i] != desired[i]) {
    if (!lcdByte(0x80 + (i < 16 ? i : 0x40 + i - 16), false) || !lcdByte(desired[i], true)) {
      if (++lcdErrors >= 2) {
        lcdOnline = false;
        lcdRetryAt = now + config::LCD_RETRY_MS;
      }
      return;
    }
    lcdErrors = 0;
    shown[i] = desired[i];
    ++writes;
  }
}
}
