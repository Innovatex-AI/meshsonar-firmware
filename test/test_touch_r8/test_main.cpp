// V4-R8 + Expansion Kit V2: a touch lands where the finger is, in every rotation, also when the panel's reports wander.
// The wandering is modelled on what Greg's R8 did (2026-11-28, MSTouchHold.h). Runs the real MSTouch.cpp.
#include <unity.h>
#define MS_TOUCH_ON_BOARD_I2C
#define MS_TOUCH_SHARES_LCD_RESET
#define PIN_TOUCH_SDA 17
#define PIN_TOUCH_SCL 18
#define PIN_TOUCH_INT 43
#define PIN_TOUCH_RST 21
#include "touch_host/touch_rig.h"
#include "../../src/board/MSTouch.cpp"
// what the edge correction (MSTouchEdge.h) makes of a place the controller reports, in the base frame
static int bx(int rx, int ry) { float x, y; MSTouchEdge::fix(rx, ry, x, y); return (int)lroundf(319.0f - y); }
static int by(int rx, int ry) { float x, y; MSTouchEdge::fix(rx, ry, x, y); return (int)lroundf(x); }
void setUp() { Wire = TwoWire(); }
void tearDown() {}

static void press_at(Rig& r, int rot, int ux, int uy, bool wander) {
  int rx, ry, gx, gy, wx, wy; ui_to_glass(rot, ux, uy, rx, ry);
  to_ui(rot, bx(rx, ry), by(rx, ry), wx, wy);   // where that report belongs on the turned screen
  char why[64]; snprintf(why, sizeof(why), "rotation %d, point %d,%d%s", rot, ux, uy, wander ? ", wandering" : "");
  int far_y = ry > 160 ? ry - 60 : ry + 60;
  for (int i = 0; i < 8; i++) {
    bool jump = wander && (i == 2 || i == 5 || i == 7);   // the last report before the lift is a wrong one too
    int roll = wander && i > 3 ? 6 : 0;
    r.at(jump ? rx : constrain(rx + roll, 0, 239), jump ? far_y : ry, jump ? 1 : 0);
    to_ui(rot, r.x, r.y, gx, gy);
    TEST_ASSERT_TRUE_MESSAGE(r.down, why);
    TEST_ASSERT_EQUAL_INT_MESSAGE(wx, gx, why); TEST_ASSERT_EQUAL_INT_MESSAGE(wy, gy, why);
  }
  r.none();                                                // one empty report is bridged at the same place
  to_ui(rot, r.x, r.y, gx, gy);
  TEST_ASSERT_EQUAL_INT_MESSAGE(wx, gx, why); TEST_ASSERT_EQUAL_INT_MESSAGE(wy, gy, why);
  r.lift();
  TEST_ASSERT_FALSE_MESSAGE(r.down, why);
}

void test_corners_edges_rows_every_rotation() {
  Rig r(Wire, 20);
  TEST_ASSERT_TRUE(r.t.isOk());
  for (int wander = 0; wander < 2; wander++)
    for (int rot = 0; rot < 4; rot++) {
      int w = rot & 1 ? 240 : 320, h = rot & 1 ? 320 : 240;
      for (int uy = 0; uy < h; uy = uy == h - 1 ? h : (uy + 11 < h - 1 ? uy + 11 : h - 1))   // every row, both edges
        for (int ux : { 0, 1, w / 4, w / 2, w - 2, w - 1 }) press_at(r, rot, ux, uy, wander);
    }
}

