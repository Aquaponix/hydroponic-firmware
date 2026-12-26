#include "dosing_diagnostics.h"
#include "tinyml_dosing.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace dosing_diagnostics {
Status predict(const char* command, float& after) {
  bool isPh = false;
  if (std::strncmp(command, "MLPH:", 5) == 0) isPh = true;
  else if (std::strncmp(command, "MLTDS:", 6) == 0) isPh = false;
  else return Status::NotDiagnostic;

  const char* input = std::strchr(command, ':') + 1;
  char* end;
  const float before = std::strtof(input, &end);
  if (end == input || *end != ':' || !std::isfinite(before)) return Status::Invalid;
  input = end + 1;
  const float seconds = std::strtof(input, &end);
  if (end == input || *end != '\0' || !std::isfinite(seconds)) return Status::Invalid;

  if (isPh) {
    if (before < 4.0f || before > 8.5f || seconds <= 0.0f || seconds > 2.5f) {
      return Status::OutsideTrainingRange;
    }
    const float delta = tinyml::predictPhDelta(before, 900.0f, false, seconds);
    after = before - delta;
  } else {
    if (before < 100.0f || before > 2400.0f || seconds <= 0.0f || seconds > 3.8f) {
      return Status::OutsideTrainingRange;
    }
    const float delta = tinyml::predictTdsDelta(before, 6.0f, seconds);
    after = before + delta;
  }
  return Status::Ok;
}

bool formatResponse(const char* command, char* response, size_t capacity, int& length) {
  float after = 0;
  const Status status = predict(command, after);
  if (status == Status::NotDiagnostic) return false;

  if (status == Status::Ok) {
    length = std::snprintf(response, capacity, "[TinyML] Prediksi sesudah=%.3f\n", after);
  } else {
    const char* reason = status == Status::Invalid
        ? "Gunakan MLPH:pH:detik / MLTDS:ppm:detik"
        : "Input di luar rentang model TinyML (pH 4-8.5/0-2.5s, TDS 100-2400/0-3.8s)";
    length = std::snprintf(response, capacity, "[TinyML] %s\n", reason);
  }
  return true;
}
}
