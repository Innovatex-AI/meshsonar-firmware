// MeshSonar Firmware (GPL-3.0). Touch for boards that do not have the Heltec kits' CHSC6x panel. Same class name and calls as src/board/MSTouch.h,
// whose code is locked (it is right on the V4 kit and must not change). A board picks this one with
//   build_flags      = -I src/board/alt <before ${ms_base.build_flags}>
//   build_src_filter = +<*> -<board/MSTouch.cpp>
// and one of:
//   MS_TOUCH_GT911   LilyGo T-Deck: Goodix GT911 on the board's I2C bus, read by polling. Its interrupt line is not used:
//                    the level differs between units (half of ten units in a Meshtastic report never signalled).
//   MS_NO_TOUCH      no touch at all: isOk() is false and nothing is read.
// Points are in the panel's landscape frame, 320 x 240, as src/board/MSTouch.h gives them.
#pragma once
#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#ifndef PIN_TOUCH_INT
  #define PIN_TOUCH_INT 0   // only read for a log line
#endif

struct MSTouchCal { uint8_t valid = 0; float a = 0, b = 1, c = 0, d = -1, e = 0, f = 239, g = 0, h = 0, i = 0, j = 0, k = 0, l = 0; };

class MSTouch {
public:
  struct Ev { int16_t x, y; uint8_t down; };
  struct Stats { uint32_t samples, events, dropped, coalesced, max_queued, max_gap_ms, period_ms; };
  static const uint32_t STUCK_MS = 10000;   // the very same point for 10 s is a hung controller, not a finger

  bool begin();
  void reset(bool pulse);
  bool isOk() const { return _ok; }
  uint8_t address() const { return _addr; }
  bool startTask(uint32_t period_ms = 15);   // also samples the board's own keys (MSKeysTDeck), so one task owns the bus
  bool next(Ev& e, bool& more);
  Stats stats() const { Stats s = _st; s.period_ms = _task ? _period : 0; return s; }
  void setStream(bool on) { _stream = on; }
  const uint8_t* lastRaw() const { return _last; }
  static uint32_t irqCount() { return 0; }
  uint32_t jumps() const { return 0; }
  bool checksumSeen() const { return false; }
  int scanBus(uint8_t* found, int max);      // the board's I2C bus, for the console
  bool stuck() const { return _stuck; }
  uint32_t stuckEvents() const { return _stuck_events; }
  int lastRawX() const { return _rx; }
  int lastRawY() const { return _ry; }
  const MSTouchCal& cal() const { return _cal; }
  uint8_t sensitivity() const { return _sens; }
  void setSensitivity(uint8_t s);            // Low: two reports make a press
  static const char* sensitivityName(uint8_t s) { return s == 0 ? "Low" : (s == 2 ? "High" : "Medium"); }

private:
  bool probe();
  bool readReg(uint16_t reg, uint8_t* buf, uint8_t n);
  void ack();
  bool sample(uint32_t now, int& x, int& y);
  void push(const Ev& e);
  static void taskFn(void* self);

  static const int QN = 64;
  Ev _q[QN]; volatile int _qh = 0, _qt = 0;
  portMUX_TYPE _mux = portMUX_INITIALIZER_UNLOCKED;
  TaskHandle_t _task = nullptr;
  uint32_t _period = 15, _last_sample = 0;
  Ev _qlast = { 0, 0, 0 };
  Stats _st = { 0, 0, 0, 0, 0, 0, 0 };
  volatile bool _stream = false;
  MSTouchCal _cal;
  uint8_t _last[13] = { 0 };                 // [0] status, [1..8] first point, as the chip sent it
  uint8_t _addr = 0, _sens = 1, _in_run = 0, _fails = 0, _tries = 0;
  bool _ok = false, _down = false, _stuck = false;
  int _x = 0, _y = 0, _rx = 0, _ry = 0, _px = 0, _py = 0;
  uint32_t _frame_ms = 0, _press_ms = 0, _stuck_events = 0, _probe_ms = 0;
  bool _moved = false;
};
