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
  Rig r(Wire, 20); r.t.setTurn(0);
  for (int shift : { 19, 22, 25, 28 })   // measured sideways 2026-12-28: 36 at 120, 19 at 197, so about 25 here
    for (int ry : { 30, 35, 40, 45 }) {
      r.at(172 + shift, ry); TEST_ASSERT_INT_WITHIN(15, 172, r.y); r.lift();   // the key reaches 20 each way
    }
  r.at(172 + 25, 33); TEST_ASSERT_INT_WITHIN(6, 172, r.y);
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

// MSTouchSense.h: the touch test reads the controller's settings and what its sensors feel at a press
static void idle(Rig& r, int ms) { for (int t = 0; t < ms; t += r.period) r.none(); }
static int16_t ram_[20 * MSTouchSense::WORDS];
static void fill_settings() {
  uint16_t sum = 0;
  for (int i = 0; i < 202; i++) Wire.set[i] = (uint8_t)(i * 7 + 3);
  Wire.set[0] = 12; Wire.set[1] = 10; Wire.set[2] = 14; Wire.set[3] = 12;
  for (int i = 0; i < 202; i += 2) sum += Wire.set[i] | Wire.set[i + 1] << 8;
  sum = -sum; Wire.set[202] = sum; Wire.set[203] = sum >> 8;
}
void test_the_controller_is_left_alone_without_the_test() {
  Rig r(Wire, 20); idle(r, 5000);
  for (int k = 0; k < 20; k++) { for (int i = 0; i < 30; i++) r.at(100, 200); r.lift(); }
  r.t.reset(false); idle(r, 5000); TEST_ASSERT_EQUAL_INT(0, Wire.opened);
}
void test_the_settings_are_read_whole() {
  Rig r(Wire, 20); fill_settings();
  r.t.senseRoom(ram_); r.t.senseAsk(1); idle(r, 800);
  TEST_ASSERT_TRUE(r.t.sense().got()); TEST_ASSERT_TRUE(r.t.sense().ok()); TEST_ASSERT_FALSE(Wire.open);
  TEST_ASSERT_EQUAL_UINT8_ARRAY(Wire.set, r.t.sense().bytes(), 204); TEST_ASSERT_EQUAL_UINT16(0x0224, r.t.sense().version());
  Wire.set[100] ^= 1; r.t.senseRoom(ram_); r.t.senseAsk(1); idle(r, 800); TEST_ASSERT_TRUE(r.t.sense().got()); TEST_ASSERT_FALSE(r.t.sense().ok());   // torn: not taken
}
void test_a_held_press_reads_the_memory_and_stays_one_press() {
  Rig r(Wire, 20); fill_settings(); for (int i = 0; i < 0x1E00; i++) Wire.ram[i] = (uint8_t)(i * 5); Wire.ram[4] = 0x24; Wire.ram[5] = 0x02; r.t.senseRoom(ram_); r.t.senseAsk(1); idle(r, 800);
  for (int i = 0; i < 12; i++) Wire.feel[i] = 100 * i - 300;
  r.t.senseAsk(2, 0); idle(r, 100); TEST_ASSERT_FALSE(r.t.sense().got());
  int x = 0, y = 0, took = 0;
  for (int i = 0; i < 40; i++) {
    r.at(100, 200); TEST_ASSERT_TRUE_MESSAGE(r.down, "never a lift while the finger is there");
    if (i == 0) { x = r.x; y = r.y; } TEST_ASSERT_EQUAL_INT(x, r.x); TEST_ASSERT_EQUAL_INT(y, r.y);
    if (!r.t.sense().got()) took++;
  }
  printf("a cross is held for %d ms\n", took * 20); TEST_ASSERT_TRUE(took < 30);
  TEST_ASSERT_TRUE(r.t.sense().got()); TEST_ASSERT_FALSE(Wire.open);
  const MSTouchSense::Press p = r.t.sense().last();
  TEST_ASSERT_TRUE(p.ok); TEST_ASSERT_EQUAL_INT(100, p.rx); TEST_ASSERT_EQUAL_INT(200, p.ry);
  const int16_t *q = ram_, *m = ram_ + MSTouchSense::WORDS;
  for (int i = 0; i < MSTouchSense::WORDS; i++) {
    const int k = i - (0x91D8 - MSTouchSense::RAM) / 2; const int16_t w = (int16_t)(Wire.ram[2 * i] | Wire.ram[2 * i + 1] << 8);
    if (k >= 0 && k < 12) { TEST_ASSERT_EQUAL_INT(0, q[i]); TEST_ASSERT_EQUAL_INT(100 * k - 300, m[i]); } else { TEST_ASSERT_EQUAL_INT(w, q[i]); TEST_ASSERT_EQUAL_INT(w, m[i]); }
  }
  int n = Wire.opened; r.t.senseAsk(2, 1);
  for (int i = 0; i < 40; i++) r.at(100, 200);
  TEST_ASSERT_EQUAL_INT_MESSAGE(n, Wire.opened, "the same finger is not the next press");
  r.lift(); for (int i = 0; i < 40; i++) r.at(30, 40);
  TEST_ASSERT_TRUE(r.t.sense().got()); TEST_ASSERT_EQUAL_INT(30, r.t.sense().last().rx);
}
void test_a_press_that_ends_too_soon_does_not_count() {
  Rig r(Wire, 20); fill_settings(); r.t.senseRoom(ram_); r.t.senseAsk(1); idle(r, 800); r.t.senseAsk(2, 0); r.none(); r.none();
  for (int i = 0; i < 3; i++) r.at(100, 200); r.lift(); idle(r, 400); TEST_ASSERT_FALSE(r.t.sense().got());   // a short tap: not even asked
  int n = Wire.opened;
  for (int i = 0; i < 30 && Wire.opened == n; i++) r.at(100, 200);
  idle(r, 800); TEST_ASSERT_TRUE(r.t.sense().got()); TEST_ASSERT_FALSE(r.t.sense().last().ok); TEST_ASSERT_FALSE(r.down);   // lifted while it was read
}
void test_the_test_is_closed_while_the_memory_is_read() {   // nothing may be written after the room is gone
  Rig r(Wire, 20); fill_settings(); for (auto& b : Wire.ram) b = 0x11;
  for (int stop = 1; stop < 32; stop++) {
    memset(ram_, 0, sizeof(ram_)); r.t.senseRoom(ram_); r.t.senseAsk(1); idle(r, 20 * stop);
    r.t.senseAsk(0); r.t.senseRoom(nullptr); memset(ram_, 0, sizeof(ram_)); idle(r, 800);
    for (int16_t v : ram_) TEST_ASSERT_EQUAL_INT(0, v);
    TEST_ASSERT_FALSE(Wire.open); r.at(150, 20); TEST_ASSERT_TRUE(r.down); r.lift();
  }
}
// 19 presses at the crosses on a panel of 6 rows, each with a sensor that is wide on the left and one that is wide on the right
static float work_[MSTouchSense::WORK]; static MSTouchSense::Press gave_[19];
static void leftovers() {   // what else is in the memory: return addresses, counters, small changes, places of this and the last touch
  const int W = MSTouchSense::WORDS;
  for (int p = 0; p < 20; p++) for (int i = 0; i < W; i++) {
    int16_t& v = ram_[p * W + i]; const int what = i % 97;
    v = what < 40 ? 0 : what < 60 ? i % 40 : what < 70 ? rand() % 40 : what < 80 ? (rand() % 3 ? 0x80 : 0x9B00 + 4 * (rand() % 90) - 65536) : what < 85 ? rand() % 65536 - 32768 : 12;
  }
  for (int i = 0; i < 40; i++) for (int p = 1; p < 20; p++) ram_[p * W + 2600 + i] = i % 4 == 0 ? gave_[p - 1].rx * 2 : i % 4 == 1 ? gave_[p - 1].ry * 2 : i % 4 == 2 ? 240 : 0;
}
static void feel(int at, int apart, float strong, int zero) {
  const int W = MSTouchSense::WORDS;
  for (int i = 0; i < 12; i++) ram_[at + i * apart] = zero * (i + 1) + rand() % 20 - 10;
  for (int p = 1; p < 20; p++) for (int i = 0; i < 12; i++) {
    const float row = (gave_[p - 1].ry + 0.5f) / 53.33f - (i % 6 + 0.5f), share = 0.19f + 0.62f * gave_[p - 1].rx / 240, press = 0.7f + (p * 7 % 10) / 15.0f;
    ram_[p * W + at + i * apart] = ram_[at + i * apart] + (int16_t)(strong * press * expf(-row * row * 1.4f) * (i < 6 ? 1 - share : share)) + rand() % 20 - 10;
  }
}
void test_the_sensors_are_found_wherever_they_are() {
  srand(5); const int W = MSTouchSense::WORDS;
  for (int i = 0; i < 19; i++) { gave_[i].rx = i % 3 * 105 + 5 + rand() % 15; gave_[i].ry = i / 3 * 48 + 6 + rand() % 20; }
  for (float strong : { 4000.0f, 1000.0f, 400.0f }) for (int zero : { 0, -900 }) for (int apart : { 1, 2 }) for (int at : { 4, 236, 1201, 2747, W - 14 * apart }) {
    leftovers(); feel(at, apart, strong, zero);
    const MSTouchSense::Found f = MSTouchSense::find(ram_, 19, gave_, work_);
    TEST_ASSERT_INT_WITHIN_MESSAGE(2 * apart, at, f.at, "the code carries two numbers more on each side"); TEST_ASSERT_EQUAL_INT(apart, f.apart); TEST_ASSERT_TRUE(f.off < 60);
  }
  leftovers(); TEST_ASSERT_TRUE_MESSAGE(MSTouchSense::find(ram_, 19, gave_, work_).off > 60, "no sensors: nothing fits");
  memset(ram_, 0, sizeof(ram_)); TEST_ASSERT_EQUAL_INT(-1, MSTouchSense::find(ram_, 19, gave_, work_).at);
}
void test_a_controller_that_cannot_be_opened_or_closed() {
  { Rig r(Wire, 20); Wire.deaf = true; r.t.senseAsk(1); idle(r, 800); TEST_ASSERT_TRUE(r.t.sense().got()); TEST_ASSERT_FALSE(r.t.sense().ok());
    r.at(150, 20); TEST_ASSERT_TRUE(r.down); TEST_ASSERT_EQUAL_INT(bx(150, 20), r.x); }
  Wire = TwoWire(); fill_settings();
  Rig r(Wire, 20); Wire.never_closes = true; r.t.senseAsk(1); idle(r, 600); TEST_ASSERT_TRUE(r.t.sense().lost());
  Wire.open = false; Wire.never_closes = false; r.t.reset(false); TEST_ASSERT_FALSE(r.t.sense().lost());                // the reset the caller does
  r.at(150, 20); TEST_ASSERT_TRUE(r.down);
}
void test_the_code_holds_every_number() {
  int16_t quiet[16], seen[16]; for (int i = 0; i < 16; i++) { quiet[i] = 4 * i - 30; seen[i] = i & 1 ? -400 * i : 500 * i; }
  fill_settings(); static MSTouchCode c; c.start(2, 4, 28, 3, 19, 0x0248, Wire.set, 0x9234, quiet);
  MSTouchSense::Press p = {}; p.rx = 238; p.ry = 317; p.ok = true;
  for (int i = 0; i < 19; i++) c.press(239 - i, 319 - i, p, seen);
  c.finish();
  TEST_ASSERT_EQUAL_INT(MSTouchCode::MAX, c.n); TEST_ASSERT_TRUE_MESSAGE(MSTouchCode::PART <= 331, "69 squares hold 331 bytes");
  uint8_t one[MSTouchCode::PART], two[MSTouchCode::PART], whole[MSTouchCode::MAX];   // the two pages together are the whole code
  const int n1 = c.part(0, one), n2 = c.part(1, two);
  TEST_ASSERT_EQUAL_INT(MSTouchCode::MAX + 6, n1 + n2); TEST_ASSERT_EQUAL_HEX8(0x21, one[2]); TEST_ASSERT_EQUAL_HEX8(0x22, two[2]);
  memcpy(whole, one + 3, n1 - 3); memcpy(whole + n1 - 3, two + 3, n2 - 3);
  TEST_ASSERT_EQUAL_MEMORY(c.b, whole, c.n);
  TEST_ASSERT_EQUAL_UINT16(0, MSTouchCode::crc(c.b, c.n));
  const uint8_t* b = c.b + MSTouchCode::HEAD + 2 * MSTouchCode::EACH; int at = 0;
  auto get = [&](int k) { int v = 0; while (k--) { v = v << 1 | (b[at >> 3] >> (7 - (at & 7)) & 1); at++; } return v; };
  TEST_ASSERT_EQUAL_INT(237, get(9)); TEST_ASSERT_EQUAL_INT(317, get(9)); TEST_ASSERT_EQUAL_INT(238, get(9)); TEST_ASSERT_EQUAL_INT(317, get(9));
  TEST_ASSERT_EQUAL_INT(1, get(1)); get(3);
  for (int i = 0; i < 16; i++) { int v = get(12); if (v > 2047) v -= 4096; TEST_ASSERT_EQUAL_INT(seen[i] / 4, v); }
}

