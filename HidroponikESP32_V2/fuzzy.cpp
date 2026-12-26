#include "fuzzy.h"
#include "model.h"

namespace hydro {
namespace {
constexpr float PH_INIT_GAIN = 0.15f;
constexpr float PH_INIT_COV = 0.10f;
constexpr float PH_MIN_GAIN = 0.03f;
constexpr float PH_MAX_GAIN = 2.50f;
constexpr float PH_MIN_REF_S = 0.10f;
constexpr float PH_MIN_DELTA = 0.03f;
constexpr float PH_MAX_DELTA = 3.00f;
constexpr float PH_NOISE_VAR = 0.0020f;
constexpr float PH_MIN_COV = 0.0005f;
constexpr float PH_MAX_COV = 0.25f;
constexpr float PH_DAMPING = 0.50f;

constexpr float TDS_INIT_GAIN = 35.0f;
constexpr float TDS_INIT_COV = 400.0f;
constexpr float TDS_MIN_GAIN = 5.0f;
constexpr float TDS_MAX_GAIN = 300.0f;
constexpr float TDS_MIN_REF_S = 0.15f;
constexpr float TDS_MIN_DELTA = 6.0f;
constexpr float TDS_MAX_DELTA = 500.0f;
constexpr float TDS_NOISE_VAR = 72.0f;
constexpr float TDS_MIN_COV = 1.0f;
constexpr float TDS_MAX_COV = 1000.0f;
constexpr float TDS_DAMPING = 0.55f;

constexpr float RLS_FORGETTING = 0.92f;
}  // namespace

void resetAdaptiveGain(bool ph, AdaptiveGain& state) {
  state.gain = ph ? PH_INIT_GAIN : TDS_INIT_GAIN;
  state.covariance = ph ? PH_INIT_COV : TDS_INIT_COV;
  state.observations = 0;
}

bool updateAdaptiveGain(bool ph, AdaptiveGain& state, float refSeconds, float observedDelta) {
  if (!std::isfinite(refSeconds) || !std::isfinite(observedDelta)) return false;
  const float minRef = ph ? PH_MIN_REF_S : TDS_MIN_REF_S;
  const float minDelta = ph ? PH_MIN_DELTA : TDS_MIN_DELTA;
  const float maxDelta = ph ? PH_MAX_DELTA : TDS_MAX_DELTA;
  if (refSeconds < minRef || observedDelta < minDelta || observedDelta > maxDelta) return false;

  const float minGain = ph ? PH_MIN_GAIN : TDS_MIN_GAIN;
  const float maxGain = ph ? PH_MAX_GAIN : TDS_MAX_GAIN;
  const float minCov = ph ? PH_MIN_COV : TDS_MIN_COV;
  const float maxCov = ph ? PH_MAX_COV : TDS_MAX_COV;
  const float noiseVar = ph ? PH_NOISE_VAR : TDS_NOISE_VAR;

  if (!std::isfinite(state.gain) || state.gain <= 0 ||
      !std::isfinite(state.covariance) || state.covariance <= 0) {
    resetAdaptiveGain(ph, state);
  }

  const float p = clamp(state.covariance / RLS_FORGETTING, minCov, maxCov);
  const float denom = p * refSeconds * refSeconds + noiseVar;
  if (!std::isfinite(denom) || denom <= 0) return false;

  const float kGain = (p * refSeconds) / denom;
  const float innovation = observedDelta - state.gain * refSeconds;
  state.gain = clamp(state.gain + kGain * innovation, minGain, maxGain);
  state.covariance = clamp((1.0f - kGain * refSeconds) * p, minCov, maxCov);
  if (state.observations < 255) ++state.observations;
  return true;
}

static uint32_t doseCapMs(bool ph, float error) {
  if (ph) {
    return error <= config::PH_NEAR_TARGET_ERR ? config::MAX_PH_NEAR_DOSE_MS : config::MAX_PH_DOSE_MS;
  }
  return error <= config::TDS_NEAR_TARGET_ERR ? config::MAX_AB_NEAR_DOSE_MS : config::MAX_AB_DOSE_MS;
}

uint32_t fuzzyDuration(bool ph, float error, float delta, float k) {
  if (!std::isfinite(error) || !std::isfinite(delta) || !std::isfinite(k) || error <= 0 || k <= 0) return 0;
  const float x = clamp(error / (ph ? 1.2f : 600.f), 0, 1);
  const float trend = clamp(delta / (ph ? .3f : 150.f), -1, 1);
  const float e[3] = {fmaxf(0, 1 - 2 * x), 1 - fabsf(2 * x - 1), fmaxf(0, 2 * x - 1)};
  const float d[3] = {fmaxf(0, -trend), 1 - fabsf(trend), fmaxf(0, trend)};
  // Aturan bertahap lembut agar pH dan TDS mendarat presisi tanpa overshoot.
  const float phRules[3][3] = {{200, 300, 450}, {350, 550, 800}, {600, 900, 1200}};
  const float abRules[3][3] = {{300, 500, 750}, {600, 1000, 1400}, {1000, 1600, 2200}};
  float weighted = 0, weight = 0;
  for (unsigned i = 0; i < 3; ++i) for (unsigned j = 0; j < 3; ++j) {
    const float w = e[i] * d[j];
    weight += w; weighted += w * (ph ? phRules[i][j] : abRules[i][j]);
  }
  if (weight <= 0) return 0;
  const float maxMs = static_cast<float>(doseCapMs(ph, error));
  return static_cast<uint32_t>(lroundf(clamp(weighted / weight * clamp(k, .25f, 4.f), 100.0f, maxMs)));
}

uint32_t hybridDuration(bool ph, float error, float delta, float k, const AdaptiveGain& state) {
  const uint32_t fuzzyMs = fuzzyDuration(ph, error, delta, k);
  if (fuzzyMs == 0 || state.observations == 0) return fuzzyMs;
  if (!std::isfinite(state.gain) || state.gain <= 0) return fuzzyMs;

  const float damping = ph ? PH_DAMPING : TDS_DAMPING;
  const float refSeconds = damping * (error / state.gain);
  const float adaptiveMs = refSeconds * 1000.0f * clamp(k, 0.25f, 4.0f);
  if (!std::isfinite(adaptiveMs)) return fuzzyMs;
  const float maxMs = static_cast<float>(doseCapMs(ph, error));
  return static_cast<uint32_t>(lroundf(clamp(adaptiveMs, 100.0f, maxMs)));
}
}
