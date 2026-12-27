// CHSC6x capacitive touch on the Heltec V4 Expansion Kit (Touch) and the V4-R8 Expansion Kit V2.
// Reports in the base landscape frame (320x240, the panel at rotation 3); LVGL then applies any UI rotation.
// Read as Meshtastic does on these kits (Heltec's chsc6x library): full 16-byte frames at 400 kHz, every report used as
// it comes, and a fixed mapping from the controller's portrait pixels (MSTouch::map). No user calibration since
// 2026-11-28; the MSTouchCal record and the calibration screen (console "cal") remain only for diagnostics.
// Sensitivity (Settings > Touch sensitivity): how many reports make a press, how many broken reports are bridged, and
// how soon a new press may follow a lift. Medium (the default) behaves like Meshtastic.
// Sampling (2026-12-05, Andy's V4 "flaky touch"): Meshtastic reads the panel from its own UI task every 20 ms, so a
// tap is seen even while the mesh is busy. MeshSonar's UI shares the Arduino loop with MeshCore, and that loop stalls
// for 100-1500 ms at times (page builds, saves, Wi-Fi), so a short tap could fall between two reads and be lost, or a
// release be missed. Now a small task samples the controller every 20 ms (startTask) and queues every press, move and
// lift; LVGL drains the queue in order (next), so nothing is lost when the loop is late.
#pragma once
#include <Arduino.h>
#include <Wire.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#ifdef MS_TOUCH_ON_BOARD_I2C
#include "MSTouchHold.h"
#endif

struct MSTouchCal {
  uint8_t valid = 0;     // 2 = 0.2.0 affine record, 3 = current record
  // sx = a*rx + b*ry + c + g*u*v + h*u*u + i*v*v ; sy = d*rx + e*ry + f + j*u*v + k*u*u + l*v*v  (u = rx/100, v = ry/100)
#ifdef MS_TOUCH_ON_BOARD_I2C
  // defaults measured on Greg's V4-R8 + Kit V2, 2026-11-28 (used only until the first calibration)
  float a = 0.0044f, b = -1.0925f, c = 330.8f;
  float d = 1.2221f, e = -0.1126f, f = -0.2f;
#else
  // defaults measured on Andy's V4 kit, 2026-11-27
  float a = 0.0f, b = -0.967f, c = 316.1f;
  float d = 1.065f, e = 0.0f, f = -17.9f;
#endif
  float g = 0, h = 0, i = 0, j = 0, k = 0, l = 0;
};

