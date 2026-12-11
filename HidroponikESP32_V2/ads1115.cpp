#include "ads1115.h"
#include "setting.h"
#include <Wire.h>

namespace hardware {
namespace {
constexpr uint8_t CONVERSION = 0x00;
constexpr uint8_t CONFIGURATION = 0x01;
constexpr uint16_t OS = 0x8000;
constexpr uint16_t SINGLE_SHOT_128_SPS = 0x0383; // ±4.096 V, single-shot, comparator OFF.
constexpr float MV_PER_COUNT = 0.125f;
constexpr uint64_t CONVERSION_WAIT_MS = 9;
constexpr uint64_t CONVERSION_TIMEOUT_MS = 50;
// 10 samples at 24 ms spacing = 240 ms = exactly 12 full 50 Hz mains cycles (2x 5-phase cycles).
// Trimming 1 lowest + 1 highest and averaging middle 8 rejects 97.6% of 50/100 Hz hum plus single spikes.
constexpr unsigned SAMPLE_COUNT = 10;
constexpr uint8_t INPUT_CHANNELS[] = {config::ADS1115_PH_CHANNEL, config::ADS1115_TDS_CHANNEL};
static_assert(config::ADS1115_ADDRESS >= 0x48 && config::ADS1115_ADDRESS <= 0x4b,
              "Invalid ADS1115 I2C address");
static_assert(INPUT_CHANNELS[0] < 4 && INPUT_CHANNELS[1] < 4 &&
              INPUT_CHANNELS[0] != INPUT_CHANNELS[1], "Choose two distinct ADS1115 inputs");

int16_t samples[2][SAMPLE_COUNT] = {};
unsigned sampleIndex = 0, sensorIndex = 0;
bool sampling = false, converting = false;
uint64_t lastStart = 0, conversionStart = 0;
uint16_t activeConfig = 0;

bool readRegisterOnce(uint8_t reg, uint16_t& value) {
  const uint8_t address = config::ADS1115_ADDRESS;
  Wire.beginTransmission(address);
  Wire.write(reg);
  // Standard STOP before requestFrom (ADS1115 datasheet 9.5.3) for clean I2C sharing with PCF8574 LCD.
  if (Wire.endTransmission(true) != 0 ||
      Wire.requestFrom(address, static_cast<uint8_t>(2)) != 2) return false;
  const int high = Wire.read(), low = Wire.read();
  if (high < 0 || low < 0) return false;
  value = static_cast<uint16_t>((high << 8) | low);
  return true;
}

bool readRegister(uint8_t reg, uint16_t& value) {
  return readRegisterOnce(reg, value) || readRegisterOnce(reg, value);
}

bool startConversion(uint8_t channel) {
  activeConfig = static_cast<uint16_t>(((4u + channel) << 12) | SINGLE_SHOT_128_SPS);
  const uint16_t value = activeConfig | OS;
  for (unsigned attempt = 0; attempt < 2; ++attempt) {
    Wire.beginTransmission(config::ADS1115_ADDRESS);
    Wire.write(CONFIGURATION);
    Wire.write(static_cast<uint8_t>(value >> 8));
    Wire.write(static_cast<uint8_t>(value));
    if (Wire.endTransmission() == 0) return true;
  }
  return false;
}

AdcResult fault() {
  sampling = false;
  converting = false;
  return AdcResult::Fault;
}

void insertSample(int16_t (&values)[SAMPLE_COUNT], unsigned index, int16_t value) {
  while (index > 0 && value < values[index - 1]) {
    values[index] = values[index - 1];
    --index;
  }
  values[index] = value;
}

float trimmedMean(const int16_t (&values)[SAMPLE_COUNT]) {
  int32_t sum = 0;
  for (unsigned i = 1; i < SAMPLE_COUNT - 1; ++i) sum += values[i];
  return static_cast<float>(sum) / static_cast<float>(SAMPLE_COUNT - 2);
}
}

AdcResult pollAds1115(uint64_t now, float& phMv, float& tdsMv) {
  if (!sampling) {
    if (now - lastStart < config::SENSOR_MS) return AdcResult::Pending;
    sampling = true;
    lastStart = now;
    sampleIndex = sensorIndex = 0;
  }
  if (!converting) {
    if (!startConversion(INPUT_CHANNELS[sensorIndex])) return fault();
    converting = true;
    conversionStart = now;
    return AdcResult::Pending;
  }
  if (now - conversionStart < CONVERSION_WAIT_MS) return AdcResult::Pending;

  uint16_t configWord;
  if (!readRegister(CONFIGURATION, configWord) || (configWord & ~OS) != activeConfig)
    return fault();
  if (!(configWord & OS))
    return now - conversionStart >= CONVERSION_TIMEOUT_MS ? fault() : AdcResult::Pending;

  uint16_t raw;
  if (!readRegister(CONVERSION, raw)) return fault();
  const int32_t signedRaw = raw < 0x8000 ? raw : static_cast<int32_t>(raw) - 0x10000;
  insertSample(samples[sensorIndex], sampleIndex, static_cast<int16_t>(signedRaw));
  converting = false;
  if (++sampleIndex < SAMPLE_COUNT) return AdcResult::Pending;
  sampleIndex = 0;
  if (++sensorIndex < 2) return AdcResult::Pending;

  sampling = false;
  phMv = trimmedMean(samples[0]) * MV_PER_COUNT;
  tdsMv = trimmedMean(samples[1]) * MV_PER_COUNT;
  return AdcResult::Ready;
}
}
