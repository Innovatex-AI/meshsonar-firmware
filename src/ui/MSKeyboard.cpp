#include "MSKeyboard.h"
#include "MSUI.h"
#include <Arduino.h>
#include <Wire.h>

#if !defined(MS_BOARD_TDECK) && !defined(MS_BOARD_M9)   // these have a keyboard of their own (src/board/MSKeys*.cpp) behind the same names

namespace MSKbd {

static TwoWire* bus = nullptr;
static uint32_t next_probe = 2000, next_read = 0;
static uint32_t nkeys = 0; static uint8_t last = 0;
static uint8_t fails = 0;

static bool probe(TwoWire* w) {
  w->beginTransmission(ADDR);
  return w->endTransmission() == 0;
}

void rescan() {
  bus = nullptr;
  if (probe(&Wire)) bus = &Wire;
#ifndef MS_TOUCH_ON_BOARD_I2C
  else if (probe(&Wire1)) bus = &Wire1;   // V4 kit: the touch bus. Kit V2 never starts Wire1 (probing it logs I2C errors)
#endif
  fails = 0;
  if (bus) Serial.printf("KBD CardKB found on %s\n", busName());
}

void poll(uint32_t now) {
  if (!bus) {
    if ((int32_t)(now - next_probe) < 0) return;
    next_probe = now + 3000;
    rescan();
    return;
  }
  if ((int32_t)(now - next_read) < 0) return;
  next_read = now + 25;
  int got = bus->requestFrom((int)ADDR, 1);
  if (got != 1) {
    if (++fails >= 8) { Serial.println("KBD CardKB gone"); bus = nullptr; next_probe = now + 3000; }
    return;
  }
  fails = 0;
  uint8_t c = bus->read();
  if (c == 0) return;
  nkeys++; last = c;
  MSUI::keyInput(c);
}

bool present() { return bus != nullptr; }
#ifdef MS_TOUCH_ON_BOARD_I2C
const char* busName() { return bus == &Wire ? "board bus (GPIO17/18)" : "none"; }
#else
const char* busName() { return bus == &Wire ? "sensor bus (GPIO4/3)" : (bus == &Wire1 ? "touch bus (GPIO47/48)" : "none"); }
#endif
uint32_t keyCount() { return nkeys; }
uint8_t lastKey() { return last; }

}  // namespace MSKbd
#endif
