#include "MSTouch.h"
#include <Preferences.h>
#ifdef MS_TOUCH_ON_BOARD_I2C
#include "MSTouchEdge.h"
#endif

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
// Re-baseline the controller after a stuck contact. With its own reset pin it is pulsed here; on Kit V2 the reset is
// the display's, so the caller re-initialises the display first and then calls this with pulse = false.
void MSTouch::reset(bool pulse) {
  if (_mx) xSemaphoreTake(_mx, portMAX_DELAY);
#ifndef MS_TOUCH_SHARES_LCD_RESET
  if (pulse) { digitalWrite(PIN_TOUCH_RST, LOW); delay(20); digitalWrite(PIN_TOUCH_RST, HIGH); }
#else
  (void)pulse;
#endif
  delay(60);
  _stuck = false; _was_down = false; _down_reads = 0; _bad_run = 0; _last_contact = 0; _sx = _sy = -100;
  _anchor_reads = _anchor_hits = 0;
#ifdef MS_TOUCH_ON_BOARD_I2C
  _hold.end();
  setup();
#endif
  if (_mx) xSemaphoreGive(_mx);
}

#ifdef MS_TOUCH_ON_BOARD_I2C
// The one setup write public drivers for this chip family send (LovyanGFX Touch_CHSC6540, M5Stack's M5Tough: 0x5A to
// 0x5A). It is kept in the chip's memory only, so it goes out again after every reset.
void MSTouch::setup() {
  _setup_ok = false;
  if (!_ok || !(_mode & SETUP)) return;
  for (int i = 0; i < 3 && !_setup_ok; i++) {
    if (i) delay(5);
    _wire->beginTransmission(_addr);
    _wire->write((uint8_t)0x5A); _wire->write((uint8_t)0x5A);
    _setup_ok = _wire->endTransmission() == 0;
  }
}

void MSTouch::setMode(uint8_t m, bool save) {
  _mode = m & (SETUP | PLAIN);
  if (!save) return;
  Preferences p;
  if (!p.begin("msui", false)) return;
  p.putUChar("tmode", _mode);
  p.end();
}

bool MSTouch::wr16(uint16_t reg, const uint8_t* d, int n) {
  _wire->beginTransmission(_addr);
  _wire->write((uint8_t)(reg >> 8)); _wire->write((uint8_t)reg);
  for (int i = 0; i < n; i++) _wire->write(d[i]);
  return _wire->endTransmission() == 0;
}
bool MSTouch::rd16(uint16_t reg, uint8_t* d, int n) {
  _wire->beginTransmission(_addr);
  _wire->write((uint8_t)(reg >> 8)); _wire->write((uint8_t)reg);
  if (_wire->endTransmission(false) != 0 || _wire->requestFrom((int)_addr, n) != n) return false;
  for (int i = 0; i < n; i++) d[i] = _wire->read();
  return true;
}

// Which program and settings the controller runs, to tell whether Heltec's newer ones are on it. Its memory can be read
// in its maintenance mode only; Heltec's own library goes in and out of that mode at every start to read the same.
// Nothing is stored in the chip. The caller resets the controller afterwards, so it is back to normal in any case.
MSTouch::Chip MSTouch::readChip() {
  Chip c = {};
  if (!_ok) return c;
  if (_mx) xSemaphoreTake(_mx, portMAX_DELAY);
  static const uint8_t ENTER[] = { 0x28, 0x35, 0xC1, 0x00, 0x35, 0xAE }, LEAVE = 0x05;
  uint8_t m[3]; bool in = false;
  for (int i = 0; i < 3 && !in; i++) {
    if (!wr16(0x42BD, ENTER, sizeof(ENTER))) continue;
    delay(30);
    in = rd16(0x0001, m, 3) && m[0] == (_addr << 1) && m[2] == 0x01;
  }
  uint8_t h[12], g[204];
  if (in && rd16(0x8000, h, 12) && h[0] == 0x08 && h[1] == 0x80 && h[2] == 0x36 && h[3] == 0x35) {
    c.boot = h[4] | h[5] << 8;
    bool all = true;
    for (int o = 0; o < 204 && all; o += 32) all = rd16(0x9E00 + o, g + o, 204 - o < 32 ? 204 - o : 32);
    uint16_t sum = 0;
    for (int i = 0; all && i < 204; i += 2) sum += g[i] | g[i + 1] << 8;
    if (all && sum == 0 && g[106] == (_addr << 1)) {
      uint32_t id = (uint32_t)g[0] | (uint32_t)g[1] << 8 | (uint32_t)g[2] << 16 | (uint32_t)(g[3] & 3) << 24;
      c.cfg = g[3] >> 2;
      c.vendor = ((id >> 9) & 0x7F) | ((id >> 22) & 3) << 7;
      c.project = (id & 0x1FF) | ((id >> 20) & 3) << 9;
      c.ok = true;
    }
  }
  wr16(0x0003, &LEAVE, 1);
  delay(30);
  if (_mx) xSemaphoreGive(_mx);
  return c;
}
#endif

