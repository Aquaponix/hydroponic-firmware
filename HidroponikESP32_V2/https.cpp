#include "https.h"
#include <strings.h>
#include <stdlib.h>
#include <string.h>

int Https::byte() {
  while (millis() - started_ < config::HTTP_TIMEOUT_MS) {
    if (client_.available()) return client_.read();
    if (!client_.connected()) break;
    vTaskDelay(pdMS_TO_TICKS(5));
  }
  return -1;
}
bool Https::line(char* out, size_t cap) {
  size_t n = 0;
  for (;;) {
    const int c = byte();
    if (c < 0) return false;
    if (c == '\n') {
      if (n && out[n - 1] == '\r') --n;
      out[n] = '\0';
      return true;
    }
    if (n + 1 >= cap) return false;
    out[n++] = static_cast<char>(c);
  }
}
bool Https::send(const char* text) {
  const size_t length = strlen(text);
  size_t sent = 0;
  while (sent < length && millis() - started_ < config::HTTP_TIMEOUT_MS) {
    const size_t n = client_.write(reinterpret_cast<const uint8_t*>(text) + sent, length - sent);
    if (!n) return false;
    sent += n;
  }
  return sent == length;
}
void Https::close() {
  client_.stop();
  connectedHost_[0] = 0;
  serverClosed_ = false;
}
int Https::executeOnce(const char* host, const char* method, const char* path, const char* payload,
                       const char* contentType, const char* match, bool wantEtag, bool keepAlive,
                       bool reuseExisting, bool& gotStatusLine) {
  body[0] = 0; etag[0] = 0; serverClosed_ = false; gotStatusLine = false;
  started_ = millis();
  if (!reuseExisting) {
    close();
    client_.useBuiltinCACertBundle();
    client_.setHandshakeTimeout(10);
    client_.setTimeout(config::HTTP_TIMEOUT_MS);
    if (!client_.connect(host, 443, config::HTTP_TIMEOUT_MS)) { close(); return -1; }
    const size_t hostLen = strlen(host);
    if (keepAlive && hostLen < sizeof(connectedHost_)) {
      memcpy(connectedHost_, host, hostLen + 1);
    }
  }
  bool ok = send(method) && send(" ") && send(path) && send(" HTTP/1.1\r\nHost: ") && send(host) &&
    send(keepAlive ? "\r\nConnection: keep-alive\r\nAccept: application/json\r\nAccept-Encoding: identity\r\n"
                   : "\r\nConnection: close\r\nAccept: application/json\r\nAccept-Encoding: identity\r\n");
  if (wantEtag) ok = ok && send("X-Firebase-ETag: true\r\n");
  if (match) ok = ok && send("If-Match: ") && send(match) && send("\r\n");
  if (payload) {
    char length[40];
    snprintf(length, sizeof(length), "\r\nContent-Length: %u\r\n", unsigned(strlen(payload)));
    ok = ok && send("Content-Type: ") && send(contentType) && send(length);
  }
  ok = ok && send("\r\n");
  if (payload) ok = ok && send(payload);
  bool canReuse = false;
  const int result = ok ? receive(gotStatusLine, canReuse) : -2;
  if (!keepAlive || !canReuse || serverClosed_ || result < 0) {
    close();
  }
  return result;
}
int Https::request(const char* host, const char* method, const char* path, const char* payload,
                   const char* contentType, const char* match, bool wantEtag, bool keepAlive) {
  const bool canTryReuse = keepAlive && connectedHost_[0] != 0 &&
                           strcmp(connectedHost_, host) == 0 && client_.connected();
  bool gotStatusLine = false;
  int result = executeOnce(host, method, path, payload, contentType, match, wantEtag,
                           keepAlive, canTryReuse, gotStatusLine);
  if (canTryReuse && (result == -2 || (result == -3 && !gotStatusLine))) {
    result = executeOnce(host, method, path, payload, contentType, match, wantEtag,
                         keepAlive, false, gotStatusLine);
  }
  return result;
}
int Https::receive(bool& gotStatusLine, bool& canReuse) {
  canReuse = false;
  char text[768];
  if (!line(text, sizeof(text))) return -3;
  int status = 0;
  if (sscanf(text, "HTTP/1.%*d %d", &status) != 1) return -3;
  gotStatusLine = true;
  long length = -1;
  bool chunks = false;
  unsigned headers = 0;
  while (line(text, sizeof(text))) {
    if (!text[0]) break;
    headers += strlen(text);
    if (headers > 8192) return -4;
    if (!strncasecmp(text, "Content-Length:", 15)) {
      char* end = nullptr;
      length = strtol(text + 15, &end, 10);
      if (!end || *end || length < 0 || static_cast<size_t>(length) >= sizeof(body)) return -4;
    } else if (!strncasecmp(text, "Transfer-Encoding:", 18)) {
      const char* v = text + 18;
      while (*v == ' ') ++v;
      if (strcasecmp(v, "chunked")) return -4;
      chunks = true;
    } else if (!strncasecmp(text, "ETag:", 5)) {
      const char* v = text + 5;
      while (*v == ' ') ++v;
      const size_t vLen = strlen(v);
      if (vLen >= sizeof(etag)) return -4;
      memcpy(etag, v, vLen + 1);
    } else if (!strncasecmp(text, "Content-Encoding:", 17)) {
      const char* v = text + 17;
      while (*v == ' ') ++v;
      if (strcasecmp(v, "identity")) return -4;
    } else if (!strncasecmp(text, "Connection:", 11)) {
      const char* v = text + 11;
      while (*v == ' ') ++v;
      if (!strcasecmp(v, "close")) serverClosed_ = true;
    }
  }
  if (text[0]) return -3;
  if (status == 204 || status == 304) { canReuse = !serverClosed_; return status; }
  size_t used = 0;
  if (chunks) {
    for (;;) {
      if (!line(text, sizeof(text))) return -3;
      char* end = nullptr;
      const unsigned long count = strtoul(text, &end, 16);
      if (end == text || (*end && *end != ';') || count >= sizeof(body) - used) return -4;
      if (count == 0) {
        do {
          if (!line(text, sizeof(text))) return -3;
          headers += strlen(text);
          if (headers > 8192) return -4;
        } while (text[0]);
        break;
      }
      for (unsigned long i = 0; i < count; ++i) {
        const int c = byte();
        if (c < 0) return -3;
        body[used++] = static_cast<char>(c);
      }
      if (byte() != '\r' || byte() != '\n') return -3;
    }
    canReuse = !serverClosed_;
  } else if (length >= 0) {
    for (long i = 0; i < length; ++i) {
      const int c = byte();
      if (c < 0) return -3;
      body[used++] = static_cast<char>(c);
    }
    canReuse = !serverClosed_;
  } else {
    while (client_.connected() || client_.available()) {
      const int c = byte();
      if (c < 0) { if (client_.connected()) return -3; break; }
      if (used + 1 >= sizeof(body)) return -4;
      body[used++] = static_cast<char>(c);
    }
  }
  body[used] = 0;
  return status;
}
