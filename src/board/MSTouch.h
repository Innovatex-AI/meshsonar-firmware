// CHSC6x capacitive touch on the Heltec V4 Expansion Kit (Touch).
// Written for MeshSonar from the controller's register layout; reports in rotated screen coordinates.
#pragma once
#include <Arduino.h>
#include <Wire.h>

class MSTouch {
  TwoWire* _wire;
  uint8_t _addr;
  bool _ok;
  int _rawMaxX, _rawMaxY;
  int _rotation;
  bool _swapXY, _flipX, _flipY;
  uint8_t _last[8];
public:
  MSTouch() : _wire(&Wire1), _addr(0), _ok(false), _rawMaxX(240), _rawMaxY(320), _rotation(3),
              _swapXY(true), _flipX(false), _flipY(true) { memset(_last, 0, sizeof(_last)); }

  bool begin();
  bool isOk() const { return _ok; }
  uint8_t address() const { return _addr; }

  // true while a finger is down; x,y are screen pixels (0..319, 0..239)
  bool read(int& x, int& y);

  // last raw bytes, for the serial console's "touch raw" command
  const uint8_t* lastRaw() const { return _last; }
  void setMapping(bool swapXY, bool flipX, bool flipY) { _swapXY = swapXY; _flipX = flipX; _flipY = flipY; }
  void getMapping(bool& s, bool& fx, bool& fy) const { s = _swapXY; fx = _flipX; fy = _flipY; }
  int scanBus(uint8_t* found, int max);
};