static volatile uint32_t s_irq = 0;
static void IRAM_ATTR touch_isr() { s_irq++; }
uint32_t MSTouch::irqCount() { return s_irq; }

bool MSTouch::begin() {
#if PIN_TOUCH_INT >= 0
  pinMode(PIN_TOUCH_INT, INPUT_PULLUP);
  static bool isr = false;
  if (!isr) { attachInterrupt(digitalPinToInterrupt(PIN_TOUCH_INT), touch_isr, FALLING); isr = true; }
#endif
  if (!_mx) _mx = xSemaphoreCreateMutex();
#ifndef MS_TOUCH_SHARES_LCD_RESET
  // Heltec's chsc6x library (Meshtastic): reset high, start I2C, 60 ms, then reset low 20 ms, high, 30 ms
  pinMode(PIN_TOUCH_RST, OUTPUT);
  digitalWrite(PIN_TOUCH_RST, LOW);
  delay(20);
  digitalWrite(PIN_TOUCH_RST, HIGH);
#endif
  delay(60);
#ifdef MS_TOUCH_ON_BOARD_I2C
  _wire = &Wire;
  _wire->begin(PIN_TOUCH_SDA, PIN_TOUCH_SCL);   // already started by the sensor code
  _wire->setClock(400000);                       // Heltec's chsc6x library (used by Meshtastic) runs the chip at 400 kHz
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
#ifdef MS_TOUCH_ON_BOARD_I2C
  { Preferences p; if (p.begin("msui", true)) { _mode = p.getUChar("tmode", 0) & (SETUP | PLAIN); p.end(); } }
  setup();
#endif
  return _ok;
}

