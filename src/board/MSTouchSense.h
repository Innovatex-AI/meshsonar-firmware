// V4-R8 + Expansion Kit V2 only, for the touch test: what the touch controller's 12 sensors feel at a press, and the
// settings it runs with.
//
// Why: the places it reports are up to 50 pixels off near the top, differently from cross to cross, and no correction of
// the reported place takes that out (MSTouchEdge.h). The place is worked out inside the controller from 12 sensors and 204
// bytes of settings. A tester's photo of 2026-12-28 showed panel type 12.10 with settings version 3; Heltec has published
// versions 4 and 5 for it, not 3. With the sensors at known places and the settings, the error can be worked out exactly.
// (2.4.25 took a new zero point instead: the old one was 12 off, far below the 100 that would matter. That is gone again.)
//
// The controller is only read. In its open state it gives its memory instead of touch reports; one short write closes it.
// One step per sample, never waiting, and only while the test asks.
#pragma once
#include <Arduino.h>
#include <Wire.h>

class MSTouchSense {
public:
  static const int SENSORS = 12, SETTINGS = 204;
  static const int HELD = 5;                       // reports of one press before the sensors are read: the finger has settled
  struct Press { int16_t v[SENSORS]; int16_t rx, ry; bool ok; };   // rx, ry: the place the controller gave for it

  void settings() { _want = 1; _tries = 0; _got = false; _fresh = false; go(ENTER, 0); _say = true; }
  void press() { _want = 2; _got = false; _fresh = false; _step = ARMED; }
  void off() { if (_step == ARMED || _step == IDLE) _step = IDLE; else _want = 0; }
  bool got() const { return _got; }                // what was asked for is there (or cannot be had: ok() / Press.ok)
  bool ok() const { return _have; }                // settings() and version() hold the controller's
  bool lost() const { return _lost; }              // did not go back to touch reports: needs a reset
  void restart() { _lost = false; if (_step != ARMED) _step = IDLE; }
  const uint8_t* bytes() const { return _set; }
  uint16_t version() const { return _ver; }
  const Press& last() const { return _p; }

  // reports: how many this press has had so far, 0 = no finger. True: the controller is busy with this, read no touch now.
  bool step(TwoWire& w, uint8_t addr, uint32_t now, int reports, int rx, int ry) {
    if (_step == IDLE) return false;
    if (_step == ARMED) {
      if (!reports) _fresh = true;                 // the finger of the cross before has to leave first
      if (!_fresh || reports < HELD) return false;
      _p.rx = rx; _p.ry = ry; _p.ok = false; _tries = 0; go(ENTER, now); _say = true;
    }
    if (_say) { _say = false; _at = now; say(w, addr); return true; }
    if (now - _at < 20) return true;
    _at = now;
    switch (_step) {
      case ENTER:
        if (is_open(w, addr)) { _step = FIRST; return true; }
        if (++_tries < 4) { say(w, addr); return true; }
        leave(w, addr);                            // no way in: the test goes on without
        return true;
      case FIRST:
        if (_want == 1) {
          uint8_t b[2]; _have = get(w, addr, 0x8004, b, 2); _ver = b[0] | b[1] << 8;
          for (int i = 0; i < SETTINGS && _have; i += 32) _have = get(w, addr, 0x9E00 + i, _set + i, SETTINGS - i < 32 ? SETTINGS - i : 32);
          uint16_t sum = 0;
          for (int i = 0; i < SETTINGS; i += 2) sum += _set[i] | _set[i + 1] << 8;
          if (sum) _have = false;                  // the last two bytes make the sum 0
          leave(w, addr); return true;
        }
        if (!feel(w, addr, _a)) { leave(w, addr); return true; }
        _step = SECOND;
        return true;
      case SECOND: {
        int16_t b[SENSORS]; int32_t one = 0, two = 0;
        if (feel(w, addr, b)) {
          for (int i = 0; i < SENSORS; i++) { one += abs(_a[i]); two += abs(b[i]); _p.v[i] = ((int32_t)_a[i] + b[i]) / 2; }
          _p.ok = two > one / 2;                   // lifted in between: this press does not count
        }
        leave(w, addr); return true;
      }
      default:                                     // LEAVE
        if (is_open(w, addr)) {
          if (++_tries < 6) { close(w, addr); return true; }
          _lost = true;
        }
        _step = IDLE; _got = _want != 0;
        return false;
    }
  }

private:
  enum Step : uint8_t { IDLE, ARMED, ENTER, FIRST, SECOND, LEAVE };
  volatile Step _step = IDLE; volatile bool _got = false; bool _have = false, _lost = false, _say = false, _fresh = false;
  uint8_t _want = 0, _tries = 0, _set[SETTINGS] = { 0 }; uint16_t _ver = 0; uint32_t _at = 0;
  int16_t _a[SENSORS]; Press _p = {};