void test_every_row_and_column_answers() {   // never backwards, no gap wider than 2, and both ends are reached
  Rig r(Wire, 20);
  for (int rx : { 0, 60, 120, 200, 239 }) {
    int last = 320;
    for (int ry = 0; ry < 320; ry++) {
      TEST_ASSERT_TRUE(r.at(rx, ry)); TEST_ASSERT_TRUE(r.x <= last && last - r.x <= 2); last = r.x; r.lift();
      if (ry == 0) TEST_ASSERT_EQUAL_INT(319, last);
    }
    TEST_ASSERT_EQUAL_INT(0, last);
  }
  for (int ry : { 0, 30, 60, 90, 160, 250, 319 }) {
    int last = 0;
    for (int rx = 0; rx < 240; rx++) {
      TEST_ASSERT_TRUE(r.at(rx, ry)); TEST_ASSERT_TRUE(r.y >= last && r.y - last <= 2); last = r.y; r.lift();
      if (rx == 0) TEST_ASSERT_EQUAL_INT(0, last);
    }
    TEST_ASSERT_EQUAL_INT(239, last);
  }
}

void test_the_middle_of_the_screen_moves_little() {
  Rig r(Wire, 20);
  for (int ry = 110; ry <= 260; ry += 10) for (int rx = 0; rx <= 185; rx += 5) {
    r.at(rx, ry); TEST_ASSERT_INT_WITHIN(4, 319 - ry, r.x); TEST_ASSERT_TRUE(r.y >= rx && r.y <= rx + 8);   // up to 8 to the right (2.4.24)
    if (rx <= 60) TEST_ASSERT_EQUAL_INT(rx, r.y);
    r.lift();
  }
}

// The touch test's six runs on a real V4-R8 (2026-12-27, three with 2.4.21 and three with 2.4.22), read off the photos:
// what the panel reported for each press on the 15 crosses, row by row from the top.
static const int RUN[6][15][2] = {
    { { 35, 22 }, { 157, 31 }, { 212, 45 }, { 28, 55 }, { 135, 53 }, { 224, 60 }, { 5, 158 }, { 106, 155 }, { 211, 156 }, { 8, 284 }, { 102, 280 }, { 209, 280 }, { 1, 318 }, { 107, 303 }, { 216, 295 } },
    { { 47, 41 }, { 170, 40 }, { 238, 20 }, { 41, 66 }, { 155, 53 }, { 238, 50 }, { 27, 167 }, { 134, 171 }, { 221, 159 }, { 14, 271 }, { 132, 281 }, { 222, 280 }, { 27, 285 }, { 133, 303 }, { 226, 310 } },
    { { 41, 25 }, { 149, 40 }, { 222, 51 }, { 37, 47 }, { 145, 51 }, { 225, 46 }, { 7, 160 }, { 104, 169 }, { 205, 167 }, { 6, 282 }, { 119, 282 }, { 224, 278 }, { 1, 318 }, { 123, 296 }, { 206, 292 } },
    { { 36, 26 }, { 154, 42 }, { 230, 37 }, { 26, 50 }, { 136, 52 }, { 237, 50 }, { 18, 158 }, { 105, 152 }, { 218, 156 }, { 12, 278 }, { 112, 280 }, { 210, 278 }, { 2, 316 }, { 118, 312 }, { 205, 281 } },
    { { 33, 22 }, { 150, 24 }, { 228, 26 }, { 32, 58 }, { 138, 58 }, { 214, 61 }, { 22, 168 }, { 106, 166 }, { 212, 168 }, { 22, 282 }, { 120, 280 }, { 215, 278 }, { 1, 312 }, { 122, 310 }, { 222, 304 } },
    { { 32, 19 }, { 162, 32 }, { 237, 24 }, { 34, 48 }, { 139, 58 }, { 222, 49 }, { 10, 172 }, { 110, 156 }, { 202, 172 }, { 4, 288 }, { 104, 282 }, { 204, 281 }, { 2, 313 }, { 117, 310 }, { 204, 286 } }
};
static const int CX[3] = { 12, 120, 227 }, CY[5] = { 9, 42, 160, 277, 310 };
void test_the_measured_presses_land_closer() {
  Rig r(Wire, 20);
  int hit = 0, hit_was = 0; float all = 0;
  for (auto& run : RUN) {
    float was = 0, now = 0, top_was = 0, top_now = 0;
    for (int i = 0; i < 15; i++) {
      int cx = CX[i % 3], cy = CY[i / 3];
      r.at(run[i][0], run[i][1]);
      float a = hypotf(run[i][0] - cx, run[i][1] - cy), b = hypotf(r.y - cx, 319 - r.x - cy);
      was += a; now += b; if (i < 6) { top_was += a; top_now += b; }
      hit_was += abs(run[i][0] - cx) <= 22 && abs(run[i][1] - cy) <= 22;
      hit += abs(r.y - cx) <= 22 && abs(319 - r.x - cy) <= 22;   // a button of 44 pixels, the size everything here has at least
      r.lift();
    }
    all += now;
    TEST_ASSERT_TRUE_MESSAGE(now < was * 0.8f, "all crosses: a fifth closer at least, in every run");
    TEST_ASSERT_TRUE_MESSAGE(top_now < top_was * 0.65f, "the two top rows: a third closer at least, in every run");
  }
  printf("average %.2f, 44 px %d -> %d of 90\n", all / 90, hit_was, hit);
  TEST_ASSERT_TRUE_MESSAGE(all / 90 < 11.0f, "under 11 pixels on average");
  TEST_ASSERT_TRUE_MESSAGE(hit_was <= 68 && hit >= 86, "a 44 pixel button: 68 of 90 presses before, 86 now");
}