// One frame from the controller: up to 2 points. Layout (Kit V2 CHSC6x, read from the part): [2] point count;
// point 1 at [3..6] = event<<6 | x hi, x lo, id<<4 | y hi, y lo; [7] checksum of [0..6]; point 2 at [9..12], same layout.
int MSTouch::readFrame(int pts[2][2], int ids[2]) {
  if (!_ok) return -1;
  // Always the full 16-byte frame from register 0, as Heltec's chsc6x library does. MeshSonar read 8 and later 13
  // bytes: on Greg's V4-R8 that gave stale and sliding points and ghosting after lift, while Meshtastic (16 bytes,
  // 400 kHz) on the same radio was good (Andy, 2026-11-28).
  uint8_t buf[16]; memset(buf, 0xFF, sizeof(buf));
  _frame_bad = true;
  _wire->beginTransmission(_addr);
  _wire->write((uint8_t)0x00);
  if (_wire->endTransmission(false) != 0) return -1;
  int got = _wire->requestFrom((int)_addr, 16);
  for (int i = 0; i < got && i < 16; i++) buf[i] = _wire->read();
  memcpy(_last, buf, sizeof(_last));
  if (got < 8) return -1;
  // Once a frame with a matching checksum has been seen, every frame must match: torn reads ("01 80 FF FF FF FF")
  // otherwise put the point at raw y=4095.
  uint8_t sum = 0;
  for (int i = 0; i < 7; i++) sum += buf[i];
  bool ck = sum == buf[7];
#ifdef MS_TOUCH_ON_BOARD_I2C
  // Kit V2 (V4-R8): its controller sends the checksum; enforce it after 4 matching touch reports in a row. The V4 kit's
  // controller puts something else in byte 7 (Andy's V4, 2026-11-29): there one chance match (1 in 256) used to turn
  // checking on and every later touch was dropped, so the screen stopped answering to touch.
  if (buf[2] & 0x07) { if (ck) { if (_ck_run < 4) _ck_run++; if (_ck_run >= 4) _ck_seen = true; } else if (!_ck_seen) _ck_run = 0; }
  if (_ck_seen && !ck) return -1;
#else
  (void)ck;
#endif
  if (buf[2] == 0xFF) return -1;                                                     // bus read error
  int points = buf[2] & 0x07;
  if (points > 2) return -1;
#ifdef MS_TOUCH_ON_BOARD_I2C
  if (!ck)   // a frame with a right checksum is whole: 255 is then a real place, one row of the screen that did not answer
#endif
  for (int i = 3; i <= 6 && points; i++) if (buf[i] == 0xFF) return -1;             // torn read
  _frame_bad = false;
  if (points == 0) return 0;
  // event in the top 2 bits: 0 = down, 2 = contact, 1 = lift. A lift report still counts as a point, with the last
  // position: taking it as a touch made the pointer follow on after the finger was gone (Andy, 2026-11-28).
  int n = 0;
  if ((buf[3] >> 6) != 1 && (buf[3] & 0xC0) != 0xC0) { pts[n][0] = ((buf[3] & 0x0F) << 8) | buf[4]; pts[n][1] = ((buf[5] & 0x0F) << 8) | buf[6]; ids[n] = buf[5] >> 4; n++; }
  if (points == 2 && got >= 16 && buf[9] != 0xFF && buf[10] != 0xFF && buf[11] != 0xFF && buf[12] != 0xFF && (buf[9] >> 6) != 1 && (buf[9] & 0xC0) != 0xC0) {
    pts[n][0] = ((buf[9] & 0x0F) << 8) | buf[10];
    pts[n][1] = ((buf[11] & 0x0F) << 8) | buf[12];
    ids[n] = buf[11] >> 4;
    n++;
  }
  return n;
}

// The finger, with a phantom contact taken out. A screen protector (Greg's V4-R8, 2026-11-28) makes the controller
// report a contact near one edge for hours, always as point 1, wandering about +-20 raw units and blinking "lifted"
// every few seconds; a real finger then arrives as point 2. Point 1 is tracked: once it has stayed near one spot
// (STUCK_TOL) for STUCK_MS, with gaps under 2 s, it is a stuck contact, and contacts there are dropped (MSUI also
// resets the controller: touch_watch). Before that, with two points the one away from the long-held spot wins.
bool MSTouch::readRaw(int& nx, int& ny) {
  int pts[2][2], ids[2] = { 0, 0 };
  if (_anchor_reads < 60000) _anchor_reads++;
  int n = readFrame(pts, ids);
  if (n <= 0) return false;
  uint32_t now = millis();
  auto near_anchor = [&](int i) { return abs(pts[i][0] - _sx) <= STUCK_TOL && abs(pts[i][1] - _sy) <= STUCK_TOL; };
  bool same = near_anchor(0) && now - _last_contact < 2000;
  _last_contact = now;
  // Stuck only if the contact was there in at least 80 % of the reads since it settled. Before 2026-12-05 any contact
  // near one spot for 8 s counted, so tapping the same key or button again and again (backspace, a list arrow, "+")
  // for 8 s was taken for a phantom: those taps were dropped and the controller reset (Andy's V4, "flaky touch").
  // A phantom (Greg's protector) sits there all the time with short blinks; taps are down well under half the time.
  if (!same) { _sx = pts[0][0]; _sy = pts[0][1]; _still_since = now; _anchor_reads = 1; _anchor_hits = 1; if (_stuck) _stuck = false; }
  else {
    if (_anchor_hits < 60000) _anchor_hits++;
    if (!_stuck && now - _still_since > STUCK_MS && (uint32_t)_anchor_hits * 10 >= (uint32_t)_anchor_reads * 8) { _stuck = true; _stuck_events++; }
  }
  int pick = 0;
  if (n == 2 && same && now - _still_since > 300 && !near_anchor(1)) pick = 1;   // point 1 has been sitting there
  if (_stuck) {
    pick = -1;
    for (int i = 0; i < n; i++) if (!near_anchor(i)) { pick = i; break; }
    if (pick < 0 && n == 2) pick = 1;   // a finger right next to the stuck contact still comes as point 2
    if (pick < 0) return false;         // only the stuck contact: no finger
  }
  nx = pts[pick][0]; ny = pts[pick][1];
#ifdef MS_TOUCH_ON_BOARD_I2C
  _raw_id = ids[pick];
#endif
  return true;
}