  void go(Step s, uint32_t now) { _step = s; _at = now; }
  void leave(TwoWire& w, uint8_t addr) { _tries = 0; _step = LEAVE; close(w, addr); }
  static void say(TwoWire& w, uint8_t addr) {   // open: a name, its complement, ..., 0x35 = act on it, and a last byte that makes the sum 0
    static const uint8_t M[8] = { 0x42, 0xBD, 0x28, 0x35, 0xC1, 0x00, 0x35, 0xAE };
    w.beginTransmission(addr); for (uint8_t b : M) w.write(b); w.endTransmission();
  }
  static void close(TwoWire& w, uint8_t addr) { w.beginTransmission(addr); w.write((uint8_t)0x00); w.write((uint8_t)0x03); w.write((uint8_t)0x05); w.endTransmission(); }
  static bool get(TwoWire& w, uint8_t addr, uint16_t at, uint8_t* to, int n) {
    w.beginTransmission(addr);
    w.write((uint8_t)(at >> 8)); w.write((uint8_t)at);
    if (w.endTransmission() != 0) return false;
    if (w.requestFrom((int)addr, n) != n) return false;
    for (int i = 0; i < n; i++) to[i] = w.read();
    return true;
  }
  static bool feel(TwoWire& w, uint8_t addr, int16_t* v) {   // each sensor's distance from its zero point
    uint8_t b[2 * SENSORS];
    if (!get(w, addr, 0x91D8, b, sizeof(b))) return false;
    for (int i = 0; i < SENSORS; i++) v[i] = (int16_t)(b[2 * i] | b[2 * i + 1] << 8);
    return true;
  }
  static bool is_open(TwoWire& w, uint8_t addr) {   // in this state the controller gives its own address and a 1
    uint8_t b[3];
    return get(w, addr, 0x0001, b, 3) && b[0] == (uint8_t)(addr << 1) && b[2] == 0x01;
  }
};

// The touch test's result as bytes, for the two square codes on its last pages. Nothing in it but touch data.
// "MT" 1, firmware x.y.z, rotation, number of presses, controller version (2, low first), settings (204), then 23 bytes a
// press, high bit first: x 9, y 9 (where it landed on the turned screen), rx 9, ry 9 (the place the controller gave), read 1,
// 3 empty, and the 12 sensors / 4 with sign, 12 bits each. Last a CRC-16 (CCITT, high first). tools/touchcode.py reads it.
struct MSTouchCode {
  static const int HEAD = 10 + MSTouchSense::SETTINGS, EACH = 23, MAX = HEAD + 19 * EACH + 2;
  uint8_t b[MAX]; int n = 0;
  uint32_t acc = 0; int left = 0;
  void byte(uint8_t v) { if (n < MAX) b[n++] = v; }
  void bits(uint32_t v, int k) { for (int i = k - 1; i >= 0; i--) { acc = acc << 1 | (v >> i & 1); if (++left == 8) { byte(acc); acc = 0; left = 0; } } }
  void start(int a, int bb, int c, int rot, int presses, uint16_t ver, const uint8_t* set) {
    n = 0; acc = 0; left = 0;
    byte('M'); byte('T'); byte(1); byte(a); byte(bb); byte(c); byte(rot); byte(presses); byte(ver & 255); byte(ver >> 8);
    for (int i = 0; i < MSTouchSense::SETTINGS; i++) byte(set[i]);
  }
  static uint32_t cut(int v, int hi) { return v < 0 ? 0 : v > hi ? hi : v; }
  void press(int x, int y, const MSTouchSense::Press& p) {
    bits(cut(x, 511), 9); bits(cut(y, 511), 9); bits(cut(p.rx, 511), 9); bits(cut(p.ry, 511), 9); bits(p.ok, 1); bits(0, 3);
    for (int i = 0; i < MSTouchSense::SENSORS; i++) { int v = p.v[i] / 4; if (v < -2048) v = -2048; if (v > 2047) v = 2047; bits((uint32_t)v & 0xFFF, 12); }
  }
  static uint16_t crc(const uint8_t* d, int k) {
    uint16_t c = 0xFFFF;
    while (k--) { c ^= (uint16_t)(*d++ << 8); for (int i = 0; i < 8; i++) c = c & 0x8000 ? c << 1 ^ 0x1021 : c << 1; }
    return c;
  }
  void finish() { uint16_t c = crc(b, n); byte(c >> 8); byte(c & 255); }
  static const int PART = 3 + (MAX + 1) / 2;   // shown as two square codes: "MT", 0x21 or 0x22, half of the bytes
  int part(int page, uint8_t* out) const {
    const int half = (n + 1) / 2, from = page ? half : 0, k = page ? n - half : half;
    out[0] = 'M'; out[1] = 'T'; out[2] = 0x21 + page; memcpy(out + 3, b + from, k);
    return k + 3;
  }
};