class MSTouch {
  TwoWire* _wire;
  uint8_t _addr;
  bool _ok;
  uint8_t _last[13];
  MSTouchCal _cal;
  bool _was_down = false;
  float _fx = 0, _fy = 0;      // filtered position
  int _ox = 0, _oy = 0;        // reported position (held inside the dead zone)
  uint8_t _down_reads = 0;
  bool _ck_seen = false;       // controller sends a checksum in byte 7: enforce it
  uint8_t _ck_run = 0;         // matching touch reports in a row before _ck_seen
  bool _frame_bad = false;     // last read was a torn / failed frame (not a clean "no contact")
  uint8_t _bad_run = 0;        // torn frames in a row while a finger is down
  uint8_t _up_run = 0;         // empty reports in a row while a finger is down (one is bridged)
  int _sx = 0, _sy = 0;        // raw position where the contact last moved
  uint32_t _still_since = 0;
  uint16_t _anchor_reads = 0;   // reads since the contact settled at _sx/_sy ...
  uint16_t _anchor_hits = 0;    // ... and how many of them had a contact there (a phantom is there nearly always)
  uint32_t _last_contact = 0;   // millis() of the last contact report
  bool _stuck = false;
  uint32_t _stuck_events = 0;
  uint8_t _sens = 1;            // 0 low, 1 medium, 2 high
  uint8_t _in_run = 0;          // contact reports in a row before a press is reported
  uint32_t _lift_ms = 0;        // when the last press ended
#ifdef MS_TOUCH_ON_BOARD_I2C
  MSTouchHold _hold;            // Kit V2: a press stays where the finger landed
  int _raw_id = 0;              // touch id of the last point readRaw() gave
#endif
public:
#ifdef MS_TOUCH_ON_BOARD_I2C
  struct Tap { int16_t fx, fy, lx, ly, x0, y0, x1, y1; uint16_t reports; int32_t sx, sy, held; };   // the last press as the controller sent it: first and last report, outer limits, sum of the reports from the 4th on
private:
  Tap _tap = {};
  float _fix[6]; bool _fix_on = false;   // a correction being tried (console "tfix"), gone after a restart
public:
  Tap lastTap() const { return _tap; }
  bool fingerDown() const { return _qlast.down; }
  void setFix(const float* m) { _fix_on = false; if (m) { memcpy(_fix, m, sizeof(_fix)); _fix_on = true; } }   // x = m0*rx + m1*ry + m2, y = m3*rx + m4*ry + m5
  bool fixOn() const { return _fix_on; }
  // How the controller is used (Kit V2). SETUP: it gets the setup write other drivers for this chip send, after every
  // reset, because it forgets it then. PLAIN: its places are used without MSTouchEdge's correction. The touch test
  // measures all four ways on the radio itself and keeps the best (MSTapTest.h).
  static const uint8_t SETUP = 1, PLAIN = 2;
  uint8_t mode() const { return _mode; }
  void setMode(uint8_t m, bool save);     // SETUP takes effect with the next reset of the controller
  bool setupOk() const { return _setup_ok; }
  struct Chip { bool ok; uint16_t boot; uint8_t cfg; uint16_t vendor, project; };
  Chip readChip();                        // what the controller runs. Read only; reset the controller afterwards
private:
  uint8_t _mode = 0; bool _setup_ok = false;
  void setup();
  bool wr16(uint16_t reg, const uint8_t* d, int n);
  bool rd16(uint16_t reg, uint8_t* d, int n);
public:
#endif
  struct Ev { int16_t x, y; uint8_t down; };
  struct Stats { uint32_t samples, events, dropped, coalesced, max_queued, max_gap_ms, period_ms; };
private:
  static const int QN = 64;
  Ev _q[QN]; volatile int _qh = 0, _qt = 0;   // ring: head = next to read, tail = next to write
  portMUX_TYPE _qmux = portMUX_INITIALIZER_UNLOCKED;
  SemaphoreHandle_t _mx = nullptr;            // guards the controller and the filter state (task vs reset/console)
  TaskHandle_t _task = nullptr;
  uint32_t _period = 20, _last_sample = 0;
  Ev _qlast = { 0, 0, 0 };                    // last sample queued (only changes are queued)
  Stats _st = { 0, 0, 0, 0, 0, 0, 0 };
  volatile bool _stream = false;
  void push(const Ev& e);
  void streamFrame();
  static void taskFn(void* self);
public:
  static const uint32_t STUCK_MS = 8000;    // a contact that stays near one spot for 8 s is treated as stuck
  static const int STUCK_TOL = 32;          // raw units: how far a stuck contact wanders (Greg's protector: about +-20)
  MSTouch() : _wire(&Wire1), _addr(0), _ok(false) { memset(_last, 0, sizeof(_last)); }

  bool begin();
  void reset(bool pulse);                // re-baseline after a stuck contact (see MSTouch.cpp)
  bool isOk() const { return _ok; }
  uint8_t address() const { return _addr; }

  int readFrame(int pts[2][2], int ids[2]);   // raw points and touch ids in one frame: -1 bad frame, 0 none, 1 or 2
#ifdef MS_TOUCH_ON_BOARD_I2C
  uint32_t jumps() const { return _hold.jumps; }   // reports held back (MSTouchHold.h)
#else
  uint32_t jumps() const { return 0; }
#endif
  bool readRaw(int& nx, int& ny);        // controller coordinates of the finger (a stuck contact is taken out)
  bool read(int& x, int& y);             // one sample now: base-frame pixels (0..319, 0..239); use next() once the task runs
  bool startTask(uint32_t period_ms = 20);   // sample in the background (core 1, above the Arduino loop)
  bool next(Ev& e, bool& more);          // oldest queued sample; false = nothing new (the last state still holds)
  Stats stats() const { Stats s = _st; s.period_ms = _task ? _period : 0; return s; }
  void setStream(bool on) { _stream = on; }   // console "tstream": print every controller frame that changes
  void map(float rx, float ry, int& x, int& y) const;

  const uint8_t* lastRaw() const { return _last; }
  static uint32_t irqCount();                         // falling edges seen on PIN_TOUCH_INT
  bool frameBad() const { return _frame_bad; }        // last readRaw() failed on a torn / unreadable frame
  bool stuck() const { return _stuck; }               // a stuck contact is being ignored
  uint32_t stuckEvents() const { return _stuck_events; }
  bool checksumSeen() const { return _ck_seen; }
  int scanBus(uint8_t* found, int max);

  const MSTouchCal& cal() const { return _cal; }
  void setCal(const MSTouchCal& c) { _cal = c; }
  bool loadCal();
  void saveCal();
  // least-squares fit from n taps (affine + quadratic with 6 or more, affine below): t = screen targets, r = raw
  bool solveCal(const int t[][2], const float r[][2], int n);
  uint8_t sensitivity() const { return _sens; }
  void setSensitivity(uint8_t s);       // 0 low, 1 medium, 2 high; saved
  static const char* sensitivityName(uint8_t s) { return s == 0 ? "Low" : (s == 2 ? "High" : "Medium"); }
};
