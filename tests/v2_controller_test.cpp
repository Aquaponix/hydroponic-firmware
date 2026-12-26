#include "controller.h"
#include "model.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

using namespace hydro;

static Sensors makeSensors(uint64_t now, float ph, float tds, bool dhtOk = false) {
  Sensors s;
  s.ph = ph; s.tds = tds; s.temp = dhtOk ? 26.0f : NAN; s.hum = dhtOk ? 65.0f : NAN;
  s.vPh = 3.05f; s.vTds = 1.10f; s.tdsBase = tds;
  s.phOk = s.tdsOk = s.phRawOk = s.tdsRawOk = s.phStable = s.tdsStable = true;
  s.dhtOk = dhtOk;
  s.sampledMs = s.dhtMs = now;
  return s;
}

int main() {
  // 1. Test 1-PSU Quiet-Window Sampling protects against false pH-Up dosing when R5 corrupts live pH to 2.92.
  Settings st;
  st.phPoints = 3; st.tdsCalibrated = 1;
  st.ph7V = 3.057f; st.ph4V = 3.538f; st.tdsK = 1.545f;
  st.spPh = 6.0f; st.spTds = 900.0f;

  Controller c;
  c.begin(st, 0, nullptr, nullptr, false, true);
  c.tick(makeSensors(16000, 6.23f, 900.0f), 16000);
  assert(!strcmp(c.snapshot(16000).state, "PAUSED R5"));

  Command cmd;
  assert(parseCommand("SETPOMPA:1", cmd));
  c.command(cmd, 20000);
  assert(c.snapshot(20000).relay[4]);

  // Simulate 1-PSU motor interference while R5 is ON: raw live pH drops to 2.92!
  for (uint64_t t = 21000; t < 60000; t += 1000) {
    c.tick(makeSensors(t, 2.92f, 900.0f), t);
    auto snap = c.snapshot(t);
    assert(snap.relay[4]);
    assert(!snap.relay[0]); // MUST NOT dose pH Up!
    assert(snap.latchedReading);
    assert(fabsf(snap.sensors.ph - 6.23f) < 0.05f); // Clean latched pH preserved!
  }

  // Last 20s of 60s warmup (t = 60s..80s): R5 automatically turns OFF for quiet measurement.
  c.tick(makeSensors(60000, 2.92f, 900.0f), 60000);
  assert(c.takeFilterReset());
  assert(!c.snapshot(60000).relay[4]);
  assert(c.snapshot(60000).quietSampling);

  // During settling (60s..73s), latched reading stays clean; during capture (74s..80s), clean 6.22 is sampled.
  for (uint64_t t = 61000; t < 74000; t += 1000) {
    c.tick(makeSensors(t, 4.50f, 900.0f), t);
    assert(!c.snapshot(t).relay[4]);
  }
  for (uint64_t t = 74000; t <= 80000; t += 1000) {
    c.tick(makeSensors(t, 6.12f, 900.0f), t);
  }
  auto afterWarmup = c.snapshot(80000);
  assert(!strcmp(afterWarmup.state, "OPTIMAL"));
  assert(afterWarmup.relay[4]);  // R5 back ON!
  assert(!afterWarmup.relay[0]); // NO false pH Up dosing!
  assert(fabsf(afterWarmup.sensors.ph - 6.12f) < 0.05f);

  // 2. Test CALPH7 gives explicit instruction to proceed to CALPH4.
  assert(parseCommand("CALPH7", cmd));
  c.command(cmd, 81000);
  assert(strstr(c.snapshot(81000).commandStatus, "CALPH4") != nullptr);

  // 3. Test CALTDS:1382 accepted in V2.
  assert(parseCommand("CALTDS:1382", cmd));
  assert(cmd.kind == CommandKind::CalTds && fabsf(cmd.value - 1382.0f) < 0.01f);

  // 4. Test DHT22 uses DHT_STALE_MS (20 s) so brief EMI glitches do not immediately hide temperature.
  Sensors sDht = makeSensors(82000, 6.10f, 900.0f, true);
  sDht.dhtMs = 82000;
  c.tick(sDht, 82000);
  assert(c.snapshot(82000).sensors.dhtOk);
  // 12 seconds later (water fresh, DHT still holding last reading): DHT must remain valid (< 20 s).
  Sensors sDhtHold = makeSensors(94000, 6.10f, 900.0f, true);
  sDhtHold.dhtMs = 82000;
  c.tick(sDhtHold, 94000);
  assert(c.snapshot(94000).sensors.dhtOk);
  // 21 seconds later (> DHT_STALE_MS): DHT must transition to invalid.
  Sensors sDhtStale = makeSensors(103000, 6.10f, 900.0f, true);
  sDhtStale.dhtMs = 82000;
  c.tick(sDhtStale, 103000);
  assert(!c.snapshot(103000).sensors.dhtOk);

  // 5. Test abortForOta cancels active test/dosing cleanly without leaving dosing relays ON.
  assert(parseCommand("TEST:1", cmd));
  c.command(cmd, 104000);
  assert(c.snapshot(104000).relay[0]);
  c.abortForOta(105000);
  auto afterOtaAbort = c.snapshot(105000);
  assert(!afterOtaAbort.relay[0] && !afterOtaAbort.relay[1] && !afterOtaAbort.relay[2] && !afterOtaAbort.relay[3]);
  assert(c.takeFilterReset());

  // 6. Test dosing priority (#1 TDS AB Mix, #2 pH) and pH Down still running above 1000 ppm & TDS limit.
  Controller c2;
  Settings st2 = st;
  st2.spPh = 6.0f;
  st2.spTds = 1200.0f;
  c2.begin(st2, 0, nullptr, nullptr, true, false); // Continuous mode for direct FSM verification.
  // After 60s warmup with low TDS (800) AND high pH (7.2): Nutrisi A (R3) MUST start first, NOT pH Down (R2).
  c2.tick(makeSensors(60000, 7.20f, 800.0f), 60000);
  auto snapTdsFirst = c2.snapshot(60000);
  assert(!strcmp(snapTdsFirst.state, "DOSE A"));
  assert(snapTdsFirst.relay[2] && !snapTdsFirst.relay[1]);

  // Complete DoseA -> GapAB -> DoseB -> MixAB, then once TDS is near target (1160 ppm, eTds=40 <= 50) and pH is still 6.40, pH Down (R2) micro-pulses!
  uint64_t t2 = 60000 + snapTdsFirst.lastDoseMs;
  c2.tick(makeSensors(t2, 6.40f, 1160.0f), t2); // -> GAP A-B
  t2 += config::AB_GAP_MS;
  c2.tick(makeSensors(t2, 6.40f, 1160.0f), t2); // -> DOSE B
  t2 += c2.snapshot(t2).lastDoseMs;
  c2.tick(makeSensors(t2, 6.40f, 1160.0f), t2); // -> MIX AB
  t2 += config::MIX_MS;
  c2.tick(makeSensors(t2, 6.40f, 1160.0f), t2); // -> DOSE pH- (micro-pulse <= 600 ms near target!)
  auto snapPhDown = c2.snapshot(t2);
  assert(!strcmp(snapPhDown.state, "DOSE pH-"));
  assert(snapPhDown.relay[1] && !snapPhDown.relay[2]);
  assert(snapPhDown.lastDoseMs <= config::MAX_PH_NEAR_DOSE_MS);

  // Complete Dose pH- -> MixPh; then test TDS > 2500 ppm still allows pH Down when pH=7.1, then enters TDS LIMIT when pH=6.0.
  t2 += snapPhDown.lastDoseMs;
  c2.tick(makeSensors(t2, 7.10f, 2600.0f), t2); // -> MIX pH
  t2 += config::MIX_MS;
  c2.tick(makeSensors(t2, 7.10f, 2600.0f), t2); // TDS > 2500 blocks AB, but pH Down STILL runs!
  assert(!strcmp(c2.snapshot(t2).state, "DOSE pH-"));
  t2 += c2.snapshot(t2).lastDoseMs;
  c2.tick(makeSensors(t2, 6.00f, 2600.0f), t2); // -> MIX pH
  t2 += config::MIX_MS;
  c2.tick(makeSensors(t2, 6.00f, 2600.0f), t2); // pH optimal + TDS > 2500 -> TDS LIMIT!
  assert(!strcmp(c2.snapshot(t2).state, "TDS LIMIT"));

  // 7. Test adaptive DFT cycle (day 15m ON / 15m OFF, night 15m ON / 45m OFF) + emergency manual control.
  Controller c3;
  c3.begin(st, 0, nullptr, nullptr, true, false, true); // DFT ON, continuous sensing for crisp timing.
  uint64_t t3 = config::MIX_MS; // 60s warmup finishes -> OPTIMAL
  c3.tick(makeSensors(t3, 6.00f, 900.0f), t3, 10); // 10:00 WIB (day)
  assert(!strcmp(c3.snapshot(t3).state, "OPTIMAL"));
  assert(c3.snapshot(t3).relay[4] && !c3.dftResting());

  // At 15 minutes ON (daytime 10:00 WIB): R5 enters 15-minute rest automatically.
  t3 = config::DFT_ON_MS;
  c3.tick(makeSensors(t3, 6.00f, 900.0f), t3, 10);
  assert(c3.dftResting() && !c3.snapshot(t3).relay[4]);
  assert(!strcmp(c3.snapshot(t3).state, "OPTIMAL"));

  // Still resting at +14 min; wakes up automatically at +15 min.
  c3.tick(makeSensors(t3 + config::DFT_DAY_OFF_MS - 1000, 6.00f, 900.0f), t3 + config::DFT_DAY_OFF_MS - 1000, 10);
  assert(c3.dftResting() && !c3.snapshot(t3 + config::DFT_DAY_OFF_MS - 1000).relay[4]);
  t3 += config::DFT_DAY_OFF_MS;
  c3.tick(makeSensors(t3, 6.00f, 900.0f), t3, 10);
  assert(!c3.dftResting() && c3.snapshot(t3).relay[4]);
  assert(!strcmp(c3.snapshot(t3).state, "WARMUP"));

  // Finish 60s warmup -> OPTIMAL, then reach night rest (21:00 WIB -> 45 min OFF).
  c3.tick(makeSensors(t3 + config::MIX_MS, 6.00f, 900.0f), t3 + config::MIX_MS, 21);
  assert(!strcmp(c3.snapshot(t3 + config::MIX_MS).state, "OPTIMAL"));
  t3 += config::DFT_ON_MS;
  c3.tick(makeSensors(t3, 6.00f, 900.0f), t3, 21);
  assert(c3.dftResting() && !c3.snapshot(t3).relay[4]);
  // At +20 min (would have woken in daytime), still resting at night!
  c3.tick(makeSensors(t3 + 20UL * 60UL * 1000UL, 6.00f, 900.0f), t3 + 20UL * 60UL * 1000UL, 21);
  assert(c3.dftResting() && !c3.snapshot(t3 + 20UL * 60UL * 1000UL).relay[4]);

  // Emergency manual WAKE during DFT rest via SETPOMPA:1 immediately starts R5 ON!
  uint64_t tWake = t3 + 21UL * 60UL * 1000UL;
  assert(parseCommand("SETPOMPA:1", cmd));
  c3.command(cmd, tWake);
  assert(!c3.dftResting() && c3.snapshot(tWake).relay[4]);

  // Emergency manual STOP via SETPOMPA:0 permanently stops R5 & disables DFT auto-restart!
  uint64_t tStop = tWake + 5000;
  assert(parseCommand("SETPOMPA:0", cmd));
  c3.command(cmd, tStop);
  assert(!c3.dftResting() && !c3.snapshot(tStop).relay[4]);
  assert(!strcmp(c3.snapshot(tStop).state, "PAUSED R5"));
  // Even 2 hours later, R5 MUST stay OFF!
  c3.tick(makeSensors(tStop + 7200000ULL, 6.00f, 900.0f), tStop + 7200000ULL, 10);
  assert(!c3.snapshot(tStop + 7200000ULL).relay[4] && !strcmp(c3.snapshot(tStop + 7200000ULL).state, "PAUSED R5"));

  // 8. Test anti-runaway dosing guard: 3 consecutive wrong-way pH Down doses lock dosing in DOSE LIMIT,
  //    stay locked past 1-hour budget reset while DFT R5 continues, and unlock on SETPOMPA:1.
  struct FaultLog { char lastMsg[MESSAGE_SIZE] = {}; int errors = 0; } faultLog;
  auto sink = [](const Event& e, void* ctx) {
    auto* fl = static_cast<FaultLog*>(ctx);
    if (!strcmp(e.type, "error")) {
      ++fl->errors;
      snprintf(fl->lastMsg, sizeof(fl->lastMsg), "%s", e.message);
    }
  };
  Controller c4;
  c4.begin(st, 0, sink, &faultLog, true, false, true);
  uint64_t t4 = config::MIX_MS;
  // Simulate ground-loop runaway: pH Down fires 3 times, yet pH climbs 6.35 -> 6.48 -> 6.96 -> 7.32!
  const float runawayPh[4] = {6.35f, 6.48f, 6.96f, 7.32f};
  for (int i = 0; i < 3; ++i) {
    c4.tick(makeSensors(t4, runawayPh[i], 900.0f), t4, 10);
    assert(!strcmp(c4.snapshot(t4).state, "DOSE pH-"));
    t4 += c4.snapshot(t4).lastDoseMs;
    c4.tick(makeSensors(t4, runawayPh[i], 900.0f), t4, 10); // -> MIX pH
    t4 += config::MIX_MS;
  }
  c4.tick(makeSensors(t4, runawayPh[3], 900.0f), t4, 10); // 3rd fail -> DOSE LIMIT fault lock!
  assert(!strcmp(c4.snapshot(t4).state, "DOSE LIMIT"));
  assert(c4.doseFaultLocked());
  assert(!c4.snapshot(t4).relay[1]); // pH Down stopped!
  assert(c4.snapshot(t4).relay[4]);  // R5 circulation stays alive!
  assert(strstr(faultLog.lastMsg, "3x pH Down") != nullptr);

  // Even after 1 hour budget timer elapses, fault lock stays active until operator intervenes.
  t4 += 3600001ULL;
  c4.tick(makeSensors(t4, 7.32f, 900.0f), t4, 10);
  assert(c4.doseFaultLocked() && !strcmp(c4.snapshot(t4).state, "DOSE LIMIT"));

  // Operator inspects tank and sends SETPOMPA:1 -> clears fault lock and resumes normal warmup!
  assert(parseCommand("SETPOMPA:1", cmd));
  c4.command(cmd, t4 + 1000);
  assert(!c4.doseFaultLocked());
  assert(!strcmp(c4.snapshot(t4 + 1000).state, "WARMUP"));

  // 9. Test on-device TinyML MLP forward inference & RLS adaptation (small/strong tank shrinks pulse!).
  const float phPredShort = tinyml::predictPhDelta(6.8f, 900.0f, false, 0.4f);
  const float phPredLong = tinyml::predictPhDelta(6.8f, 900.0f, false, 1.2f);
  assert(phPredShort > 0.02f && phPredLong > phPredShort);
  const float tdsPredShort = tinyml::predictTdsDelta(600.0f, 6.2f, 0.5f);
  const float tdsPredLong = tinyml::predictTdsDelta(600.0f, 6.2f, 2.0f);
  assert(tdsPredShort > 5.0f && tdsPredLong > tdsPredShort);

  tinyml::ResidualGain gPh;
  tinyml::resetResidualGain(gPh);
  const auto coldPlan = tinyml::mpcDoseDuration(true, 0.80f, 0.0f, 6.80f, 900.0f, false, 1.0f, gPh);
  assert(coldPlan.durationMs >= 100 && coldPlan.durationMs <= config::MAX_PH_DOSE_MS);
  // Observe a 3x more sensitive small tank -> alpha grows -> MPC picks a shorter, gentler pulse!
  assert(tinyml::updateResidualGain(true, gPh, coldPlan.predictedBaseDelta, coldPlan.predictedBaseDelta * 3.0f));
  assert(tinyml::updateResidualGain(true, gPh, coldPlan.predictedBaseDelta, coldPlan.predictedBaseDelta * 3.0f));
  assert(gPh.alpha > 2.0f);
  const auto adaptedPlan = tinyml::mpcDoseDuration(true, 0.80f, 0.0f, 6.80f, 900.0f, false, 1.0f, gPh);
  assert(adaptedPlan.durationMs < coldPlan.durationMs);

  puts("V2 controller, TinyML MLP-MPC + RLS, quiet-window, DFT cycle & anti-runaway tests passed.");
  return 0;
}
