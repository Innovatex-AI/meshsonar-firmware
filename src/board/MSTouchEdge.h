// V4-R8 + Expansion Kit V2 only: the touch panel's error near its edges, taken out. Pure, so test/test_touch_r8 runs it.
//
// Measured on a V4-R8 with 2.4.21's touch test (2026-12-27): 15 crosses, three runs, one after a restart and one after
// the radio was off. In all 18 presses on the top two rows of crosses the panel reported a place too low (33 for 9,
// 53 for 42), and in all 12 at the left and in the middle of those rows a place too far right, by about 29. The lower
// right side came out about 8 too far left. The middle of the screen was right on average.
// The size of the correction was chosen on two runs and tried on the third, each run in turn: 20, 21 and 20 pixels off
// on average became 13, 14 and 12. What is left (8 to 14) differs from run to run, so no fixed correction, and no
// calibration of one radio, can take it out.
// Measured on one radio, so the sideways part is a little smaller than what was seen there.
#pragma once

struct MSTouchEdge {
  static float line(float v, const float* from, const float* to, int n) {   // straight lines between the given points
    if (v <= from[0]) return to[0];
    for (int i = 1; i < n; i++)
      if (v <= from[i]) return to[i - 1] + (to[i] - to[i - 1]) * (v - from[i - 1]) / (from[i] - from[i - 1]);
    return to[n - 1];
  }

  // the controller's place (portrait pixels, x 0..239, y 0..319) in, the finger's place out
  static void fix(float rx, float ry, float& x, float& y) {
    static const float YR[] = { 0, 33, 53, 90, 280, 302, 319 }, YT[] = { 0, 12, 43, 87, 277, 309, 319 };
    static const float XR[] = { 0, 160, 225, 239 }, XS[] = { 25, 25, 0, 0 };         // near the top: this much too far right
    static const float RR[] = { 185, 216, 239 }, RS[] = { 0, 9, 0 };                 // lower down: too far left at the right side
    static const float WR[] = { 0, 55, 110 }, WT[] = { 1, 1, 0 };                    // 1 near the top, 0 from 110 down
    const float top = line(ry, WR, WT, 3);
    x = rx - line(rx, XR, XS, 4) * top + line(rx, RR, RS, 3) * (1 - top);
    if (x < 0) x = 0;
    y = line(ry, YR, YT, 7);
  }
};
