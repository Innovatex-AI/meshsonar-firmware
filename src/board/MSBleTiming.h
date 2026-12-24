#pragma once
// When to ask the phone for another connection timing (host-tested: test/test_bletiming).
// A phone or computer that also serves a watch, earbuds or another radio can place our connection events exactly on
// top of the other link's. Both keep the same interval, so every event is lost for minutes: the link stays up with a
// strong signal, but frames move only every few seconds. Another interval moves the events apart.
#include <stdint.h>

struct MSBleTiming {
  static const uint32_t PREFER_MS  = 250;    // first step: Bluetooth goes before the radio's own Wi-Fi (one antenna)
  static const uint32_t CALM_MS    = 10000;  // and back to equal shares after this long without a slow frame
  static const uint32_t STARVED_MS = 900;    // second step: another timing (a healthy link: under 100 ms)
  static const uint32_t SETTLE_MS  = 2000;   // a new timing needs a few events to take effect
  struct Range { uint16_t min, max; };       // units of 1.25 ms, within Apple's accessory rules
  static const uint8_t RANGES = 3;
  static Range range(uint8_t i) {
    static const Range R[RANGES] = { { 12, 24 }, { 24, 36 }, { 12, 12 } };   // 30 ms, 45 ms, 15 ms
    return R[i % RANGES];
  }

  uint8_t  current = 0;     // the range asked for last
  uint16_t changes = 0;     // new timings asked for on this link
  bool     prefer = false;  // Bluetooth goes before Wi-Fi now
  uint32_t worst_ms = 0;    // longest wait of a frame on this link

  void linkUp(uint32_t now) { current = 0; changes = 0; worst_ms = 0; waiting = false; prefer = false; asked = now; }
  void sent() { waiting = false; }

  // Called each pass while a frame waits to be sent. True: ask for range(current) now.
  bool starved(uint32_t now) {
    if (!waiting) { waiting = true; since = now; return false; }
    uint32_t w = now - since;
    if (w > worst_ms) worst_ms = w;
    if (w >= PREFER_MS) { prefer = true; slow = now; }
    if (w < STARVED_MS || now - asked < SETTLE_MS) return false;
    asked = now; current = (current + 1) % RANGES; changes++;
    return true;
  }

  // Called each pass, also when nothing waits.
  void calm(uint32_t now) { if (prefer && now - slow >= CALM_MS) prefer = false; }

private:
  bool waiting = false;
  uint32_t since = 0, asked = 0, slow = 0;
};
