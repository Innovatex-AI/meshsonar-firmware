#include "MSTouch.h"

#ifndef PIN_TOUCH_SDA
  #define PIN_TOUCH_SDA 47
  #define PIN_TOUCH_SCL 48
  #define PIN_TOUCH_INT 45
  #define PIN_TOUCH_RST 44
#endif

static const uint8_t CANDIDATE_ADDRS[] = { 0x2E, 0x38, 0x15, 0x5D, 0x14 };

int MSTouch::scanBus(uint8_t* found, int max) {
  int n = 0;
  for (uint8_t a = 0x08; a < 0x78 && n < max; a++) {
    _wire->beginTransmission(a);
    if (_wire->endTransmission() == 0) found[n++] = a;
  }
  return n;
}

bool MSTouch::begin() {
  pinMode(PIN_TOUCH_INT, INPUT_PULLUP);
  pinMode(PIN_TOUCH_RST, OUTPUT);
  digitalWrite(PIN_TOUCH_RST, LOW);
  delay(10);
  digitalWrite(PIN_TOUCH_RST, HIGH);
  delay(60);

  _wire->begin(PIN_TOUCH_SDA, PIN_TOUCH_SCL, 400000);

  uint8_t found[16];
  int n = scanBus(found, 16);
  for (uint8_t cand : CANDIDATE_ADDRS) {
    for (int i = 0; i < n; i++) {
      if (found[i] == cand) { _addr = cand; _ok = true; return true; }
    }
  }
  if (n > 0) { _addr = found[0]; _ok = true; }   // unknown address: try the first device on the touch bus
  return _ok;
}

bool MSTouch::read(int& x, int& y) {
  if (!_ok) return false;
  uint8_t buf[8] = {0};
  _wire->beginTransmission(_addr);
  _wire->write((uint8_t)0x00);
  if (_wire->endTransmission(false) != 0) return false;
  int got = _wire->requestFrom((int)_addr, 8);
  for (int i = 0; i < got && i < 8; i++) buf[i] = _wire->read();
  memcpy(_last, buf, sizeof(_last));
  if (got < 7) return false;

  // byte 2: number of points (low 3 bits); bytes 3-4 and 5-6: 12-bit X and Y of the first point
  // an all-0xFF frame is a bus read error, not a touch
  if (buf[2] == 0xFF || (buf[3] == 0xFF && buf[4] == 0xFF)) return false;
  int points = buf[2] & 0x07;
  if (points == 0 || points > 2) return false;
  int nx = ((buf[3] & 0x0F) << 8) | buf[4];
  int ny = ((buf[5] & 0x0F) << 8) | buf[6];
  if (nx >= _rawMaxX) nx = _rawMaxX - 1;
  if (ny >= _rawMaxY) ny = _rawMaxY - 1;

  int sx = nx, sy = ny;
  if (_swapXY) { sx = ny; sy = nx; }
  if (_flipX) sx = 319 - sx;
  if (_flipY) sy = 239 - sy;
  x = constrain(sx, 0, 319);
  y = constrain(sy, 0, 239);
  return true;
}