// 2.4.25: backspace of the sideways keyboard is 41 pixels deep around 172 across the panel, 24 from its end. The tester had to
// press it almost a row higher with 2.4.24, so the panel's shift (25 to 30) holds there. The crosses never covered it.
void test_backspace_sideways_answers_where_it_is_pressed() {
  Rig r(Wire, 20);
  for (int shift : { 19, 22, 25, 28 })   // 19: only what lies between the crosses; 28: the shift holds in full
    for (int ry : { 30, 35, 40, 45 }) {
      r.at(172 + shift, ry); TEST_ASSERT_INT_WITHIN(12, 172, r.y); r.lift();
    }
}

#include "../../src/ui/MSTapReach.h"
void test_a_press_beside_a_button_counts_for_the_nearest() {
  using namespace MSTapReach;
  struct B { int x1, y1, x2, y2; };
  static const B b[2] = { { 100, 100, 130, 130 }, { 150, 100, 180, 130 } };
  auto at = [](int x, int y) { for (auto& k : b) if (x >= k.x1 && x <= k.x2 && y >= k.y1 && y <= k.y2) return true; return false; };
  int x = 136, y = 115; TEST_ASSERT_EQUAL_INT(6, tap_reach(x, y, 240, 320, EMPTY, at)); TEST_ASSERT_EQUAL_INT(130, x); TEST_ASSERT_EQUAL_INT(115, y);
  x = 146; y = 115; TEST_ASSERT_EQUAL_INT(4, tap_reach(x, y, 240, 320, EMPTY, at)); TEST_ASSERT_EQUAL_INT(150, x);
  x = 115; y = 143; TEST_ASSERT_TRUE(tap_reach(x, y, 240, 320, EMPTY, at) > 0); TEST_ASSERT_TRUE(y <= 130 && y >= 128);
  x = 115; y = 143; TEST_ASSERT_EQUAL_INT(-1, tap_reach(x, y, 240, 320, ACTS, at)); TEST_ASSERT_EQUAL_INT(143, y);   // over the map: less far
  x = 60; y = 60; TEST_ASSERT_EQUAL_INT(-1, tap_reach(x, y, 240, 320, EMPTY, at)); TEST_ASSERT_EQUAL_INT(60, x);
  x = 0; y = 0; TEST_ASSERT_EQUAL_INT(-1, tap_reach(x, y, 240, 320, EMPTY, [](int px, int py) { TEST_ASSERT_TRUE(px >= 0 && py >= 0); return false; }));
  x = 239; y = 319; TEST_ASSERT_EQUAL_INT(-1, tap_reach(x, y, 240, 320, EMPTY, [](int px, int py) { TEST_ASSERT_TRUE(px < 240 && py < 320); return false; }));
}

