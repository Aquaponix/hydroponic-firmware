#pragma once
#include "setting.h"
#include <WiFiClientSecure.h>
#include <stddef.h>
#include <stdint.h>

class Https {
 public:
  char body[8192] = {};
  char etag[128] = {};
  int request(const char* host, const char* method, const char* path, const char* payload = nullptr,
              const char* contentType = "application/json", const char* match = nullptr,
              bool wantEtag = false, bool keepAlive = false);
  void close();

 private:
  WiFiClientSecure client_;
  uint64_t started_ = 0;
  char connectedHost_[128] = {};
  bool serverClosed_ = false;
  int byte();
  bool line(char* out, size_t capacity);
  bool send(const char* text);
  int executeOnce(const char* host, const char* method, const char* path, const char* payload,
                  const char* contentType, const char* match, bool wantEtag, bool keepAlive,
                  bool reuseExisting, bool& gotStatusLine);
  int receive(bool& gotStatusLine, bool& canReuse);
};