// Fixed mapping, no user calibration (Andy, 2026-11-28: "your calibration don't work"). The controller reports in the
// panel's own portrait pixels (x 0..239, y 0..319). The V4's panel is aligned; the V4-R8's is off near its edges, and
// MSTouchEdge.h takes that out, the same for every radio. Our base frame is the panel at rotation 3 (landscape 320x240): x = 319 - y, y = x.
void MSTouch::map(float rx, float ry, int& x, int& y) const {
  float sx = 319.0f - ry;
  float sy = rx;
#ifdef MS_TOUCH_ON_BOARD_I2C
  float ex = rx, ey = ry; if (!(_mode & PLAIN)) MSTouchEdge::fix(rx, ry, ex, ey);   // Kit V2: the panel's own error near the edges
  sx = 319.0f - ey; sy = ex;
  if (_fix_on) { sx = _fix[0] * rx + _fix[1] * ry + _fix[2]; sy = _fix[3] * rx + _fix[4] * ry + _fix[5]; }
#endif
  x = constrain((int)lroundf(sx), 0, 319);
  y = constrain((int)lroundf(sy), 0, 239);
}

// Reading the controller as Meshtastic does on the same radios (device-ui LGFXDriver + Heltec's chsc6x library,
// which Andy found good on Greg's V4-R8, 2026-11-28): every report is used as it comes, a report every 20 ms, no
// smoothing, no dead zone, no delay. MeshSonar's earlier low-pass filter, dead zone, lift delay and jump hold made the
// point trail behind the finger and keep moving after a lift; they are gone. The only additions kept are the
// stuck-contact recovery (a screen protector, see readRaw), on Kit V2 the press that stays where it landed
// (MSTouchHold.h), and these sensitivity steps:
//                              Low   Medium  High
//   reports to make a press     2      1      1
//   broken reports bridged      1      1      0
//   no new press after a lift  80 ms   0      0
static const uint8_t SENS_IN[3] = { 2, 1, 1 };
#ifdef MS_TOUCH_ON_BOARD_I2C
static const uint8_t SENS_BRIDGE[3] = { 2, 2, 1 };   // Kit V2: only its controller sends a checksum, so only here are torn reports found and dropped
#else
static const uint8_t SENS_BRIDGE[3] = { 1, 1, 0 };
#endif
static const uint16_t SENS_REPRESS[3] = { 80, 0, 0 };

bool MSTouch::read(int& x, int& y) {
  int nx, ny;
  uint8_t s = _sens > 2 ? 1 : _sens;
  if (!readRaw(nx, ny)) {
    if (_frame_bad && _was_down && _bad_run < SENS_BRIDGE[s]) { _bad_run++; x = _ox; y = _oy; return true; }   // a torn report is not a lift
    // one empty report is not a lift either: the panel drops a report now and then mid-press, which LVGL took as a
    // release and a new press (a tap became two, a scroll stuttered). Two empty reports in a row (20 ms at the 10 ms
    // sampling) end the press, as wadamesh does on the same panel.
    if (!_frame_bad && _was_down && _up_run < 1) { _up_run++; x = _ox; y = _oy; return true; }
    if (_was_down) _lift_ms = millis();
#ifdef MS_TOUCH_ON_BOARD_I2C
    _hold.end();
#endif
    _was_down = false; _bad_run = 0; _in_run = 0; _up_run = 0;
    if (_stuck && millis() - _last_contact > 2000) _stuck = false;   // gone for 2 s: no longer stuck
    return false;
  }
  _bad_run = 0; _up_run = 0;
#ifdef MS_TOUCH_ON_BOARD_I2C
  if (!_was_down && !_in_run) { _tap.fx = _tap.x0 = _tap.x1 = nx; _tap.fy = _tap.y0 = _tap.y1 = ny; _tap.reports = 0; _tap.sx = _tap.sy = _tap.held = 0; }
  if (_tap.reports >= 3 && _tap.held < 20) { _tap.sx += nx; _tap.sy += ny; _tap.held++; }
  _tap.lx = nx; _tap.ly = ny; if (_tap.reports < 60000) _tap.reports++;
  if (nx < _tap.x0) _tap.x0 = nx; if (nx > _tap.x1) _tap.x1 = nx; if (ny < _tap.y0) _tap.y0 = ny; if (ny > _tap.y1) _tap.y1 = ny;
  _hold.report(nx, ny, _raw_id);   // Kit V2: the press stays where the finger landed (MSTouchHold.h)
#endif
  if (!_was_down) {
    if (millis() - _lift_ms < SENS_REPRESS[s]) return false;           // bounce right after a lift
    if (++_in_run < SENS_IN[s]) return false;                           // not enough reports yet for a press
  }
  map(nx, ny, _ox, _oy);
  _was_down = true;
  x = _ox; y = _oy;
  return true;
}

