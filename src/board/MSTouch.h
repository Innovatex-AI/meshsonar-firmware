// CHSC6x capacitive touch on the Heltec V4 Expansion Kit (Touch).
// Reports in the base landscape frame (320x240, the panel at rotation 3); LVGL then applies any UI rotation.
// The raw-to-screen mapping comes from a 3-point calibration saved in NVS ("msui" namespace).
#pragma once
#include <Arduino.h>
#include <Wire.h>

struct MSTouchCal {
  uint8_t valid = 0;
  uint8_t swap = 1;                 // screen X follows raw Y
  float ax = -0.967f, bx = 316.1f, ay = 1.065f, by = -17.9f;   // screen = a * raw + b (measured on Andy's V4 kit, 2026-11-27)
};

class MSTouch {
  TwoWire* _wire;
  uint8_t _addr;
  bool _ok;
  uint8_t _last[8];
  MSTouchCal _cal;
public:
  MSTouch() : _wire(&Wire1), _addr(0), _ok(false) { memset(_last, 0, sizeof(_last)); }

  bool begin();
  bool isOk() const { return _ok; }
  uint8_t address() const { return _addr; }

  bool readRaw(int& nx, int& ny);        // controller coordinates while a finger is down
  bool read(int& x, int& y);             // calibrated base-frame screen pixels (0..319, 0..239)

  const uint8_t* lastRaw() const { return _last; }
  int scanBus(uint8_t* found, int max);

  const MSTouchCal& cal() const { return _cal; }
  void setCal(const MSTouchCal& c) { _cal = c; }
  bool loadCal();
  void saveCal();
  // fit from three taps at known base-frame targets (t[i] = screen x,y; r[i] = raw x,y)
  bool solveCal(const int t[3][2], const int r[3][2]);
};
