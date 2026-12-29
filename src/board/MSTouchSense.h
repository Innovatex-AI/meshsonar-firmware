// V4-R8 + Expansion Kit V2 only, for the touch test: what the touch controller's 12 sensors feel at a press, and the
// settings it runs with.
//
// Why: the places it reports are up to 50 pixels off near the top, differently from cross to cross, and no correction of
// the reported place takes that out (MSTouchEdge.h). The place is worked out inside the controller from 12 sensors and 204
// bytes of settings. A tester's photo of 2026-12-28 showed panel type 12.10 with settings version 3; Heltec has published
// versions 4 and 5 for it, not 3. With the sensors at known places and the settings, the error can be worked out exactly.
// 2.4.28: his controller runs program 0248. The place of the sensors in memory was known for 0224 only, and there his gave a constant 12.
// (2.4.25's "Zero 12" was that same 12, so it said nothing about the zero point.) So the whole working memory is read now, once with no
// finger there and once at each press, and find() looks for the 12 numbers side by side that are quiet without a finger and jump with it,
// each press at another place.
//
// The controller is only read. In its open state it gives its memory instead of touch reports; one short write closes it.
// One step per sample, never waiting, and only while the test asks.
#pragma once
#include <Arduino.h>
#include <Wire.h>

class MSTouchSense {
public:
  static const int SENSORS = 12, SETTINGS = 204, SEEN = 16;   // SEEN: the sensors and two numbers on each side
  static const int RAM = 0x9000, WORDS = 1792;     // the working memory, up to the settings
  static const int HELD = 5;                       // reports of one press before the sensors are read: the finger has settled
  struct Press { int16_t rx, ry; bool ok; };   // the place the controller gave; ok: the finger was still there after

  void room(int16_t* ram) { _ram = ram; if (!ram) _to = nullptr; }   // place for the memory with no finger, then of each press: WORDS numbers each
  void settings() { _want = 1; _tries = 0; _got = false; _fresh = false; _to = _ram; go(ENTER, 0); _say = true; }
  void press(int k) { _want = 2; _got = false; _fresh = false; _to = _ram ? _ram + (k + 1) * WORDS : nullptr; _step = ARMED; }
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
    if (_step == AFTER) {                          // touch reports again: is the finger still there?
      if (reports && reports < _seen + 2) return false;
      _p.ok = _whole && reports; _step = IDLE; _got = true;
      return false;
    }
    if (_say) { _say = false; _at = now; say(w, addr); return true; }
    if (_step == MEMORY) {                         // 384 bytes a sample, about 10 ms on the bus
      if (!_to) _whole = false;
      for (int i = 0; i < 12 && _whole && _pos < WORDS; i++, _pos += 16) {
        uint8_t b[32]; _whole = get(w, addr, RAM + 2 * _pos, b, sizeof(b));
        for (int k = 0; k < 16; k++) _to[_pos + k] = (int16_t)(b[2 * k] | b[2 * k + 1] << 8);
      }
      if (!_whole || _pos >= WORDS) leave(w, addr);
      return true;
    }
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
        }
        _pos = 0; _whole = _to != nullptr;
        if (_whole) _step = MEMORY; else leave(w, addr);
        return true;
      default:                                     // LEAVE
        if (is_open(w, addr)) {
          if (++_tries < 6) { close(w, addr); return true; }
          _lost = true;
        }
        if (_want == 2) { _seen = reports; _step = AFTER; return false; }
        _step = IDLE; _got = _want != 0;
        return false;
    }
  }

  // Where in the memory the 12 sensors are: ram holds the quiet memory, then one for each of n presses. -1: nowhere.
  // First where they are near 0 without a finger; then also where they are far from it, which is what a wrong zero point looks like.
  static int find(const int16_t* ram, int n) { const int k = find(ram, n, 300); return k >= 0 ? k : find(ram, n, 8000); }
  static int find(const int16_t* ram, int n, int still) {
    int best = -1, most = 0;
    for (int k = 2; k + SENSORS + 2 <= WORDS; k++) {
      bool quiet = true;
      for (int i = 0; i < SENSORS && quiet; i++) quiet = abs(ram[k + i]) < still;
      if (!quiet) continue;
      int hits = 0, sum = 0; uint32_t where = 0;
      for (int p = 1; p <= n; p++) {
        const int16_t* v = ram + p * WORDS + k; int top = 0, at = 0, all = 0;
        for (int i = 0; i < SENSORS; i++) { const int a = abs(v[i] - ram[k + i]); if (a > top) { top = a; at = i; } if (a > 600) all += a - 600; }   // up to 600: places on the panel
        if (top > 600) { hits++; where |= 1u << at; }
        sum += all < 6000 ? all : 6000;
      }
      const int places = __builtin_popcount(where);
      if (hits * 4 < n * 3 || places < 4) continue;
      if (places * 6000 + sum > most) { most = places * 6000 + sum; best = k; }
    }
    return best;
  }

