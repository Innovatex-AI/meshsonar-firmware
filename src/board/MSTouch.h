// CHSC6x capacitive touch on the Heltec V4 Expansion Kit (Touch).
// Reports in the base landscape frame (320x240, the panel at rotation 3); LVGL then applies any UI rotation.
// Mapping: full affine fit from a 5-point calibration (screen = A * [raw x, raw y, 1]), saved in NVS.
// Touches are smoothed and held steady for small movements, so a key does not slip to its neighbour on lift-off.
#pragma once
#include <Arduino.h>
#include <Wire.h>

struct MSTouchCal {
  uint8_t valid = 0;     // 2 = affine calibration
  // sx = a*rx + b*ry + c ; sy = d*rx + e*ry + f  (defaults measured on Andy's V4 kit, 2026-11-27)
  float a = 0.0f, b = -0.967f, c = 316.1f;
  float d = 1.065f, e = 0.0f, f = -17.9f;
};

class MSTouch {
  TwoWire* _wire;
  uint8_t _addr;
  bool _ok;
  uint8_t _last[8];
  MSTouchCal _cal;
  bool _was_down = false;
  float _fx = 0, _fy = 0;      // filtered position
  int _ox = 0, _oy = 0;        // reported position (held inside the dead zone)
  uint8_t _down_reads = 0;
public:
  MSTouch() : _wire(&Wire1), _addr(0), _ok(false) { memset(_last, 0, sizeof(_last)); }

  bool begin();
  bool isOk() const { return _ok; }
  uint8_t address() const { return _addr; }

  bool readRaw(int& nx, int& ny);        // controller coordinates while a finger is down
  bool read(int& x, int& y);             // calibrated, smoothed base-frame pixels (0..319, 0..239)
  void map(float rx, float ry, int& x, int& y) const;

  const uint8_t* lastRaw() const { return _last; }
  int scanBus(uint8_t* found, int max);

  const MSTouchCal& cal() const { return _cal; }
  bool loadCal();
  void saveCal();
  // least-squares affine fit from n taps: t = screen targets, r = averaged raw readings
  bool solveCal(const int t[][2], const float r[][2], int n);
};
