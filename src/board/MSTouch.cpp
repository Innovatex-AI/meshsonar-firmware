#include "MSTouch.h"
#include <Preferences.h>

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
  for (uint8_t cand : CANDIDATE_ADDRS)
    for (int i = 0; i < n; i++)
      if (found[i] == cand) { _addr = cand; _ok = true; }
  if (!_ok && n > 0) { _addr = found[0]; _ok = true; }
  loadCal();
  return _ok;
}

bool MSTouch::readRaw(int& nx, int& ny) {
  if (!_ok) return false;
  uint8_t buf[8] = {0};
  _wire->beginTransmission(_addr);
  _wire->write((uint8_t)0x00);
  if (_wire->endTransmission(false) != 0) return false;
  int got = _wire->requestFrom((int)_addr, 8);
  for (int i = 0; i < got && i < 8; i++) buf[i] = _wire->read();
  memcpy(_last, buf, sizeof(_last));
  if (got < 7) return false;
  if (buf[2] == 0xFF || (buf[3] == 0xFF && buf[4] == 0xFF)) return false;   // bus read error
  int points = buf[2] & 0x07;
  if (points == 0 || points > 2) return false;
  nx = ((buf[3] & 0x0F) << 8) | buf[4];
  ny = ((buf[5] & 0x0F) << 8) | buf[6];
  return true;
}

bool MSTouch::read(int& x, int& y) {
  int nx, ny;
  if (!readRaw(nx, ny)) return false;
  float u = _cal.swap ? ny : nx;   // raw axis that drives screen X
  float v = _cal.swap ? nx : ny;   // raw axis that drives screen Y
  int sx = (int)(_cal.ax * u + _cal.bx + 0.5f);
  int sy = (int)(_cal.ay * v + _cal.by + 0.5f);
  x = constrain(sx, 0, 319);
  y = constrain(sy, 0, 239);
  return true;
}

bool MSTouch::solveCal(const int t[3][2], const int r[3][2]) {
  // t[0] and t[1] differ in screen X only; t[0] and t[2] differ in screen Y only
  int dnx = abs(r[1][0] - r[0][0]), dny = abs(r[1][1] - r[0][1]);
  MSTouchCal c;
  c.swap = dny > dnx ? 1 : 0;
  float u0 = c.swap ? r[0][1] : r[0][0], u1 = c.swap ? r[1][1] : r[1][0];
  float v0 = c.swap ? r[0][0] : r[0][1], v2 = c.swap ? r[2][0] : r[2][1];
  if (fabsf(u1 - u0) < 40 || fabsf(v2 - v0) < 40) return false;   // taps too close together: reject
  c.ax = (float)(t[1][0] - t[0][0]) / (u1 - u0);
  c.bx = t[0][0] - c.ax * u0;
  c.ay = (float)(t[2][1] - t[0][1]) / (v2 - v0);
  c.by = t[0][1] - c.ay * v0;
  c.valid = 1;
  _cal = c;
  return true;
}

bool MSTouch::loadCal() {
  Preferences p;
  if (!p.begin("msui", true)) return false;
  MSTouchCal c;
  size_t n = p.getBytes("tcal", &c, sizeof(c));
  p.end();
  if (n == sizeof(c) && c.valid) { _cal = c; return true; }
  return false;
}

void MSTouch::saveCal() {
  Preferences p;
  if (!p.begin("msui", false)) return;
  p.putBytes("tcal", &_cal, sizeof(_cal));
  p.end();
}
