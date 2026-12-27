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
void setUp() {}
void tearDown() {}

static void press_at(Rig& r, int rot, int ux, int uy, bool wander) {
  int rx, ry, gx, gy; ui_to_glass(rot, ux, uy, rx, ry);
  char why[64]; snprintf(why, sizeof(why), "rotation %d, point %d,%d%s", rot, ux, uy, wander ? ", wandering" : "");
  int far_y = ry > 160 ? ry - 60 : ry + 60;
  for (int i = 0; i < 8; i++) {
    bool jump = wander && (i == 2 || i == 5 || i == 7);   // the last report before the lift is a wrong one too
    int roll = wander && i > 3 ? 6 : 0;
    r.at(jump ? rx : constrain(rx + roll, 0, 239), jump ? far_y : ry, jump ? 1 : 0);
    to_ui(rot, r.x, r.y, gx, gy);
    TEST_ASSERT_TRUE_MESSAGE(r.down, why);
    TEST_ASSERT_EQUAL_INT_MESSAGE(ux, gx, why); TEST_ASSERT_EQUAL_INT_MESSAGE(uy, gy, why);
  }
  r.none();                                                // one empty report is bridged at the same place
  to_ui(rot, r.x, r.y, gx, gy);
  TEST_ASSERT_EQUAL_INT_MESSAGE(ux, gx, why); TEST_ASSERT_EQUAL_INT_MESSAGE(uy, gy, why);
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

void test_every_row_and_column_answers() {
  Rig r(Wire, 20);
  for (int ry = 0; ry < 320; ry++) { TEST_ASSERT_TRUE(r.at(120, ry)); TEST_ASSERT_EQUAL_INT(319 - ry, r.x); r.lift(); }
  for (int rx = 0; rx < 240; rx++) { TEST_ASSERT_TRUE(r.at(rx, 160)); TEST_ASSERT_EQUAL_INT(rx, r.y); r.lift(); }
}

void test_a_drag_follows_the_finger() {
  Rig r(Wire, 20);
  for (int v : { 1, 4, 10, 25, 29 }) {
    int d = 0;
    r.at(20, 20);
    for (; d + v < 250; ) { d += v; r.at(20, 20 + d); if (d > MSTouchHold::SLOP) TEST_ASSERT_EQUAL_INT(299 - d, r.x); }
    r.lift();
  }
}

void test_a_flick_is_not_held_back() {
  Rig r(Wire, 20);
  for (int v : { 35, 45, 60 }) {
    r.at(120, 300);
    r.at(120, 300 - v);
    r.at(120, 300 - 2 * v);
    TEST_ASSERT_EQUAL_INT_MESSAGE(19 + 2 * v, r.x, "the second report of a flick counts");
    r.lift();
  }
}

void test_a_second_finger_counts_when_it_stays() {
  Rig r(Wire, 20);
  r.at(40, 40, 0); r.at(40, 40, 0);
  r.at(200, 250, 1); r.at(200, 250, 1); TEST_ASSERT_EQUAL_INT(279, r.x);
  r.at(200, 250, 1); TEST_ASSERT_EQUAL_INT(69, r.x); TEST_ASSERT_EQUAL_INT(200, r.y);
}

void test_each_press_starts_new() {
  Rig r(Wire, 20);
  r.at(40, 40); r.lift();
  r.at(200, 250, 1); TEST_ASSERT_EQUAL_INT(69, r.x); TEST_ASSERT_EQUAL_INT(200, r.y);
}

void test_the_last_press_is_kept_as_the_panel_sent_it() {   // the touch test reads it (MSTapTest.h)
  Rig r(Wire, 20);
  r.at(40, 50); r.at(43, 48); r.at(41, 120, 1); r.lift();
  MSTouch::Tap t = r.t.lastTap();
  TEST_ASSERT_EQUAL_INT(40, t.fx); TEST_ASSERT_EQUAL_INT(50, t.fy); TEST_ASSERT_EQUAL_INT(41, t.lx); TEST_ASSERT_EQUAL_INT(120, t.ly);
  TEST_ASSERT_EQUAL_INT(40, t.x0); TEST_ASSERT_EQUAL_INT(43, t.x1); TEST_ASSERT_EQUAL_INT(48, t.y0); TEST_ASSERT_EQUAL_INT(120, t.y1);
  TEST_ASSERT_EQUAL_INT(3, t.reports);
  r.at(200, 10); TEST_ASSERT_EQUAL_INT(200, r.t.lastTap().x0); TEST_ASSERT_EQUAL_INT(1, r.t.lastTap().reports);
}

void test_a_correction_is_only_there_while_it_is_tried() {
  Rig r(Wire, 20);
  const float m[6] = { 0, -1.1f, 330, 1.2f, 0, -4 };
  r.t.setFix(m); r.at(100, 100); TEST_ASSERT_EQUAL_INT(220, r.x); TEST_ASSERT_EQUAL_INT(116, r.y); r.lift();
  r.at(239, 319); TEST_ASSERT_EQUAL_INT(0, r.x); TEST_ASSERT_EQUAL_INT(239, r.y); r.lift();   // never off the screen
  r.t.setFix(nullptr); r.at(100, 100); TEST_ASSERT_EQUAL_INT(219, r.x); TEST_ASSERT_EQUAL_INT(100, r.y);
}

void test_rate() {
  TEST_ASSERT_TRUE(file("src/ui/MSUI.cpp").find("#ifdef MS_TOUCH_ON_BOARD_I2C\n  TOUCH.startTask(20);") != std::string::npos);
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_corners_edges_rows_every_rotation);
  RUN_TEST(test_every_row_and_column_answers);
  RUN_TEST(test_a_drag_follows_the_finger);
  RUN_TEST(test_a_flick_is_not_held_back);
  RUN_TEST(test_a_second_finger_counts_when_it_stays);
  RUN_TEST(test_each_press_starts_new);
  RUN_TEST(test_the_last_press_is_kept_as_the_panel_sent_it);
  RUN_TEST(test_a_correction_is_only_there_while_it_is_tried);
  RUN_TEST(test_rate);
  return UNITY_END();
}
