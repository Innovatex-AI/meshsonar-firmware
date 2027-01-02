// Native tests: crossing a region border (src/net/MSRegionWatch.h).
#include <unity.h>
#include "MSRegionWatch.h"
void setUp() {} void tearDown() {}
void test_first_fix_is_quiet() { MSRegionWatch w; TEST_ASSERT_FALSE(w.feed("CMH", 40, -83, 1000)); TEST_ASSERT_EQUAL_STRING("CMH", w.cur); }
void test_border_does_not_flip() {
  MSRegionWatch w; w.set("CMH");
  for (int i = 0; i < 600; i++) TEST_ASSERT_FALSE(w.feed(i % 20 < 10 ? "CMH" : "DAY", 39.9, -83.6 - (i % 20) * 0.0002, i * 1000));
  TEST_ASSERT_EQUAL_STRING("CMH", w.cur);
}
void test_sixty_seconds() {
  MSRegionWatch w; w.set("CMH");
  for (int i = 0; i < 60; i++) TEST_ASSERT_FALSE(w.feed("DAY", 39.9, -83.7, i * 1000));
  TEST_ASSERT_TRUE(w.feed("DAY", 39.9, -83.7, 60000)); TEST_ASSERT_EQUAL_STRING("DAY", w.cur);
  TEST_ASSERT_FALSE(w.feed("DAY", 39.9, -83.7, 62000));
}
void test_two_km() {
  MSRegionWatch w; w.set("CMH");
  TEST_ASSERT_FALSE(w.feed("DAY", 39.9, -83.700, 0)); TEST_ASSERT_FALSE(w.feed("DAY", 39.9, -83.715, 20000));
  TEST_ASSERT_TRUE(w.feed("DAY", 39.9, -83.725, 30000));
}
void test_third_region_and_nowhere() {
  MSRegionWatch w; w.set("CMH");
  w.feed("DAY", 39.9, -83.7, 0); w.feed("CVG", 39.9, -83.7, 59000);
  TEST_ASSERT_FALSE(w.feed("CVG", 39.9, -83.7, 61000));
  TEST_ASSERT_FALSE(w.feed("", 39.9, -83.7, 200000)); TEST_ASSERT_FALSE(w.feed("CVG", 39.9, -83.7, 201000));
  TEST_ASSERT_EQUAL_STRING("CMH", w.cur);
}
void test_clock_wraps() { MSRegionWatch w; w.set("CMH"); w.feed("DAY", 1, 1, 0xFFFFFF00u); TEST_ASSERT_TRUE(w.feed("DAY", 1, 1, 60000)); }
int main() {
  UNITY_BEGIN();
  RUN_TEST(test_first_fix_is_quiet); RUN_TEST(test_border_does_not_flip); RUN_TEST(test_sixty_seconds); RUN_TEST(test_two_km); RUN_TEST(test_third_region_and_nowhere); RUN_TEST(test_clock_wraps);
  return UNITY_END();
}
