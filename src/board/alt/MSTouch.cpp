// See MSTouch.h in this folder. The V4 and the V4-R8 compile this file to nothing.
#if defined(MS_TOUCH_GT911) || defined(MS_NO_TOUCH)
#include "MSTouch.h"
#include <Preferences.h>
#include <Wire.h>
#ifdef MS_BOARD_TDECK
#include "../MSKeysTDeck.h"
#endif

bool MSTouch::begin() {
  Preferences p;
  if (p.begin("msui", true)) { _sens = p.getUChar("tsens", 1); if (_sens > 2) _sens = 1; p.end(); }
#ifdef MS_TOUCH_GT911
  Wire.setClock(400000);
  probe();
#endif
#ifdef MS_BOARD_TDECK
  MSKeysTDeck::begin();
#endif
  return _ok;
}

void MSTouch::setSensitivity(uint8_t s) {
  _sens = s > 2 ? 1 : s;
  Preferences p;
  if (p.begin("msui", false)) { p.putUChar("tsens", _sens); p.end(); }
}

#ifdef MS_TOUCH_GT911
// GT911 registers: 0x8140 product id ("911"), 0x814E status (bit 7 = new report, low bits = fingers), 0x8150 first point
// (x low, x high, y low, y high). The status must be written back to 0 after each report. Its stored settings (0x8047 on)
// are never written: a wrong table there kills the touch for good.
static const uint16_t GT_ID = 0x8140, GT_STATUS = 0x814E, GT_POINT = 0x8150;

// The address depends on the level of the interrupt line at power-up, so it can be either one on the same radio.
bool MSTouch::probe() {
  static const uint8_t ADDRS[] = { 0x5D, 0x14 };
  _probe_ms = millis();
  for (uint8_t a : ADDRS) {
    _addr = a;
    uint8_t id[3] = { 0, 0, 0 };
    if (readReg(GT_ID, id, 3) && id[0] == '9') { _ok = true; _fails = 0; Serial.printf("TOUCH GT911 at 0x%02X\n", a); return true; }
  }
  _ok = false; _addr = 0;
  return false;
}

bool MSTouch::readReg(uint16_t reg, uint8_t* buf, uint8_t n) {
  Wire.beginTransmission(_addr);
  Wire.write((uint8_t)(reg >> 8)); Wire.write((uint8_t)reg);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom((int)_addr, (int)n) != n) return false;
  for (uint8_t i = 0; i < n; i++) buf[i] = Wire.read();
  return true;
}

void MSTouch::ack() {
  Wire.beginTransmission(_addr);
  Wire.write((uint8_t)(GT_STATUS >> 8)); Wire.write((uint8_t)GT_STATUS); Wire.write((uint8_t)0);
  Wire.endTransmission();
}

// One poll. The failsafes follow WadaMesh's T-Deck driver (GPL-3.0, (c) 2026 Kaj Schittecat and contributors), found on
// real radios: a lost lift is ended after 250 ms without a report, and one unchanging point for 10 s is a hung controller.
bool MSTouch::sample(uint32_t now, int& x, int& y) {
  if (!_ok) {   // slow to wake, or restarting: look again now and then
    if (now - _probe_ms < (_tries < 12 ? 500u : 10000u)) return false;
    if (_tries < 255) _tries++;
    if (!probe()) return false;
  }
  uint8_t st = 0;
  if (!readReg(GT_STATUS, &st, 1)) {
    if (++_fails >= 8) { _down = false; _ok = false; _tries = 0; _probe_ms = now; }
  } else {
    _fails = 0;
    if (st & 0x80) {
      _frame_ms = now;
      uint8_t p[8];
      if ((st & 0x0F) == 0) { _down = false; _stuck = false; _in_run = 0; _last[0] = st; }
      else if (readReg(GT_POINT, p, 8)) {
        _last[0] = st; memcpy(_last + 1, p, 8);
        int rx = p[0] | p[1] << 8, ry = p[2] | p[3] << 8;
        if (_stuck && (rx != _px || ry != _py)) _stuck = false;
        if (!_stuck && rx < 1024 && ry < 1024) {
          if (!_down) { if (++_in_run >= (_sens == 0 ? 2 : 1)) { _down = true; _press_ms = now; _px = rx; _py = ry; _moved = false; } }
          else if (rx != _px || ry != _py) _moved = true;
          _rx = rx; _ry = ry;
          _x = constrain(ry, 0, 319); _y = constrain(239 - rx, 0, 239);   // the chip reports upright, the screen lies on its side
          if (_down && !_moved && now - _press_ms > STUCK_MS) { _stuck = true; _down = false; _stuck_events++; }
        }
      }
      ack();
    } else if (_down && now - _frame_ms > 250) { _down = false; _in_run = 0; }
  }
  x = _x; y = _y;
  return _down;
}

void MSTouch::reset(bool) { _stuck = false; _down = false; _in_run = 0; if (_ok) ack(); }
#else
bool MSTouch::probe() { return false; }
bool MSTouch::sample(uint32_t, int&, int&) { return false; }
void MSTouch::reset(bool) { }
#endif

int MSTouch::scanBus(uint8_t* found, int max) {
  int n = 0;
  for (uint8_t a = 0x08; a < 0x78 && n < max; a++) { Wire.beginTransmission(a); if (Wire.endTransmission() == 0) found[n++] = a; }
  return n;
}

void MSTouch::push(const Ev& e) {
  portENTER_CRITICAL(&_mux);
  int n = (_qt - _qh + QN) % QN, last = (_qt - 1 + QN) % QN;
  if (n >= 8 && e.down && _q[last].down && _q[(last - 1 + QN) % QN].down) { _q[last] = e; _st.coalesced++; }   // a drag while the loop is late: the newest point is enough
  else {
    if (n == QN - 1) { _qh = (_qh + 1) % QN; _st.dropped++; n--; }
    _q[_qt] = e; _qt = (_qt + 1) % QN; n++;
    if ((uint32_t)n > _st.max_queued) _st.max_queued = n;
  }
  _st.events++;
  portEXIT_CRITICAL(&_mux);
}

bool MSTouch::next(Ev& e, bool& more) {
  more = false;
  bool got = false;
  portENTER_CRITICAL(&_mux);
  if (_qh != _qt) { e = _q[_qh]; _qh = (_qh + 1) % QN; got = true; more = _qh != _qt; }
  portEXIT_CRITICAL(&_mux);
  return got;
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
    bool down = t->sample(now, x, y);
#ifdef MS_BOARD_TDECK
    MSKeysTDeck::sample(now);
#endif
    if (!down) { x = t->_qlast.x; y = t->_qlast.y; }
    if ((uint8_t)down != t->_qlast.down || (down && (x != t->_qlast.x || y != t->_qlast.y))) {
      Ev e = { (int16_t)x, (int16_t)y, (uint8_t)down };
      t->_qlast = e;
      t->push(e);
      if (t->_stream) Serial.printf("TS %lu %s raw=%d,%d at=%d,%d\n", (unsigned long)now, down ? "down" : "up", t->_rx, t->_ry, x, y);
    }
  }
}

bool MSTouch::startTask(uint32_t period_ms) {
#ifdef MS_NO_TOUCH
  (void)period_ms;
  return false;
#else
  if (_task) return true;
  _period = period_ms ? period_ms : 15;
  if (xTaskCreatePinnedToCore(taskFn, "mstouch", 3072, this, 2, &_task, 1) != pdPASS) _task = nullptr;
  return _task != nullptr;
#endif
}
#endif
