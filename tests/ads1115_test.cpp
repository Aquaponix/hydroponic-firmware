#include "ads1115.h"
#include "setting.h"
#include <Wire.h>
#include <assert.h>
#include <stdio.h>

TwoWire Wire;

int main() {
  using hardware::AdcResult;
  using hardware::pollAds1115;
  Wire.expectedAddress = config::ADS1115_ADDRESS;
  const uint64_t interval = config::SENSOR_MS;
  float phMv = -1, tdsMv = -1;

  assert(pollAds1115(interval - 1, phMv, tdsMv) == AdcResult::Pending);
  assert(Wire.starts[0] == 0);
  assert(pollAds1115(interval, phMv, tdsMv) == AdcResult::Pending);
  assert(Wire.lastConfig == 0xc383);
  assert(pollAds1115(interval + 5, phMv, tdsMv) == AdcResult::Pending);
  assert(phMv == -1 && tdsMv == -1);

  AdcResult result = AdcResult::Pending;
  for (uint64_t now = interval + 20; now < interval + 1000; now += 20) {
    result = pollAds1115(now, phMv, tdsMv);
    if (result != AdcResult::Pending) break;
  }
  assert(result == AdcResult::Ready);
  assert(Wire.starts[0] == 10 && Wire.starts[1] == 10);
  assert(Wire.lastConfig == 0xd383);
  assert(phMv == 2000 && tdsMv == 1000);

  uint64_t now = interval * 3;
  Wire.connected = false;
  assert(pollAds1115(now, phMv, tdsMv) == AdcResult::Fault);
  assert(pollAds1115(now + 20, phMv, tdsMv) == AdcResult::Pending);
  assert(phMv == 2000 && tdsMv == 1000);

  now += interval;
  Wire.connected = true;
  Wire.wrongConfig = true;
  assert(pollAds1115(now, phMv, tdsMv) == AdcResult::Pending);
  assert(pollAds1115(now + 20, phMv, tdsMv) == AdcResult::Fault);

  now += interval;
  Wire.wrongConfig = false;
  Wire.stalled = true;
  assert(pollAds1115(now, phMv, tdsMv) == AdcResult::Pending);
  assert(pollAds1115(now + 20, phMv, tdsMv) == AdcResult::Pending);
  assert(pollAds1115(now + 60, phMv, tdsMv) == AdcResult::Fault);

  now += interval;
  Wire.stalled = false;
  Wire.shortRead = true;
  assert(pollAds1115(now, phMv, tdsMv) == AdcResult::Pending);
  assert(pollAds1115(now + 20, phMv, tdsMv) == AdcResult::Fault);
  puts("ADS1115 register, channel, median, and fault checks passed.");
}
