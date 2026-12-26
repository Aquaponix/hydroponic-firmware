#include "controller.h"
#include "tinyml_dosing.h"
#include <stdio.h>
#include <string.h>

namespace hydro {
void Controller::resetAdaptive() {
  tinyml::resetResidualGain(tinymlGain_[0]);
  tinyml::resetResidualGain(tinymlGain_[1]);
  tinyml::resetResidualGain(tinymlGain_[2]);
  clearPendingLearn();
}
void Controller::clearPendingLearn() {
  learnChannel_ = LearnChannel::None;
  learnBefore_ = 0;
  learnPredBase_ = 0;
}
void Controller::setPumpRequested(bool requested) {
  if (pumpRequested_ != requested) {
    pumpRequested_ = requested;
    pumpStateDirty_ = true;
  }
}
void Controller::startQuiet(uint64_t now) {
  quietActive_ = true;
  quietStarted_ = now;
  lastQuietSampleMs_ = 0;
  quietPhSum_ = quietVPhSum_ = quietTdsSum_ = quietVTdsSum_ = 0;
  quietPhN_ = quietTdsN_ = 0;
  data_.relay[4] = false;
  data_.quietSampling = true;
  filterReset_ = true; // Drop any R5-ON offset cached in EMA immediately.
}
void Controller::sampleQuiet(const Sensors& live, uint64_t now) {
  if (!quietActive_ || now < quietStarted_ || now - quietStarted_ < config::R5_QUIET_SETTLE_MS) return;
  if (live.sampledMs == 0 || live.sampledMs == lastQuietSampleMs_) return;
  lastQuietSampleMs_ = live.sampledMs;
  if (live.phOk && std::isfinite(live.ph) && std::isfinite(live.vPh)) {
    quietPhSum_ += live.ph;
    quietVPhSum_ += live.vPh;
    ++quietPhN_;
  }
  if (live.tdsOk && std::isfinite(live.tds) && std::isfinite(live.vTds)) {
    quietTdsSum_ += live.tds;
    quietVTdsSum_ += live.vTds;
    ++quietTdsN_;
  }
}
void Controller::finishQuiet(const Sensors& live, uint64_t now) {
  Sensors captured = live;
  captured.sampledMs = now;
  if (quietPhN_ > 0) {
    captured.ph = quietPhSum_ / static_cast<float>(quietPhN_);
    captured.vPh = quietVPhSum_ / static_cast<float>(quietPhN_);
    captured.phOk = true;
    captured.phRawOk = true;
    captured.phStable = true;
  }
  if (quietTdsN_ > 0) {
    captured.tds = quietTdsSum_ / static_cast<float>(quietTdsN_);
    captured.vTds = quietVTdsSum_ / static_cast<float>(quietTdsN_);
    captured.tdsOk = true;
    captured.tdsRawOk = true;
    captured.tdsStable = true;
  }
  cleanSensors_ = captured;
  haveClean_ = captured.phOk || captured.tdsOk;
  quietActive_ = false;
  data_.quietSampling = false;
  data_.relay[4] = pumpRequested_;
  nextQuietAt_ = now + config::R5_RUN_WINDOW_MS;
}
void Controller::cancelQuiet() {
  quietActive_ = false;
  data_.quietSampling = false;
  quietPhN_ = quietTdsN_ = 0;
}
static bool isNightHour(int8_t localHour) {
  if (localHour < 0 || localHour > 23) return false;
  return localHour < config::DFT_DAY_START_HOUR || localHour >= config::DFT_NIGHT_START_HOUR;
}

void Controller::clearDoseFault() {
  ineffectiveChannel_ = LearnChannel::None;
  ineffectiveStreak_ = 0;
  doseFaultLocked_ = false;
}

void Controller::enterDftRest(uint64_t now, int8_t localHour) {
  dftResting_ = true;
  data_.dftResting = true;
  cancelQuiet();
  stopDosing();
  const bool wasOn = data_.relay[4];
  data_.relay[4] = false;
  if (wasOn) filterReset_ = true;
  const bool knownHour = localHour >= 0 && localHour <= 23;
  const bool night = isNightHour(localHour);
  const uint32_t offMs = night ? config::DFT_NIGHT_OFF_MS : config::DFT_DAY_OFF_MS;
  dftPhaseEnd_ = now + offMs;
  char msg[MESSAGE_SIZE];
  snprintf(msg, sizeof(msg), "DFT istirahat: R5 OFF %lu menit (%s); sirkulasi lanjut otomatis",
           static_cast<unsigned long>(offMs / 60000UL),
           !knownHour ? "default" : (night ? "malam" : "siang"));
  event("dosing", msg, now);
}

void Controller::exitDftRest(const Sensors& live, uint64_t now) {
  if (!data_.relay[4] && (live.phOk || live.tdsOk)) {
    cleanSensors_ = live;
    haveClean_ = true;
  }
  dftResting_ = false;
  data_.dftResting = false;
  data_.relay[4] = true;
  dftPhaseEnd_ = now + config::DFT_ON_MS;
  nextQuietAt_ = now + config::R5_RUN_WINDOW_MS;
  havePh_ = haveTds_ = false;
  clearPendingLearn();
  if (state_ == State::SensorError) {
    event("dosing", "DFT sirkulasi: R5 ON 15 menit (sensor error; dosing ditahan)", now);
  } else if (doseFaultLocked_ || state_ == State::DoseLimit) {
    event("dosing", "DFT sirkulasi: R5 ON 15 menit (dosing tetap ditahan)", now);
  } else {
    transition(State::Warmup, now, config::MIX_MS);
    event("dosing", "DFT sirkulasi: R5 ON 15 menit; stabilisasi 60 detik", now);
  }
}

void Controller::cancelDftRest() {
  dftResting_ = false;
  data_.dftResting = false;
  dftPhaseEnd_ = 0;
}

void Controller::setDftCycleMode(bool enabled, uint64_t now) {
  if (dftCycleMode_ == enabled) return;
  dftCycleMode_ = enabled;
  if (!enabled) {
    if (dftResting_) {
      dftResting_ = false;
      data_.dftResting = false;
      if (pumpRequested_ && !data_.calibrationHold &&
          state_ != State::Test && state_ != State::Test10) {
        if (!data_.relay[4] && (data_.sensors.phOk || data_.sensors.tdsOk)) {
          cleanSensors_ = data_.sensors;
          haveClean_ = true;
        }
        data_.relay[4] = true;
        nextQuietAt_ = now + config::R5_RUN_WINDOW_MS;
        if (!doseFaultLocked_ && state_ != State::DoseLimit && state_ != State::SensorError) {
          transition(State::Warmup, now, config::MIX_MS);
        }
      }
    }
    dftPhaseEnd_ = 0;
  } else if (pumpRequested_ && !data_.calibrationHold) {
    dftResting_ = false;
    data_.dftResting = false;
    dftPhaseEnd_ = now + config::DFT_ON_MS;
  }
}

void Controller::setQuietMode(bool enabled, uint64_t now) {
  if (quietMode_ == enabled) return;
  quietMode_ = enabled;
  if (!enabled) {
    cancelQuiet();
    data_.latchedReading = false;
    if (state_ != State::Test && state_ != State::Test10) {
      data_.relay[4] = pumpRequested_ && !dftResting_;
    }
  } else {
    haveClean_ = false;
    if (pumpRequested_ && !dftResting_ && (state_ == State::Optimal || state_ == State::DoseLimit)) {
      nextQuietAt_ = now; // Capture clean reading immediately on next tick.
    }
  }
}
void Controller::begin(const Settings& s, uint64_t now, EventSink sink, void* context,
                       bool resumePump, bool quietMode, bool dftCycleMode) {
  data_ = Snapshot{};
  data_.settings = validSettings(s) ? s : Settings{};
  sink_ = sink; context_ = context;
  pumpRequested_ = false; pumpStateDirty_ = false; dirty_ = false;
  havePh_ = haveTds_ = false; health_ = 0xff;
  quietMode_ = quietMode;
  quietActive_ = false; haveClean_ = false; filterReset_ = false;
  cleanSensors_ = Sensors{};
  nextQuietAt_ = now + config::R5_RUN_WINDOW_MS;
  dftCycleMode_ = dftCycleMode;
  dftResting_ = false;
  dftPhaseEnd_ = 0;
  clearDoseFault();
  resetAdaptive();
  memset(budget_, 0, sizeof(budget_));
  budgetStart_ = now; bootUntil_ = now + config::WARMUP_MS;
  if (resumePump && data_.settings.phPoints != 1) {
    pumpRequested_ = true;
    data_.relay[4] = true;
    if (dftCycleMode_) dftPhaseEnd_ = now + config::DFT_ON_MS;
    snprintf(data_.commandStatus, sizeof(data_.commandStatus),
             "Auto-resume: R5 ON setelah reboot; stabilisasi 60 detik");
    transition(State::Warmup, now, config::MIX_MS);
  } else {
    transition(State::Warmup, now, config::WARMUP_MS);
  }
}
bool Controller::dosingOn() const {
  return data_.relay[0] || data_.relay[1] || data_.relay[2] || data_.relay[3];
}
bool Controller::busy() const {
  return dosingOn() || state_ == State::GapAB || state_ == State::Test || state_ == State::Test10;
}
void Controller::stopDosing() { for (unsigned i = 0; i < 4; ++i) data_.relay[i] = false; }
void Controller::transition(State s, uint64_t now, uint32_t duration) {
  state_ = s; deadline_ = now + duration;
  static const char* const names[] = {"WARMUP","OPTIMAL","DOSE pH+","DOSE pH-","DOSE A","GAP A-B",
    "DOSE B","MIX AB","MIX pH","TEST","TEST10","SNS ERR","PAUSED R5","CAL HOLD","TDS LIMIT","DOSE LIMIT"};
  if (s == State::Test || s == State::Test10)
    snprintf(data_.state, sizeof(data_.state), "%s R%u", names[static_cast<unsigned>(s)], testRelay_);
  else snprintf(data_.state, sizeof(data_.state), "%s", names[static_cast<unsigned>(s)]);
}
Snapshot Controller::snapshot(uint64_t now) const {
  Snapshot s = data_;
  s.monotonicMs = now;
  const uint32_t rem = deadline_ > now ? static_cast<uint32_t>((deadline_ - now + 999) / 1000) : 0;
  s.mixRemaining = state_ == State::MixAB || state_ == State::MixPh ? rem : 0;
  s.testRemaining = state_ == State::Test || state_ == State::Test10 ? rem : 0;
  s.dftResting = dftResting_;
  s.dftRemaining = (dftCycleMode_ && pumpRequested_ && dftPhaseEnd_ > now)
      ? static_cast<uint32_t>((dftPhaseEnd_ - now + 999) / 1000)
      : 0;
  return s;
}
void Controller::event(const char* type, const char* message, uint64_t now) {
  if (!sink_) return;
  Event e;
  e.snapshot = snapshot(now);
  snprintf(e.type, sizeof(e.type), "%s", type);
  snprintf(e.message, sizeof(e.message), "%s", message);
  sink_(e, context_);
}
void Controller::feedback(const Command& c, const char* message) {
  ++data_.commandSeq;
  snprintf(data_.lastCommand, sizeof(data_.lastCommand), "%s", c.raw);
  snprintf(data_.commandStatus, sizeof(data_.commandStatus), "%s", message);
}
bool Controller::reserve(unsigned relay, uint32_t duration) {
  if (relay >= 4 || budget_[relay] + duration > config::MAX_PUMP_HOURLY_MS) return false;
  budget_[relay] += duration;
  return true;
}
void Controller::tick(const Sensors& input, uint64_t now, int8_t localHour) {
  // 1. Validate live sensor freshness first.
  Sensors live = input;
  const bool liveFresh = now >= live.sampledMs && now - live.sampledMs <= config::SENSOR_STALE_MS;
  live.phOk = live.phOk && liveFresh;
  live.tdsOk = live.tdsOk && liveFresh;
  live.dhtOk = live.dhtOk && now >= live.dhtMs && now - live.dhtMs <= config::DHT_STALE_MS;

  // 2. Determine whether ADS1115 hardware itself is alive (even if R5 offsets pH voltage in 1-PSU mode).
  const bool adcAlive = liveFresh && (live.phRawOk || live.tdsRawOk);

  // 2b. Adaptive DFT circulation cycle (15m ON / 15m OFF day, 15m ON / 45m OFF night; never interrupts dosing/mixing).
  const bool dftEligible = dftCycleMode_ && pumpRequested_ && !data_.calibrationHold &&
      state_ != State::Test && state_ != State::Test10 && now >= bootUntil_;
  const bool inDftRestable = (state_ == State::Optimal || state_ == State::DoseLimit ||
                              state_ == State::TdsLimit || state_ == State::SensorError);
  if (dftEligible) {
    if (dftResting_) {
      if (now >= dftPhaseEnd_) {
        exitDftRest(live, now);
      }
    } else {
      if (dftPhaseEnd_ == 0) dftPhaseEnd_ = now + config::DFT_ON_MS;
      if (!quietActive_ && inDftRestable && now >= dftPhaseEnd_) {
        enterDftRest(now, localHour);
      }
    }
  } else if (dftResting_) {
    cancelDftRest();
  }

  // 3. Manage Quiet-Window Sampling when quietMode_ is active and R5 is logically ON (and not in DFT rest).
  const bool inMixOrWarmup = (state_ == State::Warmup || state_ == State::MixAB || state_ == State::MixPh);
  const bool inSteady = (state_ == State::Optimal || state_ == State::DoseLimit ||
                         state_ == State::TdsLimit || state_ == State::SensorError);
  bool quietJustCompleted = false;

  if (quietMode_ && pumpRequested_ && !dftResting_ && !data_.calibrationHold &&
      state_ != State::Test && state_ != State::Test10 && now >= bootUntil_) {
    if (!adcAlive) {
      // Never mask a real ADS1115 hardware disconnect/fault with a latched reading!
      haveClean_ = false;
    }
    if (inMixOrWarmup && !quietActive_ && deadline_ > now && (deadline_ - now) <= config::R5_QUIET_MS) {
      startQuiet(now);
    } else if (inSteady && !quietActive_ && now >= nextQuietAt_) {
      startQuiet(now);
      deadline_ = now + config::R5_QUIET_MS;
    }
    if (quietActive_) {
      sampleQuiet(live, now);
      if (now >= deadline_) {
        finishQuiet(live, now);
        quietJustCompleted = true;
      }
    }
  } else if (quietActive_) {
    cancelQuiet();
  }

  // 4. Select active sensor view for telemetry, LCD, and control decisions:
  //    - While R5 is ON in quietMode_ (or settling in first 14s of quiet window), show clean latched reading.
  //    - When R5 is OFF (PAUSED R5 / CAL HOLD / TEST / DFT REST) or after quiet settle, show 100% live reading.
  const bool settling = quietActive_ && (now < quietStarted_ || now - quietStarted_ < config::R5_QUIET_SETTLE_MS);
  const bool useLatched = quietMode_ && pumpRequested_ && !dftResting_ && !data_.calibrationHold &&
      state_ != State::Test && state_ != State::Test10 &&
      haveClean_ && adcAlive && (data_.relay[4] || settling);

  if (useLatched) {
    data_.sensors = cleanSensors_;
    data_.sensors.sampledMs = now;
    // Gunakan pembacaan DHT22 live bila valid; jika motor R5 menyebabkan EMI sesaat di 1-PSU,
    // pertahankan bacaan DHT22 bersih terakhir dari jendela R5 OFF hingga jendela tenang berikutnya.
    const bool cleanDhtFresh = cleanSensors_.dhtOk && now >= cleanSensors_.dhtMs &&
        (now - cleanSensors_.dhtMs) <= (config::R5_RUN_WINDOW_MS + config::R5_QUIET_MS + config::DHT_STALE_MS);
    if (live.dhtOk) {
      data_.sensors.dhtOk = true;
      data_.sensors.temp = live.temp;
      data_.sensors.hum = live.hum;
      data_.sensors.dhtMs = live.dhtMs;
      cleanSensors_.dhtOk = true;
      cleanSensors_.temp = live.temp;
      cleanSensors_.hum = live.hum;
      cleanSensors_.dhtMs = live.dhtMs;
    } else if (!cleanDhtFresh) {
      data_.sensors.dhtOk = false;
      data_.sensors.temp = NAN;
      data_.sensors.hum = NAN;
    }
    data_.latchedReading = true;
  } else {
    data_.sensors = live;
    data_.latchedReading = false;
    // When R5 is physically OFF (not testing) and live is valid, keep cleanSensors_ warm for immediate latch on SETPOMPA:1.
    if (!data_.relay[4] && !quietActive_ && state_ != State::Test && state_ != State::Test10 &&
        (live.phOk || live.tdsOk)) {
      cleanSensors_ = live;
      haveClean_ = true;
    }
  }

  auto& s = data_.sensors;
  const uint8_t health = (s.phOk ? 1 : 0) | (s.tdsOk ? 2 : 0) | (s.dhtOk ? 4 : 0);
  const bool healthChanged = health_ != health;
  health_ = health;

  if (now - budgetStart_ >= 3600000ULL) {
    memset(budget_, 0, sizeof(budget_)); budgetStart_ = now;
    if (state_ == State::DoseLimit && !doseFaultLocked_) {
      if (dftResting_) transition(State::Optimal, now, 1000);
      else transition(State::Warmup, now, config::MIX_MS);
    }
  }

  // 5. State machine (priority: Manual Test > CalHold > Paused > BootWarmup > Quiet > DftRest > SensorError > Control).
  if (state_ == State::Test || state_ == State::Test10) {
    if (now >= deadline_) {
      stopDosing(); data_.relay[4] = pumpRequested_;
      if (pumpRequested_ && dftCycleMode_) dftPhaseEnd_ = now + config::DFT_ON_MS;
      transition(data_.calibrationHold ? State::CalHold : State::Warmup, now, config::MIX_MS);
      event("test", "Uji manual selesai; seluruh pompa dosing OFF", now);
    }
  } else if (data_.calibrationHold) {
    stopDosing(); cancelQuiet(); cancelDftRest(); clearPendingLearn(); transition(State::CalHold, now);
  } else if (!pumpRequested_ && now >= bootUntil_) {
    stopDosing(); cancelQuiet(); cancelDftRest(); clearPendingLearn(); transition(State::Paused, now);
  } else if (now < bootUntil_) {
    stopDosing();
  } else if (quietActive_) {
    // Wait uninterrupted until quiet sampling window finishes.
    stopDosing();
  } else if (dftResting_) {
    // DFT rest phase: keep R5 & dosing OFF, still monitor water sensor health live.
    stopDosing();
    data_.relay[4] = false;
    if (!s.phOk || !s.tdsOk) {
      if (state_ != State::SensorError) transition(State::SensorError, now);
      havePh_ = haveTds_ = false;
    } else if (state_ == State::SensorError) {
      transition(doseFaultLocked_ ? State::DoseLimit : State::Optimal, now, 1000);
    }
  } else if (!s.phOk || !s.tdsOk) {
    // DHT22 measures air only; only water sensors (pH & TDS) block automatic dosing.
    const bool interrupted = busy();
    const bool wasErr = state_ == State::SensorError;
    stopDosing(); cancelQuiet(); clearPendingLearn(); transition(State::SensorError, now);
    if (!wasErr && quietMode_) nextQuietAt_ = now + config::MIX_MS;
    if (interrupted) event("dosing", "Dosing dibatalkan: sensor pH/TDS tidak valid/stale", now);
    havePh_ = haveTds_ = false;
  } else if (state_ == State::SensorError || state_ == State::Paused || state_ == State::CalHold) {
    clearPendingLearn();
    transition(State::Warmup, now, config::MIX_MS);
  } else if (now >= deadline_ || quietJustCompleted) {
    // In quietMode_, only make dosing decisions right after a clean quiet window (not on stale latched ticks).
    const bool allowDecision = !quietMode_ || quietJustCompleted ||
        (state_ != State::Optimal && state_ != State::DoseLimit && state_ != State::TdsLimit);
    if (allowDecision) {
      switch (state_) {
        case State::PhUp: case State::PhDown:
          stopDosing(); transition(State::MixPh, now, config::MIX_MS);
          event("dosing", "Dosing pH selesai; mixing 60 detik", now); break;
        case State::DoseA:
          stopDosing(); transition(State::GapAB, now, config::AB_GAP_MS);
          event("dosing", "Nutrisi A selesai; jeda A-B", now); break;
        case State::GapAB:
          data_.relay[3] = true; data_.lastDoseMs = durationB_;
          transition(State::DoseB, now, durationB_);
          event("dosing", "Mulai nutrisi B", now); break;
        case State::DoseB:
          stopDosing(); transition(State::MixAB, now, config::MIX_MS);
          event("dosing", "Dosing AB selesai; mixing 60 detik", now); break;
        default: {
          // Update online 1D RLS & evaluate anti-runaway progress after an uninterrupted 60-second mixing cycle.
          bool runawayTripped = false;
          LearnChannel trippedChannel = LearnChannel::None;
          if ((state_ == State::MixAB && learnChannel_ == LearnChannel::Tds) ||
              (state_ == State::MixPh &&
               (learnChannel_ == LearnChannel::PhUp || learnChannel_ == LearnChannel::PhDown))) {
            const bool isTds = learnChannel_ == LearnChannel::Tds;
            const float progress = isTds
                ? (s.tds - learnBefore_)
                : (learnChannel_ == LearnChannel::PhUp ? (s.ph - learnBefore_) : (learnBefore_ - s.ph));
            const float minProgress = isTds ? config::TDS_MIN_DOSE_PROGRESS : config::PH_MIN_DOSE_PROGRESS;
            const bool reachedTarget = isTds
                ? (data_.settings.spTds - s.tds <= config::TDS_DEADBAND)
                : (fabsf(data_.settings.spPh - s.ph) <= config::PH_DEADBAND);

            const unsigned adaptIdx = isTds ? 2u : (learnChannel_ == LearnChannel::PhUp ? 0u : 1u);
            tinyml::updateResidualGain(!isTds, tinymlGain_[adaptIdx], learnPredBase_, progress);

            if (reachedTarget || progress >= minProgress) {
              ineffectiveStreak_ = 0;
              ineffectiveChannel_ = LearnChannel::None;
            } else {
              if (ineffectiveChannel_ != learnChannel_) {
                ineffectiveChannel_ = learnChannel_;
                ineffectiveStreak_ = 1;
              } else if (ineffectiveStreak_ < 255) {
                ++ineffectiveStreak_;
              }
              if (ineffectiveStreak_ >= config::MAX_INEFFECTIVE_DOSES) {
                doseFaultLocked_ = true;
                runawayTripped = true;
                trippedChannel = learnChannel_;
              }
            }
          }
          clearPendingLearn();

          if (runawayTripped || doseFaultLocked_) {
            stopDosing();
            const bool wasLimited = state_ == State::DoseLimit;
            transition(State::DoseLimit, now, 5000);
            if (runawayTripped || !wasLimited) {
              const char* reason = "Proteksi: 3x dosing tidak berefek; cek botol, pompa, atau sensor";
              if (trippedChannel == LearnChannel::PhDown) {
                reason = "Proteksi: 3x pH Down tidak menurunkan pH; cek botol, probe pH, atau interferensi TDS";
              } else if (trippedChannel == LearnChannel::PhUp) {
                reason = "Proteksi: 3x pH Up tidak menaikkan pH; cek botol, probe pH, atau interferensi TDS";
              } else if (trippedChannel == LearnChannel::Tds) {
                reason = "Proteksi: 3x Nutrisi AB tidak menaikkan TDS; cek botol, selang, atau pompa A/B";
              }
              event("error", reason, now);
            }
            break;
          }

          const float eTds = data_.settings.spTds - s.tds;
          const float ePh = data_.settings.spPh - s.ph, absPh = fabsf(ePh);
          const float dTds = haveTds_ ? eTds - previousTds_ : 0;
          const float dPh = havePh_ ? absPh - previousPh_ : 0;
          previousTds_ = eTds; previousPh_ = absPh; haveTds_ = havePh_ = true;
          stopDosing();
          bool doseLimited = false;
          bool started = false;
          const bool tdsOverLimit = s.tds > config::TDS_MAX_AUTO_DOSE_PPM ||
                                    data_.settings.spTds > config::TDS_MAX_AUTO_DOSE_PPM;
          const bool phExtreme = absPh > config::PH_EXTREME_ERR;

          auto tryDosePh = [&]() -> bool {
            if (absPh <= config::PH_DEADBAND) return false;
            const unsigned r = ePh > 0 ? 0 : 1;
            const bool isUp = r == 0;
            const float kR = pumpFactor(data_.settings.pumpMl10[r]);
            const tinyml::DosePlan plan = tinyml::mpcDoseDuration(
                true, absPh, dPh, s.ph, s.tds, isUp, kR, tinymlGain_[r]);
            const uint32_t ms = plan.durationMs;
            if (ms == 0) return false;
            if (!reserve(r, ms)) {
              doseLimited = true;
              return false;
            }
            learnChannel_ = isUp ? LearnChannel::PhUp : LearnChannel::PhDown;
            learnBefore_ = s.ph;
            learnPredBase_ = plan.predictedBaseDelta;
            data_.relay[r] = true; data_.lastDoseMs = ms;
            transition(isUp ? State::PhUp : State::PhDown, now, ms);
            event("dosing", isUp ? "Mulai pH Up" : "Mulai pH Down", now);
            return true;
          };

          // Darurat pH ekstrem (|error| > 1.5 pH): tarik pH mendekati aman dulu agar nutrisi AB tidak mengendap.
          if (phExtreme) {
            started = tryDosePh();
          }

          // Prioritas #1: Nutrisi A+B (TDS) didahulukan karena AB Mix ikut menurunkan pH air tandon.
          // Hanya Nutrisi A/B yang ditahan bila TDS melampaui TDS_MAX_AUTO_DOSE_PPM; pH tetap boleh koreksi.
          if (!started && !tdsOverLimit && eTds > config::TDS_DEADBAND) {
            const float kA = pumpFactor(data_.settings.pumpMl10[2]);
            const float kB = pumpFactor(data_.settings.pumpMl10[3]);
            const tinyml::DosePlan planA = tinyml::mpcDoseDuration(
                false, eTds, dTds, s.ph, s.tds, false, kA, tinymlGain_[2]);
            const tinyml::DosePlan planB = tinyml::mpcDoseDuration(
                false, eTds, dTds, s.ph, s.tds, false, kB, tinymlGain_[2]);
            const uint32_t a = planA.durationMs;
            durationB_ = planB.durationMs;
            if (budget_[2] + a > config::MAX_PUMP_HOURLY_MS || budget_[3] + durationB_ > config::MAX_PUMP_HOURLY_MS) {
              doseLimited = true;
            } else if (a > 0 && durationB_ > 0) {
              reserve(2, a); reserve(3, durationB_);
              learnChannel_ = LearnChannel::Tds;
              learnBefore_ = s.tds;
              learnPredBase_ = 0.5f * (planA.predictedBaseDelta + planB.predictedBaseDelta);
              data_.relay[2] = true; data_.lastDoseMs = a;
              transition(State::DoseA, now, a); event("dosing", "Mulai nutrisi A", now);
              started = true;
            }
          }
          // Prioritas #2: Finishing pH (pH Up / pH Down) setelah TDS masuk target atau jika AB ditahan.
          if (!started) {
            started = tryDosePh();
          }
          if (!started) {
            if (tdsOverLimit) {
              const bool wasTdsLimit = state_ == State::TdsLimit;
              transition(State::TdsLimit, now, 5000);
              if (!wasTdsLimit) {
                event("error", "Dosing AB ditahan: TDS melampaui batas aman 2500 ppm; kontrol pH tetap aktif", now);
              }
            } else if (doseLimited) {
              const bool wasLimited = state_ == State::DoseLimit;
              transition(State::DoseLimit, now, 5000);
              if (!wasLimited) event("error", "Batas kumulatif dosing per jam tercapai", now);
            } else {
              ineffectiveStreak_ = 0;
              ineffectiveChannel_ = LearnChannel::None;
              transition(State::Optimal, now, 1000);
            }
          }
          break;
        }
      }
    } else {
      // Keep deadline ticking cleanly while waiting for next quiet sampling window.
      deadline_ = now + 1000;
    }
  }

  if (healthChanged) {
    char message[100];
    snprintf(message, sizeof(message), "Sensor pH:%s TDS:%s DHT:%s",
             s.phOk ? "OK" : "ERR", s.tdsOk ? "OK" : "ERR", s.dhtOk ? "OK" : "ERR");
    event("error", message, now);
  }
}
void Controller::command(const Command& c, uint64_t now) {
  if (c.kind == CommandKind::Invalid) { feedback(c, "Ditolak: format/nilai perintah tidak valid"); return; }
  if (c.kind == CommandKind::Discarded) { feedback(c, "Dibatalkan: command tersisa saat boot/reconnect; kirim ulang setelah cloud_ready"); return; }
  if (c.kind == CommandKind::Pump && c.value == 0) {
    const bool interrupted = busy();
    const bool wasOn = data_.relay[4];
    stopDosing(); cancelQuiet(); cancelDftRest(); clearPendingLearn(); clearDoseFault();
    data_.relay[4] = false; setPumpRequested(false);
    if (wasOn) filterReset_ = true;
    transition(data_.calibrationHold ? State::CalHold : State::Paused, now);
    feedback(c, "Berhasil: R5 OFF permanen; siklus DFT dan dosing otomatis dihentikan");
    event("dosing", interrupted ? "R5 OFF; uji/dosing dibatalkan" : "Sirkulasi R5 OFF", now);
    return;
  }
  const bool calibration = c.kind == CommandKind::CalPh7 || c.kind == CommandKind::CalPh4 ||
      c.kind == CommandKind::CalTds || c.kind == CommandKind::CalPump;
  if (busy() && !calibration) { feedback(c, "Ditolak: tunggu uji/dosing selesai; SETPOMPA:0 untuk berhenti"); return; }
  if (calibration) {
    const bool wasOn = data_.relay[4];
    stopDosing(); cancelQuiet(); cancelDftRest(); clearDoseFault(); resetAdaptive();
    setPumpRequested(false); data_.relay[4] = false;
    if (wasOn) filterReset_ = true;
    data_.calibrationHold = true; havePh_ = haveTds_ = false; haveClean_ = false;
    transition(State::CalHold, now);
    event("dosing", "Perawatan: R5 dan dosing OFF", now);
  }
  char message[MESSAGE_SIZE] = {};
  const Sensors& s = data_.sensors;
  const bool fresh = now >= s.sampledMs && now - s.sampledMs <= 2000;
  switch (c.kind) {
    case CommandKind::Pump:
      if (data_.settings.phPoints == 1) {
        feedback(c, "Ditolak: kalibrasi pH belum lengkap; simpan CALPH4 dahulu"); return;
      }
      // Snapshot clean R5-OFF reading before energizing R5 so LCD/app stay glitch-free in 1-PSU mode.
      if (!data_.relay[4] && (s.phOk || s.tdsOk)) {
        cleanSensors_ = s;
        haveClean_ = true;
      }
      data_.calibrationHold = false; setPumpRequested(true); data_.relay[4] = true;
      cancelQuiet();
      dftResting_ = false; data_.dftResting = false;
      dftPhaseEnd_ = dftCycleMode_ ? (now + config::DFT_ON_MS) : 0;
      havePh_ = haveTds_ = false; clearPendingLearn(); clearDoseFault();
      nextQuietAt_ = now + config::R5_RUN_WINDOW_MS;
      transition(State::Warmup, now, config::MIX_MS);
      feedback(c, dftCycleMode_
                  ? "Berhasil: R5 ON (DFT 15 mnt ON / 15-45 mnt OFF); stabilisasi 60 detik"
                  : "Berhasil: R5 ON; tunggu 60 detik dan sensor valid sebelum dosing");
      event("dosing", "Sirkulasi R5 ON; stabilisasi 60 detik", now); return;
    case CommandKind::SetPh: data_.settings.spPh = c.value; break;
    case CommandKind::SetTds: data_.settings.spTds = c.value; break;
    case CommandKind::Test: case CommandKind::Test10:
      stopDosing(); cancelQuiet(); cancelDftRest(); clearPendingLearn(); testRelay_ = c.relay;
      if (c.relay <= 4) data_.calibrationHold = true;
      data_.relay[c.relay - 1] = true;
      transition(c.kind == CommandKind::Test10 ? State::Test10 : State::Test, now,
                 c.kind == CommandKind::Test10 ? 10000 : 2000);
      snprintf(message, sizeof(message), "Berhasil: uji R%u %u detik dimulai",
               c.relay, c.kind == CommandKind::Test10 ? 10 : 2);
      feedback(c, message); event("test", message, now); return;
    case CommandKind::CalPh7: case CommandKind::CalPh4: {
      if (!fresh || !s.phRawOk || !s.phStable) {
        feedback(c, "Gagal: tunggu tegangan pH valid dan stabil 5 sampel; dosing tetap ditahan"); return;
      }
      Settings candidate = data_.settings;
      if (c.kind == CommandKind::CalPh7) { candidate.ph7V = s.vPh; candidate.phPoints = 1; }
      else {
        if (!(candidate.phPoints & 1)) { feedback(c, "Gagal: simpan CALPH7 sebelum CALPH4"); return; }
        candidate.ph4V = s.vPh; candidate.phPoints = 3;
      }
      if (!validSettings(candidate)) { feedback(c, "Gagal: titik pH4 harus lebih tinggi dari pH7 minimal 0.08 V"); return; }
      data_.settings = candidate;
      if (c.kind == CommandKind::CalPh7) {
        snprintf(message, sizeof(message), "Berhasil: CALPH7 = %.3f V; lanjut celup buffer pH 4 lalu CALPH4", s.vPh);
      } else {
        snprintf(message, sizeof(message), "Berhasil: CALPH4 = %.3f V; kembalikan probe lalu SETPOMPA:1", s.vPh);
      }
      break;
    }
    case CommandKind::CalTds: {
      if (!fresh || !s.tdsRawOk || !s.tdsStable || !std::isfinite(s.tdsBase) || s.tdsBase < 20) {
        feedback(c, "Gagal: tunggu tegangan TDS valid dan stabil 5 sampel"); return;
      }
      const float k = c.value / s.tdsBase;
      if (k < .2f || k > 5.f) { feedback(c, "Gagal: faktor TDS harus 0.2 sampai 5.0"); return; }
      data_.settings.tdsK = k;
      data_.settings.tdsCalibrated = 1;
      snprintf(message, sizeof(message), "Berhasil: TDS K=%.3f; kembalikan probe lalu SETPOMPA:1", k); break;
    }
    case CommandKind::CalPump: {
      const float ml = clamp(c.value, 1, 150);
      data_.settings.pumpMl10[c.relay - 1] = ml;
      snprintf(message, sizeof(message), "Berhasil: R%u %.2f mL/10 dtk, K=%.3f%s; dosing ditahan",
               c.relay, ml, pumpFactor(ml),
               ml != c.value || 20.f / ml < .25f || 20.f / ml > 4 ? " (dibatasi)" : ""); break;
    }
    default: return;
  }
  dirty_ = true; havePh_ = haveTds_ = false;
  if (!calibration) {
    clearDoseFault();
    if (pumpRequested_ && dftResting_) {
      if (!data_.relay[4] && (s.phOk || s.tdsOk)) {
        cleanSensors_ = s;
        haveClean_ = true;
      }
      dftResting_ = false;
      data_.dftResting = false;
      data_.relay[4] = true;
      dftPhaseEnd_ = now + config::DFT_ON_MS;
      nextQuietAt_ = now + config::R5_RUN_WINDOW_MS;
      transition(State::Warmup, now, config::MIX_MS);
    } else {
      if (deadline_ < now + config::MIX_MS) deadline_ = now + config::MIX_MS;
      if (state_ == State::Optimal || state_ == State::TdsLimit || state_ == State::DoseLimit) {
        transition(State::Warmup, now, config::MIX_MS);
      }
    }
    snprintf(message, sizeof(message), "Berhasil: target pH %.2f, TDS %.0f ppm%s",
             data_.settings.spPh, data_.settings.spTds,
             data_.settings.spTds > config::TDS_RATED_MAX_PPM ? "; catatan: di atas 1000 ppm akurasi SEN0244 berkurang" : "");
  }
  feedback(c, message);
  pendingCalibration_ = calibration;
}
void Controller::confirmSaved(uint64_t now) {
  event(pendingCalibration_ ? "calibration" : "dosing", data_.commandStatus, now);
}
void Controller::persistenceFailed(uint64_t now) {
  stopDosing(); cancelQuiet(); cancelDftRest(); clearPendingLearn(); clearDoseFault();
  setPumpRequested(false); data_.relay[4] = false; data_.calibrationHold = true;
  transition(State::CalHold, now);
  snprintf(data_.commandStatus, sizeof(data_.commandStatus),
           "Gagal menyimpan NVS; perubahan hanya di RAM; dosing ditahan");
  event("error", data_.commandStatus, now);
}
void Controller::abortForOta(uint64_t now) {
  stopDosing();
  cancelQuiet();
  clearPendingLearn();
  havePh_ = haveTds_ = false;
  filterReset_ = true;
  dftResting_ = false;
  data_.dftResting = false;
  if (data_.calibrationHold) {
    dftPhaseEnd_ = 0;
    data_.relay[4] = false;
    transition(State::CalHold, now);
  } else if (!pumpRequested_) {
    dftPhaseEnd_ = 0;
    data_.relay[4] = false;
    transition(State::Paused, now);
  } else {
    data_.relay[4] = true;
    dftPhaseEnd_ = dftCycleMode_ ? (now + config::DFT_ON_MS) : 0;
    nextQuietAt_ = now + config::R5_RUN_WINDOW_MS;
    if (doseFaultLocked_ || state_ == State::DoseLimit) {
      transition(State::DoseLimit, now, 5000);
    } else {
      transition(State::Warmup, now, config::MIX_MS);
    }
  }
}
}