void MSTouch::setSensitivity(uint8_t s) {
  _sens = s > 2 ? 1 : s;
  Preferences p;
  if (!p.begin("msui", false)) return;
  p.putUChar("tsens", _sens);
  p.end();
}

// Least squares with up to 6 basis terms [rx, ry, 1, u*v, u*u, v*v] (u = rx/100, v = ry/100), Gaussian elimination
// with partial pivoting; X and Y solved separately. Fewer than 6 points: affine only.
static bool lsq(const float r[][2], const int t[][2], int n, int m, int axis, double out[6]) {
  double M[6][7] = {{0}};
  for (int i = 0; i < n; i++) {
    double u = r[i][0] / 100.0, v = r[i][1] / 100.0;
    double bv[6] = { r[i][0], r[i][1], 1.0, u * v, u * u, v * v };
    for (int a = 0; a < m; a++) {
      for (int b = 0; b < m; b++) M[a][b] += bv[a] * bv[b];
      M[a][m] += bv[a] * t[i][axis];
    }
  }
  for (int c = 0; c < m; c++) {
    int piv = c;
    for (int k = c + 1; k < m; k++) if (fabs(M[k][c]) > fabs(M[piv][c])) piv = k;
    if (fabs(M[piv][c]) < 1e-9) return false;
    for (int j = 0; j <= m; j++) { double tmp = M[c][j]; M[c][j] = M[piv][j]; M[piv][j] = tmp; }
    for (int k = 0; k < m; k++) if (k != c) { double f = M[k][c] / M[c][c]; for (int j = c; j <= m; j++) M[k][j] -= f * M[c][j]; }
  }
  for (int i = 0; i < 6; i++) out[i] = i < m ? M[i][m] / M[i][i] : 0.0;
  return true;
}

bool MSTouch::solveCal(const int t[][2], const float r[][2], int n) {
  // Affine only. Quadratic terms were tried on Greg's 9-target data (2026-11-28) and predicted left-out targets worse
  // (13-17 px mean) than affine (10-11 px): the misses are fingertip scatter, not a bowed panel. map() keeps the terms.
  int m = 3;
  double cx[6], cy[6];
  if (!lsq(r, t, n, m, 0, cx) || !lsq(r, t, n, m, 1, cy)) return false;
  MSTouchCal c;
  c.valid = 3;
  c.a = cx[0]; c.b = cx[1]; c.c = cx[2]; c.g = cx[3]; c.h = cx[4]; c.i = cx[5];
  c.d = cy[0]; c.e = cy[1]; c.f = cy[2]; c.j = cy[3]; c.k = cy[4]; c.l = cy[5];
  _cal = c;
  return true;
}

struct MSTouchCalV2 { uint8_t valid; float a, b, c, d, e, f; };   // the "tcal2" record of 0.2.0

bool MSTouch::loadCal() {
  Preferences p;
  if (!p.begin("msui", true)) return false;
  _sens = p.getUChar("tsens", 1); if (_sens > 2) _sens = 1;
  MSTouchCal c;
  bool ok = false;
  if (p.getBytes("tcal3", &c, sizeof(c)) == sizeof(c) && c.valid == 3) { _cal = c; ok = true; }
  else {
    MSTouchCalV2 o;
    if (p.getBytes("tcal2", &o, sizeof(o)) == sizeof(o) && o.valid == 2) {
      MSTouchCal n; n.valid = 2; n.a = o.a; n.b = o.b; n.c = o.c; n.d = o.d; n.e = o.e; n.f = o.f;
      _cal = n; ok = true;
    }
  }
  p.end();
  return ok;
}

