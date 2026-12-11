#pragma once
#include "model.h"

namespace hardware {
uint64_t monotonicMs();
const char* resetReasonName();
void safeOutputs();
void writeRelays(const bool (&active)[5]);
bool load(hydro::Settings& settings);
bool save(const hydro::Settings& settings);
bool loadPumpResume();
void savePumpResume(bool enabled);
void beginSensors();
void resetFilters();
void readSensors(const hydro::Settings& settings, uint64_t now, hydro::Sensors& sensors);
void beginLcd();
uint8_t lcdI2cAddress();
void updateLcd(const hydro::Snapshot& snapshot, bool wifiOk, uint64_t now);
}