private:
  enum Step : uint8_t { IDLE, ARMED, ENTER, FIRST, MEMORY, LEAVE, AFTER };
  volatile Step _step = IDLE; volatile bool _got = false; bool _have = false, _lost = false, _say = false, _fresh = false;
  uint8_t _want = 0, _tries = 0, _set[SETTINGS] = { 0 }; uint16_t _ver = 0; uint32_t _at = 0;
  int16_t *_ram = nullptr, *_to = nullptr; int _pos = 0, _seen = 0; bool _whole = false; Press _p = {};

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
  static bool is_open(TwoWire& w, uint8_t addr) {   // in this state the controller gives its own address and a 1
    uint8_t b[3];
    return get(w, addr, 0x0001, b, 3) && b[0] == (uint8_t)(addr << 1) && b[2] == 0x01;
  }
};

// The touch test's result as bytes, for the two square codes on its last pages. Nothing in it but touch data.
// "MT" 2, firmware x.y.z, rotation, number of presses, controller version (2, low first), settings 0 to 7 and 0xA4 to 0xCB (48; the
// others were the same in all four known sets), where in memory the 16 numbers start (2, low first, 0 = not found), these with no
// finger there (24), then 29 bytes a press, high bit first: x 9, y 9 (where it landed on the turned screen), rx 9, ry 9 (the place the
// controller gave), read 1, 3 empty, and the 16 numbers. Each number / 4 with sign, 12 bits. Last a CRC-16 (CCITT, high first).
// tools/touchcode.py reads it, and version 1 of 2.4.26 and 2.4.27 (all 204 settings, 12 sensors).
struct MSTouchCode {
  static const int N = MSTouchSense::SEEN, HEAD = 10 + 48 + 2 + N * 3 / 2, EACH = 5 + N * 3 / 2, MAX = HEAD + 19 * EACH + 2;
  uint8_t b[MAX]; int n = 0;
  uint32_t acc = 0; int left = 0;
  void byte(uint8_t v) { if (n < MAX) b[n++] = v; }
  void bits(uint32_t v, int k) { for (int i = k - 1; i >= 0; i--) { acc = acc << 1 | (v >> i & 1); if (++left == 8) { byte(acc); acc = 0; left = 0; } } }
  void numbers(const int16_t* p) { for (int i = 0; i < N; i++) { int v = p ? p[i] / 4 : 0; if (v < -2048) v = -2048; if (v > 2047) v = 2047; bits((uint32_t)v & 0xFFF, 12); } }
  void start(int a, int bb, int c, int rot, int presses, uint16_t ver, const uint8_t* set, uint16_t where, const int16_t* quiet) {
    n = 0; acc = 0; left = 0;
    byte('M'); byte('T'); byte(2); byte(a); byte(bb); byte(c); byte(rot); byte(presses); byte(ver & 255); byte(ver >> 8);
    for (int i = 0; i < 8; i++) byte(set[i]);
    for (int i = 0xA4; i < MSTouchSense::SETTINGS; i++) byte(set[i]);
    byte(where & 255); byte(where >> 8); numbers(quiet);
  }
  static uint32_t cut(int v, int hi) { return v < 0 ? 0 : v > hi ? hi : v; }
  void press(int x, int y, const MSTouchSense::Press& p, const int16_t* seen) {
    bits(cut(x, 511), 9); bits(cut(y, 511), 9); bits(cut(p.rx, 511), 9); bits(cut(p.ry, 511), 9); bits(p.ok, 1); bits(0, 3);
    numbers(seen);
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
