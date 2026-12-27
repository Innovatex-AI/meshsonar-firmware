// V4-R8 + Expansion Kit V2 only: where a press is, from the controller's raw reports. Pure, so test/test_touch_r8 runs it.
//
// This panel's reports wander while a finger holds still. Measured on Greg's V4-R8 (2026-11-28, bare glass): jumps of
// 40-75 raw units between reports 20 ms apart, toward two fixed spots near one edge, often with the touch id going from
// 0 to 1. Its first report is its most accurate one. Up to 0.3 the keyboard typed on that first report and touch was
// right; since 0.4 the place of the LIFT decides, so a wandering last report picked the row next to the finger. So here:
//   - a press stays exactly where it landed until the finger has moved more than SLOP; then every report is used as it is
//   - one report far away (JUMP) or with another touch id is held back; it counts once 3 reports agree on the new place
//   - a flick (two reports in a row, each further from the start, same id) counts at the second report
// No calibration and no offset: the controller reports the panel's own pixels (MSTouch::map), as Meshtastic uses them.
// The V4 kit's panel does not wander, and its path never comes here.
#pragma once
#include <stdint.h>
#include <stdlib.h>

struct MSTouchHold {
  static const int SLOP = 12;    // raw units = pixels; under LVGL's 20 px scroll limit
  static const int JUMP = 30;
  static const int AGREE = 15;   // reports this close to each other name the same new place

  bool on = false, moving = false;
  int id = 0, ax = 0, ay = 0;    // the press: its touch id and where it landed
  int px = 0, py = 0;            // last place accepted
  int cx = 0, cy = 0, cid = 0, cn = 0;   // a new place being checked, and how many reports agree on it
  uint32_t jumps = 0;            // reports held back

  void end() { on = false; }     // the finger is up

  static int far(int x0, int y0, int x1, int y1) { int dx = abs(x1 - x0), dy = abs(y1 - y0); return dx > dy ? dx : dy; }

  // one report of a finger (x, y, touch id) in, the place to use out
  void report(int& x, int& y, int tid) {
    if (!on) { on = true; moving = false; id = tid; ax = px = x; ay = py = y; cn = 0; return; }
    if (tid != id || far(px, py, x, y) > JUMP) {
      bool flick = cn == 1 && tid == id && cid == id && far(ax, ay, x, y) > far(ax, ay, cx, cy) + SLOP && far(cx, cy, x, y) < far(ax, ay, x, y);
      cn = cn && tid == cid && far(cx, cy, x, y) <= AGREE ? cn + 1 : 1;
      cx = x; cy = y; cid = tid;
      if (!flick && cn < 3) { jumps++; x = px; y = py; return; }
      id = tid;
    }
    cn = 0;
    if (!moving && far(ax, ay, x, y) <= SLOP) { x = ax; y = ay; return; }
    moving = true;
    px = x; py = y;
  }
};
