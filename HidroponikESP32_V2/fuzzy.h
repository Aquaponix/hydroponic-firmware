#pragma once
#include <stdint.h>

namespace hydro {
struct AdaptiveGain {
  float gain = 0;        // Learned delta reading per reference-pump second (at 20 mL / 10 s).
  float covariance = 0;  // 1D Recursive Least Squares uncertainty.
  uint8_t observations = 0;
};

void resetAdaptiveGain(bool ph, AdaptiveGain& state);
bool updateAdaptiveGain(bool ph, AdaptiveGain& state, float refSeconds, float observedDelta);
uint32_t fuzzyDuration(bool ph, float error, float deltaError, float pumpK);
uint32_t hybridDuration(bool ph, float error, float deltaError, float pumpK,
                        const AdaptiveGain& state);
}