void MSTouch::saveCal() {
  Preferences p;
  if (!p.begin("msui", false)) return;
  p.putBytes("tcal3", &_cal, sizeof(_cal));
  p.end();
}

// ---- background sampling (see MSTouch.h)
void MSTouch::push(const Ev& e) {
  portENTER_CRITICAL(&_qmux);
  int n = (_qt - _qh + QN) % QN;
  int lastIdx = (_qt - 1 + QN) % QN;
  if (n >= 8 && e.down && _q[lastIdx].down && n > 1 && _q[(lastIdx - 1 + QN) % QN].down) {
    _q[lastIdx] = e; _st.coalesced++;          // a drag while the loop is late: keep only the newest point of the run
  } else {
    if (n == QN - 1) { _qh = (_qh + 1) % QN; _st.dropped++; n--; }   // full: the oldest goes
    _q[_qt] = e; _qt = (_qt + 1) % QN; n++;
    if ((uint32_t)n > _st.max_queued) _st.max_queued = n;
  }
  _st.events++;
  portEXIT_CRITICAL(&_qmux);
}

bool MSTouch::next(Ev& e, bool& more) {
  more = false;
  if (!_task) {   // no task (could not start): read now, as before
    int x = 0, y = 0;
    bool d = read(x, y);
    e.x = x; e.y = y; e.down = d;
    return true;
  }
  bool got = false;
  portENTER_CRITICAL(&_qmux);
  if (_qh != _qt) { e = _q[_qh]; _qh = (_qh + 1) % QN; got = true; more = _qh != _qt; }
  portEXIT_CRITICAL(&_qmux);
  return got;
}

void MSTouch::streamFrame() {
  static uint8_t prev[13]; static uint32_t reps = 0, prev_irq = 0;
  const uint8_t* r = _last;
  uint32_t irq = irqCount();
  if (memcmp(prev, r, 13) == 0 && irq == prev_irq) { reps++; return; }
  Serial.printf("TS %lu rep=%lu irq=%lu(+%lu) %02X %02X %02X %02X %02X %02X %02X %02X | %02X %02X %02X %02X\n",
                (unsigned long)millis(), (unsigned long)reps, (unsigned long)irq, (unsigned long)(irq - prev_irq),
                r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7], r[9], r[10], r[11], r[12]);
  memcpy(prev, r, 13); reps = 0; prev_irq = irq;
}

void MSTouch::taskFn(void* self) {
  MSTouch* t = (MSTouch*) self;
  TickType_t wake = xTaskGetTickCount();
  for (;;) {
    vTaskDelayUntil(&wake, pdMS_TO_TICKS(t->_period));
    uint32_t now = millis();
    if (t->_last_sample && now - t->_last_sample > t->_st.max_gap_ms) t->_st.max_gap_ms = now - t->_last_sample;
    t->_last_sample = now; t->_st.samples++;
    int x = t->_qlast.x, y = t->_qlast.y;
    xSemaphoreTake(t->_mx, portMAX_DELAY);
    bool down = t->read(x, y);
    xSemaphoreGive(t->_mx);
    if (t->_stream) t->streamFrame();
    if (!down) { x = t->_qlast.x; y = t->_qlast.y; }   // a lift keeps the last position, as LVGL expects
    if ((uint8_t)down != t->_qlast.down || (down && (x != t->_qlast.x || y != t->_qlast.y))) {
      Ev e = { (int16_t)x, (int16_t)y, (uint8_t)down };
      t->_qlast = e;
      t->push(e);
    }
  }
}

bool MSTouch::startTask(uint32_t period_ms) {
  if (_task || !_ok) return _task != nullptr;
  if (!_mx) _mx = xSemaphoreCreateMutex();
  _period = period_ms ? period_ms : 20;
  // core 1 with the UI, one step above the Arduino loop (priority 1): it runs on time even while the loop is busy
  if (xTaskCreatePinnedToCore(taskFn, "mstouch", 3072, this, 2, &_task, 1) != pdPASS) _task = nullptr;
  return _task != nullptr;
}