void test_a_drag_follows_the_finger() {
  Rig r(Wire, 20);
  for (int v : { 1, 4, 10, 25, 29 }) {
    int d = 0;
    r.at(20, 20);
    for (; d + v < 250; ) { d += v; r.at(20, 20 + d); if (d > MSTouchHold::SLOP) TEST_ASSERT_EQUAL_INT(bx(20, 20 + d), r.x); }
    r.lift();
  }
}

void test_a_flick_is_not_held_back() {
  Rig r(Wire, 20);
  for (int v : { 35, 45, 60 }) {
    r.at(120, 300);
    r.at(120, 300 - v);
    r.at(120, 300 - 2 * v);
    TEST_ASSERT_EQUAL_INT_MESSAGE(bx(120, 300 - 2 * v), r.x, "the second report of a flick counts");
    r.lift();
  }
}

void test_a_second_finger_counts_when_it_stays() {
  Rig r(Wire, 20);
  r.at(40, 40, 0); r.at(40, 40, 0);
  r.at(200, 250, 1); r.at(200, 250, 1); TEST_ASSERT_EQUAL_INT(bx(40, 40), r.x);
  r.at(200, 250, 1); TEST_ASSERT_EQUAL_INT(bx(200, 250), r.x); TEST_ASSERT_EQUAL_INT(by(200, 250), r.y);
}

void test_each_press_starts_new() {
  Rig r(Wire, 20);
  r.at(40, 40); r.lift();
  r.at(200, 250, 1); TEST_ASSERT_EQUAL_INT(bx(200, 250), r.x); TEST_ASSERT_EQUAL_INT(by(200, 250), r.y);
}

void test_the_last_press_is_kept_as_the_panel_sent_it() {   // the touch test reads it (MSTapTest.h)
  Rig r(Wire, 20);
  r.at(40, 50); r.at(43, 48); r.at(41, 120, 1); r.lift();
  MSTouch::Tap t = r.t.lastTap();
  TEST_ASSERT_EQUAL_INT(40, t.fx); TEST_ASSERT_EQUAL_INT(50, t.fy); TEST_ASSERT_EQUAL_INT(41, t.lx); TEST_ASSERT_EQUAL_INT(120, t.ly);
  TEST_ASSERT_EQUAL_INT(40, t.x0); TEST_ASSERT_EQUAL_INT(43, t.x1); TEST_ASSERT_EQUAL_INT(48, t.y0); TEST_ASSERT_EQUAL_INT(120, t.y1);
  TEST_ASSERT_EQUAL_INT(3, t.reports); TEST_ASSERT_EQUAL_INT(0, t.held);
  r.at(40, 50); for (int i = 0; i < 5; i++) r.at(44, 52); r.lift(); t = r.t.lastTap();   // held: the reports from the 4th on
  TEST_ASSERT_EQUAL_INT(3, t.held); TEST_ASSERT_EQUAL_INT(132, t.sx); TEST_ASSERT_EQUAL_INT(156, t.sy);
  r.at(200, 10); TEST_ASSERT_EQUAL_INT(200, r.t.lastTap().x0); TEST_ASSERT_EQUAL_INT(1, r.t.lastTap().reports);
}

void test_a_correction_is_only_there_while_it_is_tried() {
  Rig r(Wire, 20);
  const float m[6] = { 0, -1.1f, 330, 1.2f, 0, -4 };
  r.t.setFix(m); r.at(100, 100); TEST_ASSERT_EQUAL_INT(220, r.x); TEST_ASSERT_EQUAL_INT(116, r.y); r.lift();
  r.at(239, 319); TEST_ASSERT_EQUAL_INT(0, r.x); TEST_ASSERT_EQUAL_INT(239, r.y); r.lift();   // never off the screen
  r.t.setFix(nullptr); r.at(100, 200); TEST_ASSERT_EQUAL_INT(bx(100, 200), r.x); TEST_ASSERT_EQUAL_INT(by(100, 200), r.y);
}

