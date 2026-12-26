#include "shared.h"
#include <atomic>

namespace shared {
QueueHandle_t snapshots = nullptr, commands = nullptr, acknowledgements = nullptr, events = nullptr, network = nullptr;
uint32_t bootId = 0;
static std::atomic<uint32_t> dropped{0};
static std::atomic<bool> otaPause{false};
static std::atomic<bool> controlPaused{false};
static StaticQueue_t snapshotObject, commandObject, ackObject, eventObject, networkObject;
alignas(8) static uint8_t snapshotBuffer[sizeof(hydro::Snapshot)];
alignas(8) static uint8_t commandBuffer[sizeof(hydro::Command) * config::COMMAND_QUEUE_LENGTH];
alignas(8) static uint8_t ackBuffer[sizeof(hydro::Snapshot)];
alignas(8) static uint8_t eventBuffer[sizeof(hydro::Event) * config::EVENT_QUEUE_LENGTH];
alignas(8) static uint8_t networkBuffer[sizeof(NetworkStatus)];

bool begin() {
  snapshots = xQueueCreateStatic(1, sizeof(hydro::Snapshot), snapshotBuffer, &snapshotObject);
  commands = xQueueCreateStatic(config::COMMAND_QUEUE_LENGTH, sizeof(hydro::Command), commandBuffer, &commandObject);
  acknowledgements = xQueueCreateStatic(1, sizeof(hydro::Snapshot), ackBuffer, &ackObject);
  events = xQueueCreateStatic(config::EVENT_QUEUE_LENGTH, sizeof(hydro::Event), eventBuffer, &eventObject);
  network = xQueueCreateStatic(1, sizeof(NetworkStatus), networkBuffer, &networkObject);
  return snapshots && commands && acknowledgements && events && network;
}
void captureEvent(const hydro::Event& e, void*) {
  if (xQueueSend(events, &e, 0) != pdTRUE) dropped.fetch_add(1, std::memory_order_relaxed);
}
uint32_t droppedEvents() { return dropped.load(std::memory_order_relaxed); }
void requestOtaPause(bool active) { otaPause.store(active, std::memory_order_release); }
bool otaPauseRequested() { return otaPause.load(std::memory_order_acquire); }
void setControlPausedForOta(bool paused) { controlPaused.store(paused, std::memory_order_release); }
bool controlPausedForOta() { return controlPaused.load(std::memory_order_acquire); }
}
