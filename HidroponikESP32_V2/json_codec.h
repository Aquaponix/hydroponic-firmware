#pragma once
#define ARDUINOJSON_ENABLE_ARDUINO_STRING 0
#define ARDUINOJSON_ENABLE_STD_STRING 0
#include <ArduinoJson.h>
#include <cmath>
#include <string.h>
#include "shared.h"

// ArduinoJson 7 custom bounded arena allocator (Core 0 only).
// Emits exact 48 telemetry fields & 19 history fields matching Firebase RTDB v1 contract.
class JsonCodec {
  class Arena : public ArduinoJson::Allocator {
    alignas(max_align_t) uint8_t data_[16384];
    size_t used_ = 0;
    struct alignas(max_align_t) Header { size_t size; };
   public:
    void reset() { used_ = 0; }
    void* allocate(size_t size) override {
      constexpr size_t alignment = alignof(max_align_t);
      const size_t rounded = (size + alignment - 1) & ~(alignment - 1);
      if (rounded > sizeof(data_) || used_ + sizeof(Header) + rounded > sizeof(data_)) return nullptr;
      Header* h = reinterpret_cast<Header*>(data_ + used_);
      h->size = size;
      used_ += sizeof(Header) + rounded;
      return h + 1;
    }
    void deallocate(void*) override {}
    void* reallocate(void* pointer, size_t size) override {
      if (!pointer) return allocate(size);
      Header* h = static_cast<Header*>(pointer) - 1;
      if (size <= h->size) return pointer;
      void* p = allocate(size);
      if (p) memcpy(p, pointer, h->size);
      return p;
    }
  } arena_;

 public:
  JsonDocument doc;
  JsonCodec() : doc(&arena_) {}
  void reset() { doc.clear(); arena_.reset(); }
  bool parse(const char* json) {
    reset();
    return !deserializeJson(doc, json, DeserializationOption::NestingLimit(4)) && !doc.overflowed();
  }
  bool write(char* destination, size_t capacity) {
    if (doc.overflowed() || measureJson(doc) >= capacity) return false;
    return serializeJson(doc, destination, capacity) > 0;
  }
  void common(const hydro::Snapshot& s) {
    const auto& v = s.sensors;
    doc["ph"] = v.phOk ? v.ph : NAN;
    doc["tds"] = v.tdsOk ? v.tds : NAN;
    doc["temp"] = v.dhtOk ? v.temp : NAN;
    doc["hum"] = v.dhtOk ? v.hum : NAN;
    doc["ph_ok"] = v.phOk; doc["tds_ok"] = v.tdsOk; doc["dht_ok"] = v.dhtOk;
    doc["r1"] = s.relay[0]; doc["r2"] = s.relay[1]; doc["r3"] = s.relay[2];
    doc["r4"] = s.relay[3]; doc["r5"] = s.relay[4]; doc["state"] = s.state;
  }
  bool telemetry(const hydro::Snapshot& s, const shared::NetworkStatus& n, uint64_t timestamp, char* out, size_t size) {
    reset(); common(s);
    doc["schema_version"] = 1; doc["boot_id"] = shared::bootId; doc["uptime_ms"] = s.monotonicMs;
    if (timestamp) doc["ts"] = timestamp;
    auto sanitizeVoltage = [](float v, float maxV) -> float {
      if (!std::isfinite(v)) return NAN;
      if (v < 0.0f && v >= -0.02f) return 0.0f;
      return (v >= 0.0f && v <= maxV) ? v : NAN;
    };
    doc["v_ph"] = sanitizeVoltage(s.sensors.vPh, 5.0f);
    doc["v_tds"] = sanitizeVoltage(s.sensors.vTds, 3.5f);
    doc["ph_stable"] = s.sensors.phStable; doc["tds_stable"] = s.sensors.tdsStable;
    doc["sp_ph"] = s.settings.spPh; doc["sp_tds"] = s.settings.spTds;
    doc["pump5"] = s.relay[4]; doc["mix_rem_s"] = s.mixRemaining; doc["test_rem_s"] = s.testRemaining;
    doc["last_dose_ms"] = s.lastDoseMs; doc["wifi"] = n.wifi; doc["ntp_synced"] = n.ntp;
    doc["cloud_ready"] = n.ready; doc["cal_hold"] = s.calibrationHold;
    doc["tds_range_ok"] = s.sensors.tdsOk && s.sensors.tds <= config::TDS_RATED_MAX_PPM;
    doc["cal_ph7_v"] = s.settings.ph7V; doc["cal_ph4_v"] = s.settings.ph4V; doc["cal_tds_k"] = s.settings.tdsK;
    doc["cal_ph_complete"] = s.settings.phPoints == 3;
    for (unsigned i = 0; i < 4; ++i) {
      char key[20];
      snprintf(key, sizeof(key), "pump_k_%u", i + 1); doc[key] = hydro::pumpFactor(s.settings.pumpMl10[i]);
      snprintf(key, sizeof(key), "pump_ml10_%u", i + 1); doc[key] = s.settings.pumpMl10[i];
    }
    doc["cmd_status"] = s.commandStatus; doc["last_cmd"] = s.lastCommand; doc["cmd_seq"] = s.commandSeq;
    doc["history_dropped"] = shared::droppedEvents() + n.dropped;
    return write(out, size);
  }
  bool history(const hydro::Event& e, uint64_t ts, const char* id, char* out, size_t size) {
    if (!ts) return false;
    reset(); common(e.snapshot);
    doc["ts"] = ts; doc["type"] = e.type; doc["message"] = e.message;
    doc["event_id"] = id; doc["sp_ph"] = e.snapshot.settings.spPh; doc["sp_tds"] = e.snapshot.settings.spTds;
    return write(out, size);
  }
};
