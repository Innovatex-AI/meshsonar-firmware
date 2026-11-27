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

// Kit V2 (V4-R8): the touch controller is on the board I2C bus (SDA 17, SCL 18) with the sensors, and its reset line is
// the display's reset (GPIO 21), which the display driver already pulsed: no second reset here, and the shared Wire bus.
bool MSTouch::begin() {
#if PIN_TOUCH_INT >= 0
  pinMode(PIN_TOUCH_INT, INPUT_PULLUP);
#endif
#ifndef MS_TOUCH_SHARES_LCD_RESET
  pinMode(PIN_TOUCH_RST, OUTPUT);
  digitalWrite(PIN_TOUCH_RST, LOW);
  delay(10);
  digitalWrite(PIN_TOUCH_RST, HIGH);
#endif
  delay(60);
#ifdef MS_TOUCH_ON_BOARD_I2C
  _wire = &Wire;
  _wire->begin(PIN_TOUCH_SDA, PIN_TOUCH_SCL);   // already started by the sensor code: kept as it is
#else
  _wire->begin(PIN_TOUCH_SDA, PIN_TOUCH_SCL, 400000);
#endif

  uint8_t found[16];
  int n = scanBus(found, 16);
  for (uint8_t cand : CANDIDATE_ADDRS)
    for (int i = 0; i < n; i++)
      if (found[i] == cand) { _addr = cand; _ok = true; }
#ifndef MS_TOUCH_ON_BOARD_I2C
  if (!_ok && n > 0) { _addr = found[0]; _ok = true; }   // own bus: whatever answers is the touch controller
#endif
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

void MSTouch::map(float rx, float ry, int& x, int& y) const {
  float sx = _cal.a * rx + _cal.b * ry + _cal.c;
  float sy = _cal.d * rx + _cal.e * ry + _cal.f;
  x = constrain((int)lroundf(sx), 0, 319);
  y = constrain((int)lroundf(sy), 0, 239);
}

bool MSTouch::read(int& x, int& y) {
  int nx, ny;
  if (!readRaw(nx, ny)) { _was_down = false; _down_reads = 0; return false; }
  int mx, my;
  map(nx, ny, mx, my);
  if (!_was_down) {
    _fx = mx; _fy = my; _ox = mx; _oy = my; _was_down = true; _down_reads = 1;
  } else {
    // low-pass, then a 4 px dead zone: small wobbles (especially as the finger lifts) do not move the point
    _fx = _fx * 0.6f + mx * 0.4f;
    _fy = _fy * 0.6f + my * 0.4f;
    if (_down_reads < 255) _down_reads++;
    if (fabsf(_fx - _ox) > 4 || fabsf(_fy - _oy) > 4) { _ox = (int)lroundf(_fx); _oy = (int)lroundf(_fy); }
  }
  x = _ox; y = _oy;
  return true;
}

bool MSTouch::solveCal(const int t[][2], const float r[][2], int n) {
  // normal equations for [rx ry 1] * coeffs = target, solved for X and Y separately
  double M[3][3] = {{0}}, BX[3] = {0}, BY[3] = {0};
  for (int i = 0; i < n; i++) {
    double v[3] = { r[i][0], r[i][1], 1.0 };
    for (int a = 0; a < 3; a++) {
      for (int b = 0; b < 3; b++) M[a][b] += v[a] * v[b];
      BX[a] += v[a] * t[i][0];
      BY[a] += v[a] * t[i][1];
    }
  }
  auto solve = [&](double B[3], double out[3]) -> bool {
    double A[3][4];
    for (int i = 0; i < 3; i++) { for (int j = 0; j < 3; j++) A[i][j] = M[i][j]; A[i][3] = B[i]; }
    for (int c = 0; c < 3; c++) {
      int piv = c;
      for (int k = c + 1; k < 3; k++) if (fabs(A[k][c]) > fabs(A[piv][c])) piv = k;
      if (fabs(A[piv][c]) < 1e-9) return false;
      for (int j = 0; j < 4; j++) { double tmp = A[c][j]; A[c][j] = A[piv][j]; A[piv][j] = tmp; }
      for (int k = 0; k < 3; k++) if (k != c) { double f = A[k][c] / A[c][c]; for (int j = c; j < 4; j++) A[k][j] -= f * A[c][j]; }
    }
    for (int i = 0; i < 3; i++) out[i] = A[i][3] / A[i][i];
    return true;
  };
  double cx[3], cy[3];
  if (!solve(BX, cx) || !solve(BY, cy)) return false;
  MSTouchCal c;
  c.valid = 2;
  c.a = cx[0]; c.b = cx[1]; c.c = cx[2];
  c.d = cy[0]; c.e = cy[1]; c.f = cy[2];
  _cal = c;
  return true;
}

bool MSTouch::loadCal() {
  Preferences p;
  if (!p.begin("msui", true)) return false;
  MSTouchCal c;
  size_t n = p.getBytes("tcal2", &c, sizeof(c));
  p.end();
  if (n == sizeof(c) && c.valid == 2) { _cal = c; return true; }
  return false;
}

void MSTouch::saveCal() {
  Preferences p;
  if (!p.begin("msui", false)) return;
  p.putBytes("tcal2", &_cal, sizeof(_cal));
  p.end();
}
