// Native tests: may a message that arrives in an open chat count as read (src/ui/MSPresence.h)
#include <unity.h>
#include "MSPresence.h"

using MSPresence::here;

void setUp() {}
void tearDown() {}

void test_nobody_since_the_start() { TEST_ASSERT_FALSE(here(true, 5000, 0)); }

void test_touched_within_30_s() {
  TEST_ASSERT_TRUE(here(true, 100000, 100000));
  TEST_ASSERT_TRUE(here(true, 130000, 100000));
  TEST_ASSERT_FALSE(here(true, 130001, 100000));
}

void test_dark_screen_is_never_read() { TEST_ASSERT_FALSE(here(false, 100001, 100000)); }

void test_next_touch_reads_it() {
  TEST_ASSERT_FALSE(here(true, 200000, 100000));   // the message came, nobody there
  TEST_ASSERT_TRUE(here(true, 260000, 259500));    // then a touch
}

void test_clock_wrap() { TEST_ASSERT_TRUE(here(true, 1000, 0xFFFFFFFFu - 5000)); }

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_nobody_since_the_start);
  RUN_TEST(test_touched_within_30_s);
  RUN_TEST(test_dark_screen_is_never_read);
  RUN_TEST(test_next_touch_reads_it);
  RUN_TEST(test_clock_wrap);
  return UNITY_END();
}
