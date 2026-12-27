// V4-R8 only: a press that lands just beside a button counts for that button. The R8's touch panel is off by 8 to 10
// pixels, differently at every press (MSTouchEdge.h), so with a finger on the edge of a small button the press often lands
// next to it, and there it did nothing or reached what lies behind. Pure: no LVGL, so test/test_touch_r8 checks it.
//
// tap_reach(): looks around the press, the nearest places first, for one that belongs to a button. at(x, y) says so.
// Returns the distance in pixels and moves x, y there; -1 = no button within `reach`, x and y stay.
#pragma once

namespace MSTapReach {

static const int EMPTY = 14;   // the press reached nothing that acts: a gap, a heading, the space around a list
static const int ACTS = 10;    // it reached something large that acts by itself (the map, the page behind a menu)

template <typename At>
int tap_reach(int& x, int& y, int w, int h, int reach, At at) {
  // 16 directions, straight ones first: a button right beside the press comes before one across a corner
  static const signed char DX[16] = { 0, 0, 100, -100, 71, -71, 71, -71, 38, -38, 38, -38, 92, -92, 92, -92 };
  static const signed char DY[16] = { 100, -100, 0, 0, 71, 71, -71, -71, 92, 92, -92, -92, 38, 38, -38, -38 };
  for (int r = 2; r <= reach; r += 2)
    for (int i = 0; i < 16; i++) {
      int px = x + (DX[i] * r) / 100, py = y + (DY[i] * r) / 100;
      if (px < 0 || py < 0 || px >= w || py >= h || !at(px, py)) continue;
      x = px; y = py;
      return r;
    }
  return -1;
}

}  // namespace MSTapReach
