#pragma once
#include <stdint.h>

namespace tinyml {

struct ResidualGain {
  float alpha = 1.0f;      // Learned residual tank sensitivity multiplier: delta_obs = alpha * delta_mlp.
  float covariance = 1.2f; // Online 1D RLS uncertainty covariance P.
  uint8_t observations = 0;
};

struct DosePlan {
  uint32_t durationMs = 0;
  float predictedBaseDelta = 0.0f; // Nominal TinyML MLP delta (before alpha scaling) for online RLS update.
};

void resetResidualGain(ResidualGain& state);
bool updateResidualGain(bool isPh, ResidualGain& state, float predictedBaseDelta, float observedProgress);

// On-device TinyML MLP (4 -> 12 -> 8 -> 1, ReLU) forward dynamics surrogates.
float predictPhDelta(float currentPh, float currentTds, bool isUp, float refSeconds);
float predictTdsDelta(float currentTds, float currentPh, float refSeconds);

// Uncertainty-Aware TinyML Model Predictive Control (ML-MPC) with asymmetric anti-overshoot cost.
DosePlan mpcDoseDuration(bool isPh, float absError, float deltaError,
                         float currentPh, float currentTds, bool isUp,
                         float pumpK, const ResidualGain& state);

}  // namespace tinyml
