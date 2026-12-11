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
    c.tick(makeSensors(t, 6.22f, 900.0f), t);
  }
  auto afterWarmup = c.snapshot(80000);
  assert(!strcmp(afterWarmup.state, "OPTIMAL"));
  assert(afterWarmup.relay[4]);  // R5 back ON!
  assert(!afterWarmup.relay[0]); // NO false pH Up dosing!
  assert(fabsf(afterWarmup.sensors.ph - 6.22f) < 0.05f);

  // 2. Test CALPH7 gives explicit instruction to proceed to CALPH4.
  assert(parseCommand("CALPH7", cmd));
  c.command(cmd, 81000);
  assert(strstr(c.snapshot(81000).commandStatus, "CALPH4") != nullptr);

  // 3. Test CALTDS:1382 accepted in V2.
  assert(parseCommand("CALTDS:1382", cmd));
  assert(cmd.kind == CommandKind::CalTds && fabsf(cmd.value - 1382.0f) < 0.01f);

  puts("V2 controller & quiet-window tests passed.");
  return 0;
}
