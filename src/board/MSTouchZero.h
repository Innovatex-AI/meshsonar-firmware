// V4-R8 + Expansion Kit V2 only: the touch controller takes its zero point again once the screen is lit.
//
// The controller's reset line is the display's, so both start together, and the controller stores its zero point (what each
// of its 12 sensors gives with no finger there) a few scans later, while the panel is still dark. The lit panel shifts the
// sensors. On the V4, whose touch is right, the controller has its own reset line and starts when the screen is already on.
// The controller follows slow shifts by itself, but its program stops doing so for all 12 sensors as long as one of them is
// off by more than 100, and a touch only counts from about 190: in between, the zero stays wrong until the next reset, and
// every place it reports is pulled aside. (Read from Heltec's own update package for this chip and tried by running that
// program on a computer, 2026-12-27. NOT yet seen on a real radio: SHIFTED below is what tells.)
//
// Asked with one message, the controller loads the settings it already has and takes a new zero. No reset, nothing is
// stored in it for good. Before that we read how far its sensors are off with no finger on the glass. MSTouchEdge.h was
// measured on a radio whose zero had never been taken again, so when the zero was off that far, the correction is left out.
//
// A finger or a drop on the glass while the new zero is taken becomes part of it; when it goes, the controller's program sees
// every sensor drop below zero and takes another one by itself, within a scan or two (tried the same way).
//
// One step per sample, only after QUIET_MS without a contact; a finger in between only makes it wait.
#pragma once
#include <Arduino.h>
#include <Wire.h>

class MSTouchZero {
public:
  static const uint32_t QUIET_MS = 1500;   // no contact for this long: nobody is typing
  static const int SHIFTED = 100;          // above this the controller no longer corrects itself
  static const int STEADY = 20;            // two looks 30 ms apart may differ by this much
  static const int TOUCHED = 260;          // more than this without a reported touch is not a zero point
  enum Step : uint8_t { WAIT, ENTER, READ, LEAVE, ASK, SETTLE, DONE };
  struct Seen { int16_t before = -1; bool asked = false, shifted = false; uint8_t id[4] = { 0, 0, 0, 0 }; };   // before: the sensor furthest off, -1 = not read

  // the controller was reset (start, wake, stuck contact): its zero is the dark one again
  void restart(uint32_t now) { _step = _on ? WAIT : DONE; _since = now; _tries = 0; _first = -1; _seen = Seen(); _stuck = false; }
  void enable(bool on, uint32_t now) { _on = on; restart(now); }
  bool enabled() const { return _on; }
  const Seen& seen() const { return _seen; }
  bool plain() const { return _step == DONE && _seen.asked && _seen.shifted; }   // the controller is right as it is
  bool lost() const { return _stuck; }                                            // did not go back to normal reports: needs a reset
  bool done() const { return _step == DONE; }

  // One step. True: the controller is busy with this, read no touch now.
  bool step(TwoWire& w, uint8_t addr, uint32_t now, uint32_t last_contact) {
    if (_step == DONE) return false;
    if (_step == WAIT) {
      if (now - _since < QUIET_MS || (last_contact && now - last_contact < QUIET_MS)) return false;
      go(ENTER, now);
      sayOpen(w, addr);
      return true;
    }
    if (now - _at < (_step == SETTLE ? 60u : 30u)) return true;
    switch (_step) {
      case ENTER:
        if (open(w, addr)) { go(READ, now - 30); return true; }
        if (++_tries < 3) { _at = now; sayOpen(w, addr); return true; }
        go(LEAVE, now); _tries = 0; close(w, addr);   // no way in: ask for the new zero without having looked
        return true;
      case READ: {
        int far = furthest(w, addr);
        if (_first < 0 && far >= 0) { _first = far; _at = now; return true; }   // look twice: a finger just landing grows, a wrong zero stands still
        if (far >= 0 && get(w, addr, 0x9E00, _seen.id, 4)) {
          _seen.before = far;
          _seen.shifted = _first > SHIFTED && far > SHIFTED && far <= TOUCHED && abs(far - _first) <= STEADY;
        }
        _tries = 0; go(LEAVE, now); close(w, addr);
        return true;
      }
      case LEAVE:
        if (open(w, addr)) {
          if (++_tries < 5) { _at = now; close(w, addr); return true; }
          _stuck = true; _on = false; _step = DONE;   // the caller resets it; not tried again before the next start
          return false;
        }
        if (finger(w, addr)) { restart(now); return false; }   // one came down meanwhile: start over when it is gone
        go(ASK, now - 30);
        return true;
      case ASK:
        _seen.asked = sayZero(w, addr);
        go(SETTLE, now);
        return true;
      default:
        _step = DONE;
        return false;
    }
  }

private:
  // Messages of the controller: a name, its complement, ... , 0x35 = act on it, and a last byte that makes the sum 0.
  static bool sayOpen(TwoWire& w, uint8_t addr) {   // its memory can be read
    static const uint8_t M[8] = { 0x42, 0xBD, 0x28, 0x35, 0xC1, 0x00, 0x35, 0xAE }; return say(w, addr, M);
  }
  static bool sayZero(TwoWire& w, uint8_t addr) {   // take the settings in memory and a new zero
    static const uint8_t M[8] = { 0x98, 0x67, 0x36, 0x35, 0xAA, 0x00, 0x35, 0xB7 }; return say(w, addr, M);
  }
  Step _step = DONE; bool _on = true, _stuck = false; uint8_t _tries = 0; int _first = -1;
  uint32_t _since = 0, _at = 0; Seen _seen;

  void go(Step s, uint32_t now) { _step = s; _at = now; }
  static bool say(TwoWire& w, uint8_t addr, const uint8_t* m) {
    w.beginTransmission(addr);
    for (int i = 0; i < 8; i++) w.write(m[i]);
    return w.endTransmission() == 0;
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
  static int furthest(TwoWire& w, uint8_t addr) {   // of its 12 sensors, the one furthest from the zero; -1 = no answer
    uint8_t b[24]; int far = 0;
    if (!get(w, addr, 0x91D8, b, 24)) return -1;
    for (int i = 0; i < 12; i++) { int v = (int16_t)(b[2 * i] | b[2 * i + 1] << 8); if (v < 0) v = -v; if (v > far) far = v; }
    return far > 32000 ? 32000 : far;
  }
  static bool finger(TwoWire& w, uint8_t addr) {   // the normal report: is a finger there?
    uint8_t b[8];
    w.beginTransmission(addr); w.write((uint8_t)0x00);
    if (w.endTransmission() != 0 || w.requestFrom((int)addr, 8) != 8) return false;
    for (int i = 0; i < 8; i++) b[i] = w.read();
    return b[2] == 1 || b[2] == 2;
  }
  static bool open(TwoWire& w, uint8_t addr) {   // in this state the controller gives its own address and a 1
    uint8_t b[3];
    return get(w, addr, 0x0001, b, 3) && b[0] == (uint8_t)(addr << 1) && b[2] == 0x01;
  }
};
