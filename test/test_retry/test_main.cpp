// Native tests: DM retry / timeout decisions (src/ui/MSRetry.h, used by UITask::checkTimeouts and sendAttempt).
#include <unity.h>
#include "MSRetry.h"

void setUp() {}
void tearDown() {}

void test_timeout_is_estimate_plus_20_percent() {
  TEST_ASSERT_EQUAL_UINT32(0, MSRetry::timeoutFor(0));
  TEST_ASSERT_EQUAL_UINT32(6000, MSRetry::timeoutFor(5000));
  TEST_ASSERT_EQUAL_UINT32(13, MSRetry::timeoutFor(11));   // integer maths, as before (11 + 2)
}

void test_wait_until_timeout_passes() {
  TEST_ASSERT_EQUAL(MSRetry::WAIT, MSRetry::decide(true, 0, 1000 + 6000, 1000, 6000));   // exactly at the timeout: still waiting
  TEST_ASSERT_EQUAL(MSRetry::RETRY, MSRetry::decide(true, 0, 1000 + 6001, 1000, 6000));
  TEST_ASSERT_EQUAL(MSRetry::RETRY, MSRetry::decide(true, 1, 1000 + 6001, 1000, 6000));
  TEST_ASSERT_EQUAL(MSRetry::FAIL, MSRetry::decide(true, 2, 1000 + 6001, 1000, 6000));
}

void test_not_waiting_never_acts() {
  TEST_ASSERT_EQUAL(MSRetry::WAIT, MSRetry::decide(false, 0, 999999, 0, 10));   // delivered, failed or sending
  TEST_ASSERT_EQUAL(MSRetry::WAIT, MSRetry::decide(true, 0, 999999, 0, 0));     // no timeout known
}

void test_millis_wrap() {
  uint32_t sent = 0xFFFFF000u;
  TEST_ASSERT_EQUAL(MSRetry::WAIT, MSRetry::decide(true, 0, 0x00000100u, sent, 6000));   // 4352 ms later
  TEST_ASSERT_EQUAL(MSRetry::RETRY, MSRetry::decide(true, 0, 0x00001000u + 3000, sent, 6000));
}

void test_full_lifecycle_three_sends_last_floods() {
  // simulate UITask: send attempt 0, poll every 500 ms, no ACK ever arrives
  uint8_t attempt = 0; uint32_t now = 0, sent = 0, timeout = MSRetry::timeoutFor(5000);
  int sends = 1, floods = MSRetry::floodThisAttempt(attempt) ? 1 : 0;
  bool failed = false;
  while (!failed && now < 120000) {
    now += 500;
    MSRetry::Action a = MSRetry::decide(true, attempt, now, sent, timeout);
    if (a == MSRetry::RETRY) { attempt++; sent = now; sends++; if (MSRetry::floodThisAttempt(attempt)) floods++; }
    else if (a == MSRetry::FAIL) failed = true;
  }
  TEST_ASSERT_TRUE(failed);
  TEST_ASSERT_EQUAL(3, sends);
  TEST_ASSERT_EQUAL(1, floods);           // only the last attempt resets the path and floods
  TEST_ASSERT_EQUAL(2, attempt);
  TEST_ASSERT_EQUAL_UINT32(19500, now);   // each timeout is noticed on the next 500 ms poll: 6.5 s, 13 s, 19.5 s
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_timeout_is_estimate_plus_20_percent);
  RUN_TEST(test_wait_until_timeout_passes);
  RUN_TEST(test_not_waiting_never_acts);
  RUN_TEST(test_millis_wrap);
  RUN_TEST(test_full_lifecycle_three_sends_last_floods);
  return UNITY_END();
}
