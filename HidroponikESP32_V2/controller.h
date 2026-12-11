#pragma once
#include "fuzzy.h"
#include "model.h"

namespace hydro {
class Controller {
 public:
  void begin(const Settings& settings, uint64_t now, EventSink sink = nullptr, void* context = nullptr,
             bool resumePump = false, bool quietMode = config::QUIET_SAMPLE_R5);
  void tick(const Sensors& sensors, uint64_t now);
  void command(const Command& command, uint64_t now);
  void setQuietMode(bool enabled, uint64_t now);
  bool quietMode() const { return quietMode_; }
  void persistenceFailed(uint64_t now);
  void confirmSaved(uint64_t now);
  Snapshot snapshot(uint64_t now) const;
  const Settings& settings() const { return data_.settings; }
  bool takeDirty() { const bool d = dirty_; dirty_ = false; return d; }
  bool takePumpStateDirty(bool& r5Requested) {
    if (!pumpStateDirty_) return false;
    pumpStateDirty_ = false;
    r5Requested = pumpRequested_;
    return true;
  }
  bool takeFilterReset() { const bool r = filterReset_; filterReset_ = false; return r; }
  bool dosingOn() const;
  const AdaptiveGain& adaptivePhUp() const { return adaptive_[0]; }
  const AdaptiveGain& adaptivePhDown() const { return adaptive_[1]; }
  const AdaptiveGain& adaptiveTds() const { return adaptive_[2]; }

 private:
  enum class LearnChannel : uint8_t { None, PhUp, PhDown, Tds };
  Snapshot data_;
  State state_ = State::Warmup;
  uint64_t deadline_ = 0, bootUntil_ = 0, budgetStart_ = 0;
  uint32_t budget_[4] = {}, durationB_ = 0;
  float previousPh_ = 0, previousTds_ = 0;
  AdaptiveGain adaptive_[3] = {};
  LearnChannel learnChannel_ = LearnChannel::None;
  float learnBefore_ = 0, learnRefSec_ = 0;
  bool havePh_ = false, haveTds_ = false, pumpRequested_ = false, dirty_ = false;
  bool pendingCalibration_ = false, pumpStateDirty_ = false;

  // Quiet-window sampling state (1-PSU pump interference protection).
  bool quietMode_ = config::QUIET_SAMPLE_R5;
  bool quietActive_ = false;
  bool haveClean_ = false;
  bool filterReset_ = false;
  uint64_t quietStarted_ = 0, nextQuietAt_ = 0, lastQuietSampleMs_ = 0;
  Sensors cleanSensors_;
  float quietPhSum_ = 0, quietVPhSum_ = 0, quietTdsSum_ = 0, quietVTdsSum_ = 0;
  uint16_t quietPhN_ = 0, quietTdsN_ = 0;

  uint8_t testRelay_ = 0, health_ = 0xff;
  EventSink sink_ = nullptr;
  void* context_ = nullptr;

  void setPumpRequested(bool requested);
  void startQuiet(uint64_t now);
  void sampleQuiet(const Sensors& live, uint64_t now);
  void finishQuiet(const Sensors& live, uint64_t now);
  void cancelQuiet();
  void resetAdaptive();
  void clearPendingLearn();
  void stopDosing();
  void transition(State state, uint64_t now, uint32_t duration = 0);
  void event(const char* type, const char* message, uint64_t now);
  void feedback(const Command& cmd, const char* message);
  bool reserve(unsigned relay, uint32_t duration);
  bool busy() const;
};
}
