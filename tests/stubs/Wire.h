#pragma once
#include <stddef.h>
#include <stdint.h>

class TwoWire {
 public:
  uint8_t expectedAddress = 0x48;
  bool connected = true;
  bool stalled = false;
  bool wrongConfig = false;
  bool shortRead = false;
  unsigned starts[4] = {};
  uint16_t lastConfig = 0;

  void beginTransmission(uint8_t address) { address_ = address; size_ = 0; }
  size_t write(uint8_t value) { tx_[size_++] = value; return 1; }
  uint8_t endTransmission(bool = true) {
    if (!connected || address_ != expectedAddress) return 2;
    reg_ = tx_[0];
    if (size_ == 3 && reg_ == 1) {
      lastConfig = static_cast<uint16_t>(tx_[1] << 8 | tx_[2]);
      channel_ = ((lastConfig >> 12) & 7) - 4;
      ++starts[channel_];
    }
    return 0;
  }
  size_t requestFrom(uint8_t address, uint8_t count) {
    if (!connected || address != expectedAddress || shortRead) return 0;
    if (reg_ == 1) {
      rx_ = lastConfig;
      if (stalled) rx_ &= 0x7fff;
      if (wrongConfig) rx_ ^= 0x1000;
    } else {
      rx_ = starts[channel_] == 1 ? 0x7fff : (channel_ == 0 ? 16000 : 8000);
    }
    remaining_ = count;
    return count;
  }
  int read() {
    if (!remaining_) return -1;
    return --remaining_ ? rx_ >> 8 : rx_ & 0xff;
  }

 private:
  uint8_t address_ = 0, reg_ = 0, tx_[3] = {};
  unsigned size_ = 0, channel_ = 0, remaining_ = 0;
  uint16_t rx_ = 0;
};

extern TwoWire Wire;