// MSTouchZero.h: the controller took its zero while the panel was dark; it is asked for a new one once the screen is lit
static void quiet(Rig& r, int ms) { for (int t = 0; t < ms; t += r.period) r.none(); }
void test_a_new_zero_is_taken_when_nobody_touches() {
  Rig r(Wire, 20);
  Wire.off[4] = -60;
  quiet(r, 1400); TEST_ASSERT_EQUAL_INT(0, Wire.opened); TEST_ASSERT_EQUAL_INT(0, Wire.zeroed);
  quiet(r, 600);
  TEST_ASSERT_TRUE(r.t.zero().done()); TEST_ASSERT_EQUAL_INT(1, Wire.zeroed); TEST_ASSERT_FALSE(Wire.open);
  TEST_ASSERT_EQUAL_INT(60, r.t.zero().seen().before); TEST_ASSERT_FALSE(r.t.zero().seen().shifted);
  TEST_ASSERT_EQUAL_UINT8(16, r.t.zero().seen().id[3]);
  r.at(150, 20); TEST_ASSERT_EQUAL_INT(bx(150, 20), r.x); TEST_ASSERT_EQUAL_INT(by(150, 20), r.y);   // small: the correction stays
  r.lift(); quiet(r, 5000); TEST_ASSERT_EQUAL_INT(1, Wire.zeroed);                                  // once, not again and again
  r.t.reset(false); quiet(r, 2200); TEST_ASSERT_EQUAL_INT(2, Wire.zeroed);                          // each start of the controller has its own
}
void test_a_zero_that_was_far_off_takes_the_correction_with_it() {
  Rig r(Wire, 20);
  Wire.off[7] = 130;
  r.at(150, 20); TEST_ASSERT_EQUAL_INT(by(150, 20), r.y); r.lift();
  quiet(r, 2200);
  TEST_ASSERT_EQUAL_INT(130, r.t.zero().seen().before); TEST_ASSERT_TRUE(r.t.zero().plain());
  r.at(150, 20); TEST_ASSERT_EQUAL_INT(299, r.x); TEST_ASSERT_EQUAL_INT(150, r.y); r.lift();
  r.t.reset(false); TEST_ASSERT_FALSE(r.t.zero().plain());                                          // dark again until the next one
}
void test_the_new_zero_waits_for_the_finger() {
  Rig r(Wire, 20);
  for (int i = 0; i < 6; i++) { for (int k = 0; k < 6; k++) { r.at(100, 200); TEST_ASSERT_TRUE(r.down); } quiet(r, 700); }   // typing: every tap arrives
  TEST_ASSERT_EQUAL_INT(0, Wire.opened + Wire.zeroed);
  quiet(r, 1500); TEST_ASSERT_EQUAL_INT(1, Wire.zeroed);
}
void test_a_controller_that_does_not_know_the_message_works_on() {
  Rig r(Wire, 20); Wire.deaf = true;
  quiet(r, 2500); TEST_ASSERT_TRUE(r.t.zero().done()); TEST_ASSERT_EQUAL_INT(-1, r.t.zero().seen().before);
  r.at(150, 20); TEST_ASSERT_TRUE(r.down); TEST_ASSERT_EQUAL_INT(bx(150, 20), r.x);
}
void test_a_controller_that_stays_open_is_given_up() {
  Rig r(Wire, 20); Wire.never_closes = true;
  quiet(r, 2500); TEST_ASSERT_TRUE(r.t.zero().lost()); TEST_ASSERT_FALSE(r.t.zero().plain());
  Wire.open = false; Wire.never_closes = false; r.t.reset(false);                                   // the reset the caller does
  TEST_ASSERT_FALSE(r.t.zero().lost()); quiet(r, 3000); TEST_ASSERT_EQUAL_INT(1, Wire.opened);       // and not tried again
  r.at(150, 20); TEST_ASSERT_TRUE(r.down);
}
void test_a_finger_that_lands_meanwhile_makes_it_start_over() {
  Rig r(Wire, 20);
  while (!Wire.opened) r.none();
  Wire.off[3] = 90; r.step(); r.step(); r.step(); Wire.off[3] = 180;      // a finger growing, seen as sensors only
  for (int i = 0; i < 12; i++) r.at(100, 200);                            // and now as a touch
  TEST_ASSERT_EQUAL_INT(0, Wire.zeroed); TEST_ASSERT_FALSE(Wire.open); TEST_ASSERT_TRUE(r.down);
  TEST_ASSERT_FALSE(r.t.zero().done());
  Wire.off[3] = 0; r.lift(); quiet(r, 2200);
  TEST_ASSERT_EQUAL_INT(1, Wire.zeroed); TEST_ASSERT_FALSE(r.t.zero().seen().shifted);
}
void test_every_wake_decides_anew() {   // screen sleep and wake: the controller starts in the dark again
  Rig r(Wire, 20);
  int want[4] = { 140, 12, 180, 0 };
  for (int far : want) {
    r.t.reset(false); Wire.off[9] = -far; quiet(r, 2300);
    TEST_ASSERT_EQUAL_INT(far, r.t.zero().seen().before); TEST_ASSERT_EQUAL(far > 100, r.t.zero().plain());
    r.at(150, 20); TEST_ASSERT_EQUAL_INT(far > 100 ? 150 : by(150, 20), r.y); r.lift();   // never both, never neither
  }
  // woken by a finger that stays: nothing until it is gone
  r.t.reset(false); int z = Wire.zeroed; for (int i = 0; i < 200; i++) r.at(60, 150);
  TEST_ASSERT_EQUAL_INT(z, Wire.zeroed); r.lift(); quiet(r, 2300); TEST_ASSERT_EQUAL_INT(z + 1, Wire.zeroed);
}
void test_the_new_zero_can_be_switched_off() {
  Rig r(Wire, 20); r.t.setZero(false); quiet(r, 4000); TEST_ASSERT_EQUAL_INT(0, Wire.opened + Wire.zeroed);
  r.t.setZero(true); quiet(r, 2200); TEST_ASSERT_EQUAL_INT(1, Wire.zeroed);
}