void test_rate() {
  TEST_ASSERT_TRUE(file("src/ui/MSUI.cpp").find("#ifdef MS_TOUCH_ON_BOARD_I2C\n  TOUCH.startTask(20);") != std::string::npos);
}

// The first touch test made sideways (2.4.26, 2026-12-28): the cross on the screen, and what the panel reported (portrait pixels)
static const int SIDE[19][4] = {
    { 160, 120, 129, 140 }, { 12, 9, 21, 300 }, { 160, 9, 24, 158 }, { 307, 9, 62, 22 }, { 12, 42, 59, 297 },
    { 160, 42, 46, 151 }, { 307, 42, 97, 18 }, { 12, 120, 138, 293 }, { 307, 120, 156, 21 }, { 12, 197, 213, 306 },
    { 160, 197, 195, 154 }, { 307, 197, 216, 18 }, { 12, 230, 238, 309 }, { 160, 230, 219, 161 }, { 307, 230, 239, 10 },
    { 240, 9, 26, 80 }, { 240, 42, 54, 80 }, { 240, 230, 217, 75 }, { 80, 230, 220, 242 } };
void test_held_sideways_the_measured_presses_land_closer() {
  Rig r(Wire, 20);
  float upright = 0, side = 0, most = 0;
  for (auto& p : SIDE) for (int turn : { 1, 0 }) {
    r.t.setTurn(turn); r.at(p[2], p[3]);
    const float d = hypotf(r.x - p[0], r.y - p[1]); r.lift();
    if (turn) upright += d; else { side += d; if (d > most) most = d; }
  }
  printf("sideways %.1f -> %.1f, at most %.0f\n", upright / 19, side / 19, most);
  TEST_ASSERT_TRUE(upright / 19 > 15); TEST_ASSERT_TRUE(side / 19 < 12); TEST_ASSERT_TRUE(most < 22);
}
void test_sideways_every_place_answers() {   // both ways round: never backwards, no gap wider than 2, all four edges are reached
  for (int turn : { 0, 2 }) {
    float x, y, last;
    for (int ry : { 0, 30, 60, 90, 160, 250, 319 }) { last = -1; for (int rx = 0; rx < 240; rx++) { MSTouchEdge::side(rx, ry, turn == 2, x, y); TEST_ASSERT_TRUE(x >= last && (rx == 0 || x - last <= 2.1f)); if (rx == 0) TEST_ASSERT_EQUAL_FLOAT(0, x); last = x; } TEST_ASSERT_EQUAL_FLOAT(239, last); }
    for (int rx : { 0, 60, 120, 200, 239 }) { last = -1; for (int ry = 0; ry < 320; ry++) { MSTouchEdge::side(rx, ry, turn == 2, x, y); TEST_ASSERT_TRUE(y >= last && (ry == 0 || y - last <= 2)); if (ry == 0) TEST_ASSERT_EQUAL_FLOAT(0, y); last = y; } TEST_ASSERT_EQUAL_FLOAT(319, last); }
  }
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
  RUN_TEST(test_the_controller_is_left_alone_without_the_test);
  RUN_TEST(test_the_settings_are_read_whole);
  RUN_TEST(test_a_held_press_reads_the_memory_and_stays_one_press);
  RUN_TEST(test_a_press_that_ends_too_soon_does_not_count);
  RUN_TEST(test_the_test_is_closed_while_the_memory_is_read);
  RUN_TEST(test_the_sensors_are_found_wherever_they_are);
  RUN_TEST(test_a_controller_that_cannot_be_opened_or_closed);
  RUN_TEST(test_the_code_holds_every_number);
  RUN_TEST(test_rate);
  RUN_TEST(test_held_sideways_the_measured_presses_land_closer);
  RUN_TEST(test_sideways_every_place_answers);
  return UNITY_END();
}
