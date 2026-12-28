// Screen keyboard key picking (our own code; the idea of snapping to the nearest key and deciding on lift comes from
// CAIRN's keyboard notes). Pure: no LVGL, so test/test_keysnap checks it on the host.
//
// snap_key(): the key under the finger, or when the finger is in a gap between keys or in the keyboard's edge padding,
// the nearest key (distance from the point to the key's rectangle), as long as it is within max_d pixels. -1 = none
// (the finger slid well off the keys: lifting there types nothing, which is how a press is cancelled).
#pragma once
#include <math.h>
#include <stdint.h>

namespace MSKeySnap {

struct Rect { int x1, y1, x2, y2; };   // inclusive pixel bounds

// squared distance from (x, y) to the rectangle (0 inside)
inline long dist2(const Rect& r, int x, int y) {
  long dx = x < r.x1 ? r.x1 - x : (x > r.x2 ? x - r.x2 : 0);
  long dy = y < r.y1 ? r.y1 - y : (y > r.y2 ? y - r.y2 : 0);
  return dx * dx + dy * dy;
}

// rect_of(i, Rect&) fills key i's rectangle and returns false for a key that cannot be pressed (hidden / disabled).
// Ties go to the lower index (the key to the left / above), which keeps the result stable as the finger rolls.
template <typename RectOf>
int snap_key(int n, RectOf rect_of, int x, int y, int max_d) {
  int best = -1; long best_d = (long)max_d * max_d + 1;
  for (int i = 0; i < n; i++) {
    Rect r;
    if (!rect_of(i, r)) continue;
    long d = dist2(r, x, y);
    if (d == 0) return i;
    if (d < best_d) { best_d = d; best = i; }
  }
  return best;
}

// likely_key(): V4-R8 only, for a letter in a message. Its panel is off by about 9 pixels, differently at every press
// (MSTouchEdge.h), and upright a letter is 22 pixels wide, so one press in eight reached the letter beside the finger. Among
// the letters near the press the one is taken that the place and the word so far make most likely. like(i) = how likely
// letter i is here, 0 to 1. It decides only between neighbors: PULL limits it to about 8 of the 24 pixels from one letter
// to the next, so a press within 4 pixels of a letter's middle always types that letter, also in names no word list has.
static const int OFF = 9, PULL = 12;
static const int DEL_MORE = 8;   // V4-R8 held sideways: this much of the Enter key's top counts for backspace above it (MSUI.cpp)
template <typename RectOf, typename Like>
int likely_key(int n, RectOf rect_of, Like like, int near, int x, int y) {
  Rect r;
  if (near < 0 || !rect_of(near, r)) return near;
  float top = 0;
  for (int i = 0; i < n; i++) if (like(i) > top) top = like(i);
  if (top <= 0) return near;
  int best = near; float best_v = 0;
  for (int i = 0; i < n; i++) {
    if (like(i) < 0 || !rect_of(i, r)) continue;   // below 0: not a letter
    float dx = x - (r.x1 + r.x2) / 2.0f, dy = y - (r.y1 + r.y2) / 2.0f, d2 = dx * dx + dy * dy;
    if (d2 > 40 * 40) continue;
    float l = like(i) / top; if (l < 1.0f / PULL) l = 1.0f / PULL;
    float v = l * expf(-d2 / (2.0f * OFF * OFF));
    if (v > best_v) { best_v = v; best = i; }
  }
  return best;
}

// rows of the landscape keyboard: the tallest rows that fit (at least min_row px each is the goal); h = keyboard height,
// pad = its inner padding on each side, gap = space between rows
inline int row_height(int h, int rows, int pad, int gap) { return rows > 0 ? (h - 2 * pad - (rows - 1) * gap) / rows : 0; }

}  // namespace MSKeySnap
