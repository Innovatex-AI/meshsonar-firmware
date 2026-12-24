// MSBleTiming: a starved Bluetooth link gets a new connection timing, a healthy one is left alone.
#include <unity.h>
#include "../../src/board/MSBleTiming.h"

void setUp() {}
void tearDown() {}

static void test_healthy_link_is_left_alone() {
  MSBleTiming t; t.linkUp(1000);
  for (uint32_t now = 1000; now < 120000; now += 10) {
    TEST_ASSERT_FALSE(t.starved(now));
    if (now % 100 == 0) t.sent();   // a frame leaves every 100 ms
  }
  TEST_ASSERT_EQUAL(0, t.changes);
}

static void test_starved_link_gets_new_timings_with_time_to_settle() {
  MSBleTiming t; t.linkUp(1000);
  uint32_t at[3]; int n = 0;
  for (uint32_t now = 1000; now < 9000 && n < 3; now += 10) if (t.starved(now)) at[n++] = now;
  TEST_ASSERT_EQUAL(3, n);
  TEST_ASSERT_TRUE(at[0] - 1000 <= 2010);
  TEST_ASSERT_TRUE(at[1] - at[0] >= MSBleTiming::SETTLE_MS && at[2] - at[1] >= MSBleTiming::SETTLE_MS);
  TEST_ASSERT_EQUAL(0, t.current);   // round the three ranges and back to the first
}

static void test_bursts_every_four_seconds_count_as_starved() {   // Andy's V4, 24 Dec 2026: 4 to 6 frames every 4 s
  MSBleTiming t; t.linkUp(0);
  uint32_t first = 0;
  for (uint32_t now = 0; now < 20000 && !first; now += 10) { if (now % 4000 < 50) t.sent(); if (t.starved(now)) first = now; }
  TEST_ASSERT_TRUE(first > 0 && first <= 2100);
}

static void test_bluetooth_goes_first_only_while_slow() {
  MSBleTiming t; t.linkUp(0);
  t.starved(0); t.starved(200); TEST_ASSERT_FALSE(t.prefer);
  t.starved(260); TEST_ASSERT_TRUE(t.prefer);
  t.sent(); t.calm(5000); TEST_ASSERT_TRUE(t.prefer);
  t.calm(10300); TEST_ASSERT_FALSE(t.prefer);
}

static void test_quiet_link_is_never_starved() {
  MSBleTiming t; t.linkUp(0);
  t.starved(10); t.sent();              // one frame, sent
  TEST_ASSERT_FALSE(t.starved(60000));  // the next frame, a minute later, has only just started to wait
}

static void test_clock_wrap() {
  MSBleTiming t; uint32_t s = 0xFFFFFF00u; t.linkUp(s);
  bool hit = false;
  for (uint32_t i = 0; i < 2500; i += 10) hit |= t.starved(s + i);
  TEST_ASSERT_TRUE(hit);
}

static void test_ranges_fit_apples_rules() {
  for (uint8_t i = 0; i < MSBleTiming::RANGES; i++) {
    MSBleTiming::Range r = MSBleTiming::range(i);
    TEST_ASSERT_TRUE(r.min >= 12 && r.min <= r.max && r.min % 12 == 0);
    TEST_ASSERT_TRUE(r.max >= r.min + 12 || (r.min == 12 && r.max == 12));
  }
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_healthy_link_is_left_alone);
  RUN_TEST(test_starved_link_gets_new_timings_with_time_to_settle);
  RUN_TEST(test_bursts_every_four_seconds_count_as_starved);
  RUN_TEST(test_bluetooth_goes_first_only_while_slow);
  RUN_TEST(test_quiet_link_is_never_starved);
  RUN_TEST(test_clock_wrap);
  RUN_TEST(test_ranges_fit_apples_rules);
  return UNITY_END();
}
