#include "dosing_diagnostics.h"
#include "dosing_diagnostics_model.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace dosing_diagnostics {
Status predict(const char* command, float& after) {
  const Model* model;
  if (std::strncmp(command, "MLPH:", 5) == 0) model = &PH_DOWN;
  else if (std::strncmp(command, "MLTDS:", 6) == 0) model = &NUTRIENT;
  else return Status::NotDiagnostic;

  const char* input = std::strchr(command, ':') + 1;
  char* end;
  const float before = std::strtof(input, &end);
  if (end == input || *end != ':' || !std::isfinite(before)) return Status::Invalid;
  input = end + 1;
  const float seconds = std::strtof(input, &end);
  if (end == input || *end != '\0' || !std::isfinite(seconds)) return Status::Invalid;

  const float features[] = {before, seconds};
  float change = model->intercept;
  for (unsigned i = 0; i < 2; ++i) {
    if (features[i] < model->minimum[i] || features[i] > model->maximum[i])
      return Status::OutsideTrainingRange;
    change += model->weights[i] * ((features[i] - model->center[i]) / model->scale[i]);
  }
  after = before + change;
  return Status::Ok;
}

bool formatResponse(const char* command, char* response, size_t capacity, int& length) {
  float after = 0;
  const Status status = predict(command, after);
  if (status == Status::NotDiagnostic) return false;

  if (status == Status::Ok) {
    length = std::snprintf(response, capacity, "[ML] Simulasi sesudah=%.3f\n", after);
  } else {
    const char* reason = status == Status::Invalid
        ? "Gunakan MLPH:pH:detik / MLTDS:ppm:detik"
        : "Input di luar rentang data latih";
    length = std::snprintf(response, capacity, "[ML] %s\n", reason);
  }
  return true;
}
}
