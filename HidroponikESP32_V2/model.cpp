#include "model.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace hydro {
float clamp(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
float pumpFactor(float ml10) {
  return std::isfinite(ml10) && ml10 > 0 ? clamp(config::PUMP_REFERENCE_ML10 / ml10, .25f, 4.f) : 1.f;
}
bool validSettings(const Settings& s) {
  const float values[] = {s.spPh, s.spTds, s.ph7V, s.ph4V, s.tdsK};
  for (float v : values) if (!std::isfinite(v)) return false;
  if (s.spPh < 4.5f || s.spPh > 7.5f || s.spTds < 300 || s.spTds > 2500 ||
      s.ph7V < .15f || s.ph7V > 4.5f || s.ph4V < .15f || s.ph4V > 4.5f ||
      s.tdsK < .2f || s.tdsK > 5.f) return false;
  if (s.phPoints != 0 && s.phPoints != 1 && s.phPoints != 3) return false;
  if (s.tdsCalibrated > 1) return false;
  if (s.phPoints != 1 && s.ph4V - s.ph7V < .08f) return false;
  for (float v : s.pumpMl10) if (!std::isfinite(v) || v < 1 || v > 150) return false;
  return true;
}
static bool number(const char* text, float& result) {
  if (!text || !*text) return false;
  const size_t length = strlen(text);
  if (text[0] < '0' || text[0] > '9' || text[length - 1] < '0' || text[length - 1] > '9') return false;
  unsigned digits = 0, dots = 0;
  for (const char* p = text; *p; ++p) {
    if (*p >= '0' && *p <= '9') ++digits;
    else if (*p == '.' && ++dots == 1) {}
    else return false;
  }
  if (!digits) return false;
  char* end = nullptr;
  result = strtof(text, &end);
  return end && *end == '\0' && std::isfinite(result);
}
bool parseCommand(const char* text, Command& out) {
  out = Command{};
  if (!text || !*text || strlen(text) >= COMMAND_SIZE) return false;
  snprintf(out.raw, sizeof(out.raw), "%s", text);
  if (!strcmp(text, "SETPOMPA:0") || !strcmp(text, "SETPOMPA:1")) {
    out.kind = CommandKind::Pump; out.value = text[9] == '1'; return true;
  }
  if (!strcmp(text, "CALPH7")) { out.kind = CommandKind::CalPh7; return true; }
  if (!strcmp(text, "CALPH4")) { out.kind = CommandKind::CalPh4; return true; }
  if ((!strncmp(text, "TEST:", 5) && strlen(text) == 6 && text[5] >= '1' && text[5] <= '5') ||
      (!strncmp(text, "TEST10:", 7) && strlen(text) == 8 && text[7] >= '1' && text[7] <= '4')) {
    out.kind = text[4] == ':' ? CommandKind::Test : CommandKind::Test10;
    out.relay = static_cast<uint8_t>((text[4] == ':' ? text[5] : text[7]) - '0');
    return true;
  }
  if (!strncmp(text, "CALPUMP:", 8) && text[8] >= '1' && text[8] <= '4' && text[9] == ':') {
    float ml = 0;
    if (!number(text + 10, ml) || ml < 1 || ml > 150) return false;
    out.kind = CommandKind::CalPump; out.relay = static_cast<uint8_t>(text[8] - '0'); out.value = ml; return true;
  }
  const char* arg = nullptr; float lo = 0, hi = 0;
  if (!strncmp(text, "SETPH:", 6)) { out.kind = CommandKind::SetPh; arg = text + 6; lo = 4.5f; hi = 7.5f; }
  else if (!strncmp(text, "SETTDS:", 7)) { out.kind = CommandKind::SetTds; arg = text + 7; lo = 300; hi = 2500; }
  else if (!strncmp(text, "CALTDS:", 7)) { out.kind = CommandKind::CalTds; arg = text + 7; lo = config::CAL_TDS_MIN_PPM; hi = config::CAL_TDS_MAX_PPM; }
  if (!arg || !number(arg, out.value) || out.value < lo || out.value > hi) { out.kind = CommandKind::Invalid; return false; }
  return true;
}
float phFromVoltage(float v, const Settings& s) {
  if (!std::isfinite(v) || !std::isfinite(s.ph7V) || !std::isfinite(s.ph4V) || s.ph4V - s.ph7V < .08f) return NAN;
  return config::CAL_PH7_VALUE + (config::CAL_PH4_VALUE - config::CAL_PH7_VALUE) * (v - s.ph7V) / (s.ph4V - s.ph7V);
}
float tdsFromVoltage(float v) {
  if (!std::isfinite(v) || v < 0) return NAN;
  const float c = v / (1.f + .02f * (config::TDS_REFERENCE_C - 25.f));
  return (133.42f * c * c * c - 255.86f * c * c + 857.39f * c) * .5f;
}
}