void test_rate() {
  TEST_ASSERT_TRUE(file("src/ui/MSUI.cpp").find("#ifdef MS_TOUCH_ON_BOARD_I2C\n  TOUCH.startTask(20);") != std::string::npos);
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_corners_edges_rows_every_rotation);
  RUN_TEST(test_every_row_and_column_answers);
  RUN_TEST(test_the_middle_of_the_screen_moves_little);
  RUN_TEST(test_the_measured_presses_land_closer);
  RUN_TEST(test_backspace_sideways_answers_where_it_is_pressed);
  RUN_TEST(test_a_press_beside_a_button_counts_for_the_nearest);
  RUN_TEST(test_a_drag_follows_the_finger);
  RUN_TEST(test_a_flick_is_not_held_back);
  RUN_TEST(test_a_second_finger_counts_when_it_stays);
  RUN_TEST(test_each_press_starts_new);
  RUN_TEST(test_the_last_press_is_kept_as_the_panel_sent_it);
  RUN_TEST(test_a_correction_is_only_there_while_it_is_tried);
  RUN_TEST(test_a_new_zero_is_taken_when_nobody_touches);
  RUN_TEST(test_a_zero_that_was_far_off_takes_the_correction_with_it);
  RUN_TEST(test_the_new_zero_waits_for_the_finger);
  RUN_TEST(test_a_controller_that_does_not_know_the_message_works_on);
  RUN_TEST(test_a_controller_that_stays_open_is_given_up);
  RUN_TEST(test_a_finger_that_lands_meanwhile_makes_it_start_over);
  RUN_TEST(test_every_wake_decides_anew);
  RUN_TEST(test_the_new_zero_can_be_switched_off);
  RUN_TEST(test_rate);
  return UNITY_END();
}
