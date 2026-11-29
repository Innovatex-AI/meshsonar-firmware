// CHSC6x capacitive touch on the Heltec V4 Expansion Kit (Touch) and the V4-R8 Expansion Kit V2.
// Reports in the base landscape frame (320x240, the panel at rotation 3); LVGL then applies any UI rotation.
// Read as Meshtastic does on these kits (Heltec's chsc6x library): full 16-byte frames at 400 kHz, every report used as
// it comes, and a fixed mapping from the controller's portrait pixels (MSTouch::map). No user calibration since
// 2026-11-28; the MSTouchCal record and the calibration screen (console "cal") remain only for diagnostics.
// Sensitivity (Settings > Touch sensitivity): how many reports make a press, how many broken reports are bridged, and
// how soon a new press may follow a lift. Medium (the default) behaves like Meshtastic.
#pragma once
#include <Arduino.h>
#include <Wire.h>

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
  int _sx = 0, _sy = 0;        // raw position where the contact last moved
  uint32_t _still_since = 0;
  uint32_t _last_contact = 0;   // millis() of the last contact report
  bool _stuck = false;
  uint32_t _stuck_events = 0;
  uint8_t _sens = 1;            // 0 low, 1 medium, 2 high
  uint8_t _in_run = 0;          // contact reports in a row before a press is reported
  uint32_t _lift_ms = 0;        // when the last press ended
  static const int HIST = 12;   // about 240 ms of reports
  struct HPt { int16_t x, y; uint32_t t; } _hist[HIST];
  int _hn = 0;
  bool _press_on = false;       // steady(): a press is in progress
  int _pid = 0, _px = 0, _py = 0;            // its touch id and last accepted raw point
  int _cid = 0, _cx = 0, _cy = 0, _cand_n = 0;   // a jumped-to place and how many reports agree on it
  uint32_t _jumps = 0;
  bool steady(int& nx, int& ny, int id);
public:
  static const uint32_t STUCK_MS = 8000;    // a contact that stays near one spot for 8 s is treated as stuck
  static const int STUCK_TOL = 32;          // raw units: how far a stuck contact wanders (Greg's protector: about +-20)
  MSTouch() : _wire(&Wire1), _addr(0), _ok(false) { memset(_last, 0, sizeof(_last)); }

  bool begin();
  void reset(bool pulse);                // re-baseline after a stuck contact (see MSTouch.cpp)
  bool isOk() const { return _ok; }
  uint8_t address() const { return _addr; }

  int readFrame(int pts[2][2], int ids[2]);   // raw points and touch ids in one frame: -1 bad frame, 0 none, 1 or 2
  uint32_t jumps() const { return _jumps; }   // reports held back as jumps (see steady())
  bool readRaw(int& nx, int& ny);        // controller coordinates of the finger (a stuck contact is taken out)
  bool read(int& x, int& y);             // calibrated, smoothed base-frame pixels (0..319, 0..239)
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
