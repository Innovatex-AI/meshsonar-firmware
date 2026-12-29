// V4-R8 + Expansion Kit V2 only: the touch panel's error near its edges, taken out. Pure, so test/test_touch_r8 runs it.
//
// Measured on one V4-R8 with the touch test (2026-12-27, tester Battlehippo): 15 crosses, six runs, 90 presses, three
// of the runs with 2.4.21 and three with a first version of this correction (2.4.22). Near the top the panel reports a
// place too low (36 for 9, 53 for 42) and, at the left and in the middle, too far right by about 25. Below that it is
// too far left: by about 10 in the middle and 15 at the right side. The lower right corner comes out about 15 too high.
// 2.4.22 brought the tester from 20 pixels off on average to 8 to 13; this version adds the middle, the right side and
// that corner. Chosen on four of the five runs that agree and tried on the fifth, each in turn: 11 pixels became 10. The
// sixth run lay further right as a whole and gets 2 worse.
// 2.4.25: the shift at the top holds up to 188 instead of fading from 160 on. All runs were made upright with crosses at 12,
// 120 and 227 only, so between 120 and 227 the fading was a guess. Backspace of the sideways keyboard lies there (172), and
// the tester had to press it "almost in to the next row up": if the shift holds there it lands 19 too low, half its height, and now 13.
// So this strip is worked out from that report, not measured; the 120 measured presses change by 0.1 pixel on average.
// What is left, 8 to 10 pixels, is different at every press, so no correction and no calibration can take it out. That
// part is met where the press is used: a press just beside a button counts for the button (MSTapReach.h, MSUI.cpp).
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
    static const float XR[] = { 0, 188, 222, 239 }, XS[] = { 25, 25, 0, 0 };         // near the top: this much too far right
    static const float RR[] = { 60, 110, 185, 212, 239 }, RS[] = { 0, 8, 8, 15, 0 }; // lower down: too far left, most at the right side
    static const float CR[] = { 150, 205 }, CS[] = { 0, 10 }, CY[] = { 268, 290, 319 }, CW[] = { 0, 1, 0 };   // the lower right corner: too high
    static const float WR[] = { 0, 55, 110 }, WT[] = { 1, 1, 0 };                    // 1 near the top, 0 from 110 down
    const float top = line(ry, WR, WT, 3);
    x = rx - line(rx, XR, XS, 4) * top + line(rx, RR, RS, 5) * (1 - top);
    if (x < 0) x = 0;
    if (x > 239) x = 239;
    y = line(ry, YR, YT, 7) + line(rx, CR, CS, 2) * line(ry, CY, CW, 3);
    if (y > 319) y = 319;
  }

  // The same with the radio held sideways (turn 0) or sideways the other way round (turn 2). Measured 2026-12-28 with 2.4.26, 19 crosses,
  // the first test made sideways. What fix() takes out below the top and in the lower right corner is how a finger meets the glass
  // upright, not the panel: sideways it pushed the wrong way. There a press lands 10 too low and 4 too far right on the screen as it is
  // held. 15 pixels off became 11, the worst press 32 became 20; each cross tried with numbers made from the other 18: 12.
  // Turn 2 has not been measured: the panel's part is the same, the finger's part is taken as on the screen in turn 0.
  static void side(float rx, float ry, bool other, float& x, float& y) {
    static const float YR[] = { 0, 33, 53, 90, 280, 302, 319 }, YT[] = { 0, 12, 43, 87, 277, 309, 319 };
    static const float XR[] = { 0, 188, 222, 239 }, XS[] = { 25, 25, 0, 0 }, WR[] = { 0, 55, 110 }, WT[] = { 1, 1, 0 };
    static const float DR[] = { 0, 180, 230 }, DS[] = { 10, 10, 0 }, AR[] = { 0, 295, 319 }, AS[] = { 4, 4, 0 };   // less toward the far edges: they stay in reach
    float sy = rx - line(rx, XR, XS, 4) * line(ry, WR, WT, 3), sx = 319 - line(ry, YR, YT, 7);   // the place on the screen in turn 0
    if (sy < 0) sy = 0;
    if (sy > 239) sy = 239;
    if (other) { sx = 319 - sx; sy = 239 - sy; }
    sx -= line(sx, AR, AS, 3); sy -= line(sy, DR, DS, 3);
    if (sx < 0) sx = 0;
    if (sy < 0) sy = 0;
    if (other) { sx = 319 - sx; sy = 239 - sy; }
    x = sy; y = 319 - sx;
  }
};
