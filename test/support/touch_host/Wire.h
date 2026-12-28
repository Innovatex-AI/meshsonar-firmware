// An I2C bus with one touch controller at 0x2E that answers with the frame the test set.
#pragma once
#include "Arduino.h"
struct TwoWire {
  uint8_t frame[16] = {0}, addr = 0, at = 0;
  int sda = -1, scl = -1; uint32_t hz = 0;
  void begin(int d, int c, uint32_t f = 0) { sda = d; scl = c; hz = f; }
  void setClock(uint32_t f) { hz = f; }
  void beginTransmission(int a) { addr = (uint8_t)a; }
  size_t write(uint8_t) { at = 0; return 1; }
  uint8_t endTransmission(bool = true) { return addr == 0x2E ? 0 : 2; }
  int requestFrom(int, int n) { at = 0; return n; }
  int read() { return at < 16 ? frame[at++] : 0xFF; }
};
inline TwoWire Wire, Wire1;
