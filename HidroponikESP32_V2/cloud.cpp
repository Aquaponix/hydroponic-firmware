#include "cloud.h"
#include "shared.h"
#include "hardware.h"
#include "json_codec.h"
#include "https.h"
#include <Arduino.h>
#include <ArduinoOTA.h>
#include <WiFi.h>
#include <esp_sntp.h>
#include <sys/time.h>
#include <atomic>
#include <stdio.h>
#include <string.h>

namespace {
Https http;
JsonCodec json;
constexpr size_t JSON_PAYLOAD_CAPACITY = 4096;
char idToken[4096] = {}, refreshToken[2048] = {}, url[4608] = {};
char payload[6400] = {};
shared::NetworkStatus status;
std::atomic<bool> synced{false};
uint64_t tokenUntil = 0, lastAuthAttempt = 0, last401Log = 0;
uint8_t consecutive401 = 0, consecutiveHttpErr = 0, wifiReconnectFails = 0;

void onTimeSync(timeval*) { synced.store(true, std::memory_order_relaxed); }

uint64_t timestamp(uint64_t monotonic) {
  if (!synced.load(std::memory_order_relaxed)) return 0;
  timeval tv{}; gettimeofday(&tv, nullptr);
  const uint64_t epoch = static_cast<uint64_t>(tv.tv_sec) * 1000ULL + tv.tv_usec / 1000;
  const uint64_t now = hardware::monotonicMs();
  if (monotonic > now || epoch < 1704067200000ULL || now - monotonic > epoch - 1704067200000ULL) return 0;
  return epoch - (now - monotonic);
}

bool copyToken(char* dest, size_t size, const char* src) {
  if (!src || !*src || strlen(src) >= size) return false;
  memcpy(dest, src, strlen(src) + 1);
  return true;
}

bool encodeForm(const char* input, char* output, size_t capacity) {
  static const char hex[] = "0123456789ABCDEF";
  size_t n = 0;
  for (const unsigned char* p = reinterpret_cast<const unsigned char*>(input); *p; ++p) {
    const bool plain = (*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') ||
                       *p == '-' || *p == '_' || *p == '.' || *p == '~';
    if (n + (plain ? 1 : 3) >= capacity) return false;
    if (plain) output[n++] = static_cast<char>(*p);
    else { output[n++] = '%'; output[n++] = hex[*p >> 4]; output[n++] = hex[*p & 15]; }
  }
  output[n] = 0;
  return true;
}

bool ensureAuth(uint64_t now) {
  if (idToken[0] && now + 120000 < tokenUntil) return true;
  if (lastAuthAttempt && now - lastAuthAttempt < config::AUTH_RETRY_MS) return false;
  lastAuthAttempt = now;
  const bool refresh = refreshToken[0] != 0;
  int code = 0;
  if (refresh) {
    const char prefix[] = "grant_type=refresh_token&refresh_token=";
    const size_t prefixLength = sizeof(prefix) - 1;
    memcpy(payload, prefix, sizeof(prefix));
    if (!encodeForm(refreshToken, payload + prefixLength, sizeof(payload) - prefixLength)) {
      memset(payload, 0, sizeof(payload));
      return false;
    }
    snprintf(url, sizeof(url), "/v1/token?key=%s", config::FIREBASE_API_KEY);
    code = http.request("securetoken.googleapis.com", "POST", url, payload, "application/x-www-form-urlencoded");
  } else {
    json.reset();
    json.doc["email"] = config::DEVICE_EMAIL;
    json.doc["password"] = config::DEVICE_PASSWORD;
    json.doc["returnSecureToken"] = true;
    if (!json.write(payload, JSON_PAYLOAD_CAPACITY)) return false;
    snprintf(url, sizeof(url), "/v1/accounts:signInWithPassword?key=%s", config::FIREBASE_API_KEY);
    code = http.request("identitytoolkit.googleapis.com", "POST", url, payload);
  }
  memset(payload, 0, sizeof(payload));
  status.http = code;
  if (code != 200 || !json.parse(http.body)) {
    if (code == 400 || code == 401) { idToken[0] = 0; refreshToken[0] = 0; tokenUntil = 0; }
    status.firebase = false;
    return false;
  }
  const char* id = json.doc[refresh ? "id_token" : "idToken"];
  const char* token = json.doc[refresh ? "refresh_token" : "refreshToken"];
  const char* expires = json.doc[refresh ? "expires_in" : "expiresIn"];
  char* end = nullptr;
  const long seconds = expires ? strtol(expires, &end, 10) : 0;
  if (!expires || !end || *end || seconds < 300 || seconds > 86400 ||
      !id || strlen(id) >= sizeof(idToken) || !token || strlen(token) >= sizeof(refreshToken)) {
    idToken[0] = 0; refreshToken[0] = 0;
    return false;
  }
  if (!copyToken(idToken, sizeof(idToken), id) || !copyToken(refreshToken, sizeof(refreshToken), token)) return false;
  tokenUntil = hardware::monotonicMs() + static_cast<uint64_t>(seconds) * 1000ULL;
  memset(http.body, 0, sizeof(http.body));
  return true;
}

int database(const char* method, const char* path, const char* body = nullptr,
             const char* match = nullptr, bool etag = false, bool silent = false) {
  const int n = snprintf(url, sizeof(url), "%s?auth=%s%s", path, idToken, silent ? "&print=silent" : "");
  if (n < 0 || static_cast<size_t>(n) >= sizeof(url)) return -4;
  const int code = http.request(config::FIREBASE_HOST, method, url, body, "application/json", match, etag, true);
  status.http = code;
  status.firebase = code >= 200 && code < 300;
  if (status.firebase) {
    consecutive401 = 0;
    consecutiveHttpErr = 0;
  } else {
    if (consecutiveHttpErr < 255) ++consecutiveHttpErr;
    if (consecutiveHttpErr >= 3) {
      http.close();
      consecutiveHttpErr = 0;
    }
    if (code == 401) {
      const uint64_t now = hardware::monotonicMs();
      if (consecutive401 == 0) {
        idToken[0] = 0; tokenUntil = 0; lastAuthAttempt = 0;
      } else {
        idToken[0] = 0; tokenUntil = 0;
        if (last401Log == 0 || now - last401Log >= config::AUTH_RETRY_MS) {
          last401Log = now;
          Serial.printf("[CLOUD] HTTP 401 pada %s (cek /allowed_devices/<UID> di Firebase)\n", path);
        }
      }
      if (consecutive401 < 255) ++consecutive401;
    }
  }
  return code;
}

bool publish(const hydro::Snapshot& s) {
  return json.telemetry(s, status, timestamp(s.monotonicMs), payload, JSON_PAYLOAD_CAPACITY) &&
         database("PUT", "/hidroponik/telemetry.json", payload, nullptr, false, true) == 204;
}

bool poll(bool& quarantine) {
  if (uxQueueSpacesAvailable(shared::commands) == 0) return false;
  if (database("GET", "/hidroponik/command.json", nullptr, nullptr, true) != 200 || !http.etag[0]) return false;
  if (!json.parse(http.body)) return false;
  if (json.doc.isNull() || (json.doc.is<const char*>() && !json.doc.as<const char*>()[0])) {
    quarantine = false; status.ready = true;
    return false;
  }
  hydro::Command c;
  if (json.doc.is<const char*>()) hydro::parseCommand(json.doc.as<const char*>(), c);
  if (quarantine) c.kind = hydro::CommandKind::Discarded;
  c.fromCloud = true;
  char tag[128]; snprintf(tag, sizeof(tag), "%s", http.etag);
  if (database("PUT", "/hidroponik/command.json", "\"\"", tag) != 200) return false;
  quarantine = false; status.ready = true;
  return xQueueSend(shared::commands, &c, 0) == pdTRUE;
}

bool configured() {
  if (!config::WIFI_SSID[0] || !config::FIREBASE_API_KEY[0] || !config::FIREBASE_HOST[0] ||
      !config::DEVICE_EMAIL[0] || !config::DEVICE_PASSWORD[0]) return false;
  for (const char* p = config::FIREBASE_HOST; *p; ++p) {
    if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '.' || *p == '-')) {
      return false;
    }
  }
  return strlen(config::FIREBASE_HOST) < 200 && strlen(config::FIREBASE_API_KEY) < 256;
}

