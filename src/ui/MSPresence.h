// Is somebody at the radio? Unit-tested in test/test_presence. A chat left open on the screen must not mark new messages
// read on its own: the phone is told they are read and then shows no alert (Andy's locked iPhone, 2026-12-25).
#pragma once
#include <stdint.h>

namespace MSPresence {
static const uint32_t HERE_MS = 30000;
// touched_ms: millis() of the last touch, key or button press by a person; 0 = none since the start
inline bool here(bool screen_on, uint32_t now, uint32_t touched_ms) {
  return screen_on && touched_ms != 0 && now - touched_ms <= HERE_MS;
}
}
