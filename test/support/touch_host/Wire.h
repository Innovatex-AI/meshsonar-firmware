// An I2C bus with one touch controller at 0x2E that answers with the frame the test set. It also knows the messages of
// MSTouchZero.h: the replies follow what the controller's own program does with them.
#pragma once
#include "Arduino.h"
struct TwoWire {
  uint8_t frame[16] = {0}, addr = 0, at = 0;
  int sda = -1, scl = -1; uint32_t hz = 0;
  uint8_t sent[16] = {0}; int nsent = 0;
  bool open = false, never_closes = false, deaf = false; int zeroed = 0, opened = 0; int16_t off[12] = {0};
  void begin(int d, int c, uint32_t f = 0) { sda = d; scl = c; hz = f; }
  void setClock(uint32_t f) { hz = f; }
  void beginTransmission(int a) { addr = (uint8_t)a; nsent = 0; }
  size_t write(uint8_t b) { at = 0; if (nsent < 16) sent[nsent++] = b; return 1; }
  uint8_t endTransmission(bool = true) {
    if (addr != 0x2E) return 2;
    if (nsent == 8 && sent[6] == 0x35 && !deaf) {   // a message: a name and its complement, sum 0
      uint8_t sum = 0; for (int i = 0; i < 8; i++) sum += sent[i];
      if (!sum && (uint8_t)(sent[0] + sent[1]) == 0xFF) {
        if (sent[0] == 0x42 && sent[4] == 0xC1) { open = true; opened++; }
        if (sent[0] == 0x98 && sent[2] == 0x36 && sent[3] == 0x35 && sent[4] == 0xAA) { zeroed++; for (int16_t& o : off) o = 0; }
      }
    }
    if (open && nsent == 3 && sent[0] == 0 && sent[1] == 3 && sent[2] == 5 && !never_closes) open = false;
    return 0;
  }
  int requestFrom(int, int n) { at = 0; return n; }
  int read() {
    if (open && nsent == 2) {
      int a = (sent[0] << 8 | sent[1]) + at++;
      if (a == 0x0001) return 0x5C;
      if (a == 0x0003) return 0x01;
      if (a >= 0x9E00 && a < 0x9E04) { static const uint8_t ID[4] = { 1, 2, 14, 16 }; return ID[a - 0x9E00]; }
      if (a >= 0x91D8 && a < 0x91D8 + 24) { int i = a - 0x91D8; return (uint8_t)((uint16_t)off[i / 2] >> (i & 1 ? 8 : 0)); }
      return 0;
    }
    if (open) return 0xFF;   // no touch reports in this state
    return at < 16 ? frame[at++] : 0xFF;
  }
};
inline TwoWire Wire, Wire1;