bool otaStarted = false;
bool otaDisabledLogged = false;
unsigned otaLastPct = 101;

void startOtaIfConfigured() {
  if (otaStarted) return;
  if (!config::OTA_PASSWORD[0]) {
    if (!otaDisabledLogged) {
      otaDisabledLogged = true;
      Serial.println("[OTA] Nonaktif: isi SECRET_OTA_PASSWORD di secrets.h/setting.h untuk mengaktifkan upload Wi-Fi");
    }
    status.otaReady = false;
    return;
  }
  ArduinoOTA.setPort(config::OTA_PORT);
  ArduinoOTA.setHostname(config::OTA_HOSTNAME);
  ArduinoOTA.setPassword(config::OTA_PASSWORD);
  ArduinoOTA.setRebootOnSuccess(true);
  ArduinoOTA.onPrepare([]() {
    shared::requestOtaPause(true);
    hardware::safeOutputs();
    http.close();
    const uint64_t waitStart = hardware::monotonicMs();
    while (!shared::controlPausedForOta() && hardware::monotonicMs() - waitStart < 500) {
      vTaskDelay(pdMS_TO_TICKS(10));
    }
    hardware::safeOutputs();
  });
  ArduinoOTA.onStart([]() {
    otaLastPct = 101;
    Serial.printf("[OTA] Mulai update %s; seluruh relay OFF aman\n",
                  ArduinoOTA.getCommand() == U_FLASH ? "firmware" : "filesystem");
  });
  ArduinoOTA.onProgress([](unsigned int progress, unsigned int total) {
    if (!total) return;
    const unsigned pct = static_cast<unsigned>((progress * 100ULL) / total);
    if (otaLastPct > 100 || pct >= otaLastPct + 20 || pct == 100) {
      otaLastPct = pct;
      Serial.printf("[OTA] Progress: %u%%\n", pct);
    }
  });
  ArduinoOTA.onEnd([]() {
    Serial.println("[OTA] Selesai; reboot ke firmware baru...");
  });
  ArduinoOTA.onError([](ota_error_t error) {
    const char* name = "UNKNOWN";
    switch (error) {
      case OTA_AUTH_ERROR:    name = "AUTH"; break;
      case OTA_BEGIN_ERROR:   name = "BEGIN"; break;
      case OTA_CONNECT_ERROR: name = "CONNECT"; break;
      case OTA_RECEIVE_ERROR: name = "RECEIVE"; break;
      case OTA_END_ERROR:     name = "END"; break;
    }
    Serial.printf("[OTA] Gagal (%s); melanjutkan operasi normal\n", name);
    shared::requestOtaPause(false);
  });
  ArduinoOTA.begin();
  otaStarted = true;
  status.otaReady = true;
  Serial.printf("[OTA] Siap di %s.local (%s:%u)\n",
                config::OTA_HOSTNAME, status.ip[0] ? status.ip : "0.0.0.0",
                static_cast<unsigned>(config::OTA_PORT));
}
}

