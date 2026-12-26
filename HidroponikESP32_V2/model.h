#pragma once
#include <stddef.h>
#include <stdint.h>
#include <math.h>
#include <cmath>
#include "setting.h"

namespace hydro {
constexpr size_t COMMAND_SIZE = 64;
constexpr size_t MESSAGE_SIZE = 160;
// Layout identik dengan HidroponikESP32 v1 & sketch kalibrasi agar NVS 52-byte 100% kompatibel.
struct Settings {
  float spPh = config::DEFAULT_PH_TARGET, spTds = config::DEFAULT_TDS_TARGET_PPM;
  float ph7V = config::DEFAULT_PH7_VOLTS, ph4V = config::DEFAULT_PH4_VOLTS;
  float tdsK = config::DEFAULT_TDS_FACTOR;
  float pumpMl10[4] = {
    config::DEFAULT_PUMP_ML10[0], config::DEFAULT_PUMP_ML10[1],
    config::DEFAULT_PUMP_ML10[2], config::DEFAULT_PUMP_ML10[3]
  };
  uint32_t phPoints = 0;      // 0=default, 1=baru pH7, 3=lengkap (pH7 & pH4).
  uint32_t tdsCalibrated = 0; // 0=belum, 1=terkalibrasi.
};
struct Sensors {
  float ph = NAN, tds = NAN, temp = NAN, hum = NAN;
  float vPh = NAN, vTds = NAN, tdsBase = NAN;
  bool phOk = false, tdsOk = false, dhtOk = false;
  bool phStable = false, tdsStable = false;
  bool phRawOk = false, tdsRawOk = false;
  uint64_t sampledMs = 0, dhtMs = 0;
};
enum class CommandKind : uint8_t { Invalid, Pump, SetPh, SetTds, Test, Test10, CalPh7, CalPh4, CalTds, CalPump, Discarded };
struct Command {
  CommandKind kind = CommandKind::Invalid;
  uint8_t relay = 0; // 1-based
  float value = 0;
  bool fromCloud = false;
  char raw[COMMAND_SIZE] = {};
};
enum class State : uint8_t { Warmup, Optimal, PhUp, PhDown, DoseA, GapAB, DoseB, MixAB, MixPh,
  Test, Test10, SensorError, Paused, CalHold, TdsLimit, DoseLimit };
struct Snapshot {
  Settings settings;
  Sensors sensors;
  bool relay[5] = {};
  bool calibrationHold = false;
  bool quietSampling = false; // True saat R5 dijeda 20 detik khusus untuk pengukuran tenang 1 PSU.
  bool latchedReading = false;// True saat pH/TDS yang ditampilkan berasal dari latch pengukuran tenang terakhir.
  bool dftResting = false;    // True saat R5 sedang fase istirahat otomatis DFT (bukan PAUSED R5 manual).
  uint32_t mixRemaining = 0, testRemaining = 0, lastDoseMs = 0, dftRemaining = 0;
  uint32_t commandSeq = 0, eventsDropped = 0;
  uint64_t monotonicMs = 0;
  char state[16] = "WARMUP";
  char commandStatus[MESSAGE_SIZE] = "Siap; sirkulasi OFF saat boot";
  char lastCommand[COMMAND_SIZE] = {};
};
struct Event {
  Snapshot snapshot;
  char type[12] = {};
  char message[MESSAGE_SIZE] = {};
};
using EventSink = void (*)(const Event&, void*);

float clamp(float value, float low, float high);
float pumpFactor(float ml10);
bool validSettings(const Settings& settings);
bool parseCommand(const char* text, Command& out);
float phFromVoltage(float poVolts, const Settings& settings);
float tdsFromVoltage(float volts);
}
