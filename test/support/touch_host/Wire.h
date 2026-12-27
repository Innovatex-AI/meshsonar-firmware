// An I2C bus with one touch controller at 0x2E that answers with the frame the test set. A test can listen to what is
// written (heard) and answer reads itself (answer returns false: the frame).
#pragma once
#include "Arduino.h"
struct TwoWire {
  uint8_t frame[16] = {0}, addr = 0, at = 0;
  uint8_t tx[32]; int txn = 0;
  void (*heard)(const uint8_t*, int) = nullptr;
  bool (*answer)(const uint8_t* reg, int regn, uint8_t* out, int n) = nullptr;
  uint8_t own[64]; bool use_own = false;
  int sda = -1, scl = -1; uint32_t hz = 0;
  void begin(int d, int c, uint32_t f = 0) { sda = d; scl = c; hz = f; }
  void setClock(uint32_t f) { hz = f; }
  void beginTransmission(int a) { addr = (uint8_t)a; txn = 0; }
  size_t write(uint8_t v) { at = 0; if (txn < 32) tx[txn++] = v; return 1; }
  uint8_t endTransmission(bool = true) { if (addr != 0x2E) return 2; if (heard) heard(tx, txn); return 0; }
  int requestFrom(int, int n) { at = 0; use_own = answer && n <= 64 && answer(tx, txn, own, n); return n; }
  int read() { if (use_own) return own[at++]; return at < 16 ? frame[at++] : 0xFF; }
};
inline TwoWire Wire, Wire1;