void cloudTask(void*) {
  const bool enabled = configured();
  if (config::WIFI_SSID[0]) {
    WiFi.mode(WIFI_STA); WiFi.setAutoReconnect(true);
    WiFi.begin(config::WIFI_SSID, config::WIFI_PASSWORD);
    sntp_set_time_sync_notification_cb(onTimeSync);
    configTime(0, 0, config::NTP_PRIMARY, config::NTP_SECONDARY, config::NTP_TERTIARY);
  } else {
    WiFi.mode(WIFI_OFF);
  }

  uint64_t wifiRetry = 0, lastPublish = 0, lastPoll = 0, lastHistory = 0, eventRetry = 0;
  bool quarantine = true, waitingAck = false, haveAck = false, haveEvent = false, wasConnected = false;
  hydro::Snapshot latest, ack;
  hydro::Event event;
  char eventId[40] = {};
  uint32_t eventSeq = 0;

  for (;;) {
    uint64_t now = hardware::monotonicMs();
    status.wifi = WiFi.status() == WL_CONNECTED;
    status.ntp = timestamp(now) != 0;
    if (!status.wifi) {
      if (otaStarted) {
        ArduinoOTA.end();
        otaStarted = false;
      }
      status.otaReady = false;
      status.ip[0] = 0;
      http.close();
      status.firebase = false; status.ready = false;
      if (wasConnected) quarantine = true;
      if (config::WIFI_SSID[0] && now - wifiRetry >= config::WIFI_RETRY_MS) {
        wifiRetry = now;
        if (++wifiReconnectFails >= 4) {
          // Escalate to full Wi-Fi reset if soft reconnect fails repeatedly (e.g., after router reboot).
          wifiReconnectFails = 0;
          WiFi.disconnect(false);
          WiFi.begin(config::WIFI_SSID, config::WIFI_PASSWORD);
        } else {
          WiFi.reconnect();
        }
      }
    } else {
      wifiReconnectFails = 0;
      const IPAddress ip = WiFi.localIP();
      snprintf(status.ip, sizeof(status.ip), "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
      startOtaIfConfigured();
      if (otaStarted) {
        ArduinoOTA.handle();
        if (shared::otaPauseRequested()) {
          shared::requestOtaPause(false);
        }
      }
    }
    wasConnected = status.wifi;

    if (xQueuePeek(shared::snapshots, &latest, 0) != pdTRUE) { vTaskDelay(pdMS_TO_TICKS(50)); continue; }
    if (waitingAck && !haveAck && xQueueReceive(shared::acknowledgements, &ack, 0) == pdTRUE) haveAck = true;

    if (enabled && status.wifi && status.ntp && ensureAuth(now)) {
      const bool wasReady = status.ready;
      if (!waitingAck && (lastPoll == 0 || now - lastPoll >= config::COMMAND_POLL_MS)) {
        lastPoll = now;
        waitingAck = poll(quarantine);
      }
      if (!wasReady && status.ready) {
        lastPublish = 0; // Segera kirim cloud_ready=true tanpa menunggu siklus TELEMETRY_MS berikutnya.
      }
      now = hardware::monotonicMs();
      if (haveAck) {
        hydro::Snapshot reply = latest;
        reply.commandSeq = ack.commandSeq;
        memcpy(reply.commandStatus, ack.commandStatus, sizeof(reply.commandStatus));
        memcpy(reply.lastCommand, ack.lastCommand, sizeof(reply.lastCommand));
        if (publish(reply)) { haveAck = false; waitingAck = false; lastPublish = hardware::monotonicMs(); }
      } else if (lastPublish == 0 || now - lastPublish >= config::TELEMETRY_MS) {
        lastPublish = now;
        publish(latest);
      }
      if (!haveEvent) {
        if (xQueueReceive(shared::events, &event, 0) == pdTRUE) haveEvent = true;
        else if (now - lastHistory >= config::HISTORY_MS) {
          event = hydro::Event{};
          event.snapshot = latest;
          snprintf(event.type, sizeof(event.type), "telemetry");
          snprintf(event.message, sizeof(event.message), "Sampel berkala");
          haveEvent = true; lastHistory = now;
        }
        if (haveEvent) {
          snprintf(eventId, sizeof(eventId), "%08lx-%lu",
                   static_cast<unsigned long>(shared::bootId),
                   static_cast<unsigned long>(++eventSeq));
        }
      }
      if (haveEvent && now >= eventRetry) {
        const uint64_t ts = timestamp(event.snapshot.monotonicMs);
        if (ts && json.history(event, ts, eventId, payload, JSON_PAYLOAD_CAPACITY)) {
          const int code = database("POST", "/hidroponik/history.json", payload);
          if (code == 200) haveEvent = false;
          else if (code == 400) { haveEvent = false; ++status.dropped; }
          eventRetry = hardware::monotonicMs() + (haveEvent ? 5000 : 0);
        }
      }
    }
    xQueueOverwrite(shared::network, &status);
    vTaskDelay(pdMS_TO_TICKS(50));
  }
}
