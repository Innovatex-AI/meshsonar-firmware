// MiraMEMS DA217 accelerometer on the Heltec V4 Expansion Kit sensor bus (Wire, I2C 0x26, chip ID 0x13).
// Used only to pick the screen orientation.
#pragma once
#include <Arduino.h>
#include <Wire.h>

class MSImu {
  uint8_t _addr = 0;
  bool _ok = false;
  bool writeReg(uint8_t r, uint8_t v);
  bool readRegs(uint8_t r, uint8_t* out, int n);
public:
  bool begin();
  bool isOk() const { return _ok; }
  uint8_t address() const { return _addr; }
  // raw acceleration, arbitrary units (about 1000 = 1 g); false if the read failed
  bool read(int& x, int& y, int& z);
};
