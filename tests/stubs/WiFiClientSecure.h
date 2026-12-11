#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

namespace fake {
extern const char* response;
extern size_t position;
extern char request[20000];
extern size_t sent;
extern uint32_t clock;
extern bool holdOpen, trusted, connectionOk, writeOk;
inline unsigned connects = 0;
}
inline uint32_t millis() { return fake::clock; }
inline void vTaskDelay(uint32_t ms) { fake::clock+=ms; }
inline uint32_t pdMS_TO_TICKS(uint32_t ms) { return ms; }
class WiFiClientSecure {
 public:
  void stop() {}
  void useBuiltinCACertBundle() { fake::trusted=true; }
  void setHandshakeTimeout(unsigned) {}
  void setTimeout(unsigned) {}
  bool connect(const char*,int,unsigned) {
    ++fake::connects;
    fake::position=0;fake::sent=0;fake::request[0]=0;return fake::connectionOk;
  }
  int available() { return fake::response[fake::position]!=0; }
  bool connected() { return available()||fake::holdOpen; }
  int read() { return available()?static_cast<unsigned char>(fake::response[fake::position++]):-1; }
  size_t write(const uint8_t* data,size_t size) {
    if(!fake::writeOk||fake::sent+size>=sizeof(fake::request)) return 0;
    memcpy(fake::request+fake::sent,data,size);fake::sent+=size;fake::request[fake::sent]=0;return size;
  }
};
