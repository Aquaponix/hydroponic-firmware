#include "tinyml_dosing.h"
#include "tinyml_dosing_model.h"
#include "model.h"
#include <cmath>
#include <math.h>

namespace tinyml {
namespace {

constexpr float ALPHA_INIT = 1.0f;
constexpr float COV_INIT = 1.20f;
constexpr float ALPHA_MIN = 0.18f;
constexpr float ALPHA_MAX = 6.00f;
constexpr float COV_MIN = 0.008f;
constexpr float COV_MAX = 2.00f;
constexpr float RLS_FORGETTING = 0.90f;

constexpr float PH_MIN_PRED = 0.015f;
constexpr float PH_MIN_OBS = 0.02f;
constexpr float PH_MAX_OBS = 3.00f;
constexpr float PH_NOISE_VAR = 0.0020f;

constexpr float TDS_MIN_PRED = 5.0f;
constexpr float TDS_MIN_OBS = 6.0f;
constexpr float TDS_MAX_OBS = 600.0f;
constexpr float TDS_NOISE_VAR = 90.0f;

float runMlp(const MlpModel& m, const float raw[INPUT_DIM]) {
  float x[INPUT_DIM];
  for (unsigned i = 0; i < INPUT_DIM; ++i) {
    x[i] = (raw[i] - m.mean[i]) / m.scale[i];
  }
  float h1[H1_DIM];
  for (unsigned j = 0; j < H1_DIM; ++j) {
    float acc = m.b1[j];
    for (unsigned i = 0; i < INPUT_DIM; ++i) acc += m.w1[j][i] * x[i];
    h1[j] = acc > 0.0f ? acc : 0.0f;
  }
  float h2[H2_DIM];
  for (unsigned k = 0; k < H2_DIM; ++k) {
    float acc = m.b2[k];
    for (unsigned j = 0; j < H1_DIM; ++j) acc += m.w2[k][j] * h1[j];
    h2[k] = acc > 0.0f ? acc : 0.0f;
  }
  float y = m.b3;
  for (unsigned k = 0; k < H2_DIM; ++k) y += m.w3[k] * h2[k];
  return (std::isfinite(y) && y > 0.0f) ? y : 0.0f;
}

uint32_t doseCapMs(bool isPh, float error) {
  if (isPh) {
    return error <= config::PH_NEAR_TARGET_ERR ? config::MAX_PH_NEAR_DOSE_MS : config::MAX_PH_DOSE_MS;
  }
  return error <= config::TDS_NEAR_TARGET_ERR ? config::MAX_AB_NEAR_DOSE_MS : config::MAX_AB_DOSE_MS;
}

}  // namespace

void resetResidualGain(ResidualGain& state) {
  state.alpha = ALPHA_INIT;
  state.covariance = COV_INIT;
  state.observations = 0;
}

bool updateResidualGain(bool isPh, ResidualGain& state, float predictedBaseDelta, float observedProgress) {
  if (!std::isfinite(predictedBaseDelta) || !std::isfinite(observedProgress)) return false;
  const float minPred = isPh ? PH_MIN_PRED : TDS_MIN_PRED;
  const float minObs = isPh ? PH_MIN_OBS : TDS_MIN_OBS;
  const float maxObs = isPh ? PH_MAX_OBS : TDS_MAX_OBS;
  if (predictedBaseDelta < minPred || observedProgress < minObs || observedProgress > maxObs) return false;

  if (!std::isfinite(state.alpha) || state.alpha <= 0.0f ||
      !std::isfinite(state.covariance) || state.covariance <= 0.0f) {
    resetResidualGain(state);
  }

  const float noiseVar = isPh ? PH_NOISE_VAR : TDS_NOISE_VAR;
  const float p = hydro::clamp(state.covariance / RLS_FORGETTING, COV_MIN, COV_MAX);
  const float denom = p * predictedBaseDelta * predictedBaseDelta + noiseVar;
  if (!std::isfinite(denom) || denom <= 0.0f) return false;

  const float kGain = (p * predictedBaseDelta) / denom;
  const float innovation = observedProgress - state.alpha * predictedBaseDelta;
  state.alpha = hydro::clamp(state.alpha + kGain * innovation, ALPHA_MIN, ALPHA_MAX);
  state.covariance = hydro::clamp((1.0f - kGain * predictedBaseDelta) * p, COV_MIN, COV_MAX);
  if (state.observations < 255) ++state.observations;
  return true;
}

float predictPhDelta(float currentPh, float currentTds, bool isUp, float refSeconds) {
  if (!std::isfinite(currentPh) || !std::isfinite(currentTds) || !std::isfinite(refSeconds) || refSeconds <= 0.0f) {
    return 0.0f;
  }
  const float phC = hydro::clamp(currentPh, 4.0f, 8.5f);
  const float tdsC = hydro::clamp(currentTds, 100.0f, 2400.0f);
  const float durC = hydro::clamp(refSeconds, 0.02f, 2.5f);
  const float feat[INPUT_DIM] = {phC, tdsC, isUp ? 1.0f : 0.0f, durC};
  return runMlp(PH_MODEL, feat);
}

float predictTdsDelta(float currentTds, float currentPh, float refSeconds) {
  if (!std::isfinite(currentTds) || !std::isfinite(currentPh) || !std::isfinite(refSeconds) || refSeconds <= 0.0f) {
    return 0.0f;
  }
  const float tdsC = hydro::clamp(currentTds, 100.0f, 2400.0f);
  const float phC = hydro::clamp(currentPh, 4.0f, 8.5f);
  const float durC = hydro::clamp(refSeconds, 0.02f, 3.8f);
  const float feat[INPUT_DIM] = {tdsC, phC, durC, tdsC * durC * 0.001f};
  return runMlp(TDS_MODEL, feat);
}

DosePlan mpcDoseDuration(bool isPh, float absError, float deltaError,
                         float currentPh, float currentTds, bool isUp,
                         float pumpK, const ResidualGain& state) {
  DosePlan plan{};
  if (!std::isfinite(absError) || !std::isfinite(deltaError) || !std::isfinite(pumpK) ||
      absError <= 0.0f || pumpK <= 0.0f) {
    return plan;
  }

  const float kClamped = hydro::clamp(pumpK, 0.25f, 4.0f);
  const float maxMs = static_cast<float>(doseCapMs(isPh, absError));
  const float alpha = (std::isfinite(state.alpha) && state.alpha > 0.0f) ? state.alpha : ALPHA_INIT;
  const float cov = (std::isfinite(state.covariance) && state.covariance > 0.0f) ? state.covariance : COV_INIT;
  const float sigmaAlpha = sqrtf(cov);
  const bool isCold = state.observations == 0;

  const float trendScale = isPh ? 0.30f : 150.0f;
  const float trend = hydro::clamp(deltaError / trendScale, -1.0f, 1.0f);
  const float baseFrac = isCold ? 0.80f : 0.94f;
  float targetStep = absError * (trend >= 0.0f ? baseFrac : (baseFrac + 0.10f * trend));
  if (targetStep < 0.55f * absError) targetStep = 0.55f * absError;

  const float errScale = fmaxf(isPh ? 0.15f : 40.0f, absError);
  const float riskBeta = isCold ? 1.45f : 0.90f;

  constexpr unsigned GRID_N = 16;
  float bestMs = 100.0f;
  float bestPredBase = 0.0f;
  float bestCost = 1e30f;

  for (unsigned idx = 0; idx < GRID_N; ++idx) {
    const float frac = static_cast<float>(idx) / static_cast<float>(GRID_N - 1);
    const float uMs = 100.0f + (maxMs - 100.0f) * frac;
    const float refSec = (uMs * 0.001f) / kClamped;
    const float predBase = isPh
        ? predictPhDelta(currentPh, currentTds, isUp, refSec)
        : predictTdsDelta(currentTds, currentPh, refSec);

    const float predMean = alpha * predBase;
    const float predUpper = (alpha + riskBeta * sigmaAlpha) * predBase;
    const float rem = (targetStep - predMean) / errScale;
    const float worstOs = fmaxf(0.0f, predUpper - absError) / errScale;
    const float effort = uMs / maxMs;

    const float cost = rem * rem + 12.0f * worstOs * worstOs + 0.03f * effort * effort;
    if (cost < bestCost) {
      bestCost = cost;
      bestMs = uMs;
      bestPredBase = predBase;
    }
  }

  plan.durationMs = static_cast<uint32_t>(lroundf(hydro::clamp(bestMs, 100.0f, maxMs)));
  plan.predictedBaseDelta = bestPredBase;
  return plan;
}

}  // namespace tinyml
