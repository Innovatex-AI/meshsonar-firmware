// The V4's touch is right as it is (Andy, 2026-12-26: "The v4 is perfect lock it down on the touch parts"). This test
// runs the real MSTouch.cpp as the V4 build compiles it and fails when any number or answer of it changes. A change
// here needs Andy's word and a run on a real V4. The V4-R8 has its own test (test_touch_r8) and its own code.
#include <unity.h>
#include "touch_host/touch_rig.h"
#include "../../src/board/MSTouch.cpp"
#ifdef MS_TOUCH_ON_BOARD_I2C
#error "this test is the V4's"
#endif
void setUp() {}
void tearDown() {}
// a long made-up day: taps, drags, dropped and torn frames, second fingers; FNV-1a over everything the screen gets
static uint32_t day(Rig& r, uint32_t seed) {
  uint32_t h = 2166136261u;
  auto rnd = [&](uint32_t n) { seed = seed * 1664525u + 1013904223u; return (seed >> 8) % n; };
  auto mix = [&](uint32_t v) { for (int i = 0; i < 4; i++) { h ^= v >> (8 * i) & 255; h *= 16777619u; } };
  for (int s = 0; s < 3; s++) {
    r.t.setSensitivity((uint8_t)s);
    for (int press = 0; press < 1500; press++) {
      int rx = rnd(240), ry = rnd(320), n = 1 + rnd(30), vx = rnd(3) ? 0 : (int)rnd(25) - 12, vy = rnd(3) ? 0 : (int)rnd(25) - 12;
      if (rnd(200) == 0) { n = 1200; vx = vy = 0; }   // something resting on the glass
      for (int i = 0; i < n; i++) {
        rx = constrain(rx + vx + (int)rnd(5) - 2, 0, 239); ry = constrain(ry + vy + (int)rnd(5) - 2, 0, 319);
        switch (rnd(24)) {
          case 0: r.set(0, 0, 0, 0, 0); break;
          case 1: r.set(1, 2, rx, ry, 0, false); break;
          case 2: r.set(1, 1, rx, ry, 0); break;
          case 3: memset(r.bus.frame, 0xFF, 16); break;
          case 4: r.set(1, 2, rnd(240), rnd(320), rnd(2)); break;
          case 5: r.set(1, 2, rx, ry, 0); r.second(rnd(240), rnd(320), 1); break;
          default: r.set(1, i ? 2 : 0, rx, ry, 0);
        }
        r.step(); mix(r.down); mix(r.x); mix(r.y);
      }
      for (int i = 0, g = 1 + rnd(20); i < g; i++) { r.none(); mix(r.down); }
    }
    mix(r.t.stuckEvents());
  }
  return h;
}

void test_bus() {
  Rig r(Wire1, 10);
  TEST_ASSERT_TRUE(r.t.isOk());
  TEST_ASSERT_EQUAL_INT(47, Wire1.sda); TEST_ASSERT_EQUAL_INT(48, Wire1.scl); TEST_ASSERT_EQUAL_UINT32(400000, Wire1.hz);
}

void test_map_every_point() {
  Rig r(Wire1, 10);
  for (int rx = 0; rx < 240; rx++) for (int ry = 0; ry < 320; ry++) {
    int x, y; r.t.map(rx, ry, x, y);
    if (x != 319 - ry || y != rx) TEST_FAIL_MESSAGE("the V4's mapping changed");
  }
}

void test_every_report_is_used_as_it_comes() {
  Rig r(Wire1, 10);
  for (int d = 0; d < 40; d++) { TEST_ASSERT_TRUE(r.at(100 + d, 200 - d)); TEST_ASSERT_EQUAL_INT(119 + d, r.x); TEST_ASSERT_EQUAL_INT(100 + d, r.y); }
}

void test_same_answers_as_2416() {
  // taken from 2.4.16 (6e15a3a), the version Andy called perfect
  const uint32_t want[3] = { 0x79DCB8F0, 0x0382499D, 0x351F8242 };
  for (uint32_t s = 0; s < 3; s++) { Rig r(Wire1, 10); TEST_ASSERT_EQUAL_HEX32(want[s], day(r, 77 + s)); }
}

void test_screen_settings() {
  std::string ui = file("src/ui/MSUI.cpp");
  TEST_ASSERT_TRUE(ui.size() > 1000);
  for (const char* w : { "#else\n  TOUCH.startTask(10);\n#endif", "lv_indev_set_scroll_limit(indev, 20);", "lv_indev_set_long_press_time(indev, 500);",
                         "lv_timer_set_period(lv_indev_get_read_timer(indev), 15);", "static const int KB_SNAP_MAX = 14;" })
    TEST_ASSERT_TRUE_MESSAGE(ui.find(w) != std::string::npos, w);
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_bus);
  RUN_TEST(test_map_every_point);
  RUN_TEST(test_every_report_is_used_as_it_comes);
  RUN_TEST(test_same_answers_as_2416);
  RUN_TEST(test_screen_settings);
  return UNITY_END();
}
