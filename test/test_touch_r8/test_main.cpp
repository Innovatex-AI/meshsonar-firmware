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
void setUp() {}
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

void test_rate() {
  TEST_ASSERT_TRUE(file("src/ui/MSUI.cpp").find("#ifdef MS_TOUCH_ON_BOARD_I2C\n  TOUCH.startTask(20);") != std::string::npos);
}

// A controller that knows its setup write (0x5A to 0x5A) and Heltec's maintenance mode, as it is kept in Heltec's library
struct Chip { int setups; bool direct; int stored; uint8_t cfg[204]; bool broken; };
static Chip chip;
static void chip_heard(const uint8_t* d, int n) {
  if (n == 2 && d[0] == 0x5A && d[1] == 0x5A) { chip.setups++; return; }
  if (n <= 2) return;                                             // a register to read from
  static const uint8_t ENTER[] = { 0x42, 0xBD, 0x28, 0x35, 0xC1, 0x00, 0x35, 0xAE }, LEAVE[] = { 0x00, 0x03, 0x05 };
  if (n == 8 && !memcmp(d, ENTER, 8)) chip.direct = true;
  else if (n == 3 && !memcmp(d, LEAVE, 3)) chip.direct = false;
  else chip.stored++;                                             // anything else would change the controller
}
static bool chip_answer(const uint8_t* reg, int regn, uint8_t* out, int n) {
  if (regn != 2 || !chip.direct) return false;
  int a = reg[0] << 8 | reg[1]; memset(out, 0, n);
  if (a == 1) { out[0] = 0x5C; out[2] = 1; }
  if (a == 0x8000) { const uint8_t h[12] = { 0x08, 0x80, 0x36, 0x35, 0x24, 0x02, 0, 0, 0x4B, 0x4E, 0x4C, 0x54 }; memcpy(out, h, n); }
  if (a >= 0x9E00 && a + n <= 0x9E00 + 204) memcpy(out, chip.cfg + (a - 0x9E00), n);
  if (chip.broken) out[0] ^= 1;
  return true;
}
static void chip_on() {
  chip = {}; chip.cfg[106] = 0x5C;
  uint32_t id = 5u << 9 | 0x12; memcpy(chip.cfg, &id, 3); chip.cfg[3] = 5 << 2;
  uint16_t s = 0; for (int i = 0; i < 202; i += 2) s += chip.cfg[i] | chip.cfg[i + 1] << 8;
  s = -s; memcpy(chip.cfg + 202, &s, 2);
  Wire.heard = chip_heard; Wire.answer = chip_answer;
}
static void chip_off() { Wire.heard = nullptr; Wire.answer = nullptr; }

void test_the_setup_write_goes_out_after_every_reset() {
  chip_on(); Rig r(Wire, 20);
  r.t.reset(false); r.at(100, 200); r.lift();
  TEST_ASSERT_EQUAL_INT(0, chip.setups);                          // not asked for: nothing is written, ever
  TEST_ASSERT_FALSE(r.t.setupOk());
  r.t.setMode(MSTouch::SETUP, false);
  for (int i = 1; i < 5; i++) { r.t.reset(false); TEST_ASSERT_EQUAL_INT(i, chip.setups); TEST_ASSERT_TRUE(r.t.setupOk()); }
  r.t.setMode(0, false); r.t.reset(false);
  TEST_ASSERT_EQUAL_INT(4, chip.setups); TEST_ASSERT_FALSE(r.t.setupOk()); TEST_ASSERT_EQUAL_INT(0, chip.stored);
  chip_off();
}

void test_plain_means_the_panels_own_pixels() {
  Rig r(Wire, 20); r.t.setMode(MSTouch::PLAIN, false);
  for (int rx = 0; rx < 240; rx += 17) for (int ry = 0; ry < 320; ry += 13) { r.at(rx, ry); TEST_ASSERT_EQUAL_INT(319 - ry, r.x); TEST_ASSERT_EQUAL_INT(rx, r.y); r.lift(); }
  r.t.setMode(0, false); r.at(100, 30); TEST_ASSERT_EQUAL_INT(bx(100, 30), r.x);
}

void test_the_chips_version_is_only_read() {
  chip_on(); Rig r(Wire, 20);
  MSTouch::Chip c = r.t.readChip();
  TEST_ASSERT_TRUE(c.ok); TEST_ASSERT_EQUAL_HEX16(0x0224, c.boot); TEST_ASSERT_EQUAL_INT(5, c.cfg);
  TEST_ASSERT_EQUAL_HEX16(5, c.vendor); TEST_ASSERT_EQUAL_HEX16(0x12, c.project);
  TEST_ASSERT_FALSE(chip.direct); TEST_ASSERT_EQUAL_INT(0, chip.stored);   // back to normal, nothing stored
  TEST_ASSERT_TRUE(r.at(100, 200)); r.lift();
  chip.broken = true; c = r.t.readChip();
  TEST_ASSERT_FALSE(c.ok); TEST_ASSERT_FALSE(chip.direct); TEST_ASSERT_EQUAL_INT(0, chip.stored);
  chip_off();
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_corners_edges_rows_every_rotation);
  RUN_TEST(test_every_row_and_column_answers);
  RUN_TEST(test_the_middle_of_the_screen_moves_little);
  RUN_TEST(test_the_measured_presses_land_closer);
  RUN_TEST(test_a_press_beside_a_button_counts_for_the_nearest);
  RUN_TEST(test_a_drag_follows_the_finger);
  RUN_TEST(test_a_flick_is_not_held_back);
  RUN_TEST(test_a_second_finger_counts_when_it_stays);
  RUN_TEST(test_each_press_starts_new);
  RUN_TEST(test_the_last_press_is_kept_as_the_panel_sent_it);
  RUN_TEST(test_a_correction_is_only_there_while_it_is_tried);
  RUN_TEST(test_the_setup_write_goes_out_after_every_reset);
  RUN_TEST(test_plain_means_the_panels_own_pixels);
  RUN_TEST(test_the_chips_version_is_only_read);
  RUN_TEST(test_rate);
  return UNITY_END();
}
