#pragma once
#include <stdint.h>

namespace hardware {
enum class AdcResult : uint8_t { Pending, Ready, Fault };
AdcResult pollAds1115(uint64_t now, float& phMv, float& tdsMv);
}
