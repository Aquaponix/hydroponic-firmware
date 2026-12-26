#pragma once
#include "model.h"
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

namespace shared {
struct NetworkStatus {
  bool wifi = false, ntp = false, firebase = false, ready = false, otaReady = false;
  int http = 0;
  uint32_t dropped = 0;
  char ip[16] = {};
};
extern QueueHandle_t snapshots, commands, acknowledgements, events, network;
extern uint32_t bootId;
bool begin();
void captureEvent(const hydro::Event& event, void* context);
uint32_t droppedEvents();
void requestOtaPause(bool active);
bool otaPauseRequested();
void setControlPausedForOta(bool paused);
bool controlPausedForOta();
}
