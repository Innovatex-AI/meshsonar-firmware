// Native tests: DM retry policy (src/ui/MSRetry.h, used by UITask::sendAttempt and checkTimeouts). Since 2.3 the policy
// is the official MeshCore app's and the phone app's: 4 tries, one route reset, 4 more; estimate x 1.2 + 0-1 s.
#include <unity.h>
#include "MSRetry.h"

using namespace MSRetry;

void setUp() {}
void tearDown() {}

void test_timeout_is_estimate_plus_20_percent() {
  TEST_ASSERT_EQUAL_UINT32(0, timeoutFor(0));
  TEST_ASSERT_EQUAL_UINT32(6000, timeoutFor(5000));
  TEST_ASSERT_EQUAL_UINT32(13, timeoutFor(11));
}

void test_wait_is_estimate_x12_plus_up_to_1s() {
  // every try waits the same (no growth), then 0-1 s at random (official v1.51, phone app RetryPolicy.jitterMs)
  TEST_ASSERT_EQUAL_UINT32(6000, waitFor(5000, 0));
  TEST_ASSERT_EQUAL_UINT32(7000, waitFor(5000, 1000));
  TEST_ASSERT_EQUAL_UINT32(6000, waitFor(5000, 1001));
  for (uint32_t r = 0; r < 5000; r += 37) {
    uint32_t w = waitFor(5000, r * 2654435761u);
    TEST_ASSERT_TRUE(w >= 6000 && w <= 7000);
  }
}

void test_decide_waits_until_timeout() {
  TEST_ASSERT_EQUAL(WAIT, decide(true, 1000 + 6000, 1000, 6000));   // exactly at the timeout: still waiting
  TEST_ASSERT_EQUAL(RETRY, decide(true, 1000 + 6001, 1000, 6000));
  TEST_ASSERT_EQUAL(WAIT, decide(false, 999999, 0, 10));             // delivered, failed or sending
  TEST_ASSERT_EQUAL(WAIT, decide(true, 999999, 0, 0));               // no timeout known
}

void test_millis_wrap() {
  uint32_t sent = 0xFFFFF000u;
  TEST_ASSERT_EQUAL(WAIT, decide(true, 0x00000100u, sent, 6000));   // 4352 ms later
  TEST_ASSERT_EQUAL(RETRY, decide(true, 0x00001000u + 3000, sent, 6000));
}

void test_flags_pack_keeps_deleted_bit_and_reads_old_messages() {
  Cycle c = { 8, true };
  uint8_t f = pack(0x01, c);
  TEST_ASSERT_EQUAL_UINT8(0x01, f & 0x01);
  Cycle u = unpack(f);
  TEST_ASSERT_EQUAL(8, u.tries); TEST_ASSERT_TRUE(u.no_auto);
  Cycle z = {}; TEST_ASSERT_EQUAL(0, unpack(pack(f, z)).tries);   // a new cycle clears the count, keeps "deleted"
  TEST_ASSERT_EQUAL_UINT8(0x01, pack(f, z) & 0x01);
  TEST_ASSERT_EQUAL(0, tries(unpack(0)));                          // saved before 0.4: no counts
  TEST_ASSERT_EQUAL(5, tries(unpack((uint8_t)((2 << 2) | (3 << 4)))));   // 0.4-2.2: 2 floods + 3 direct
  for (uint8_t t = 0; t <= 15; t++) { Cycle x = { t, false }; TEST_ASSERT_EQUAL(t, unpack(pack(0, x)).tries); }
}

// simulate UITask: no ACK ever arrives, the radio keeps a route until it is reset
static int run_cycle(bool route_known, bool no_auto, int len, int* directs, int* floods, int* resets) {
  Cycle c = {}; c.no_auto = no_auto;
  *directs = *floods = *resets = 0;
  bool known = route_known;
  for (int guard = 0; guard < 30; guard++) {
    Plan p = next(c, known, len);
    if (p == P_FAIL) break;
    if (p == P_RESET_FLOOD) { (*resets)++; known = false; }   // resetPathTo: MeshCore floods from now on
    if (known) (*directs)++; else (*floods)++;
    count(c);
  }
  return *directs + *floods;
}

void test_policy_route_known() {   // 4 direct, one reset, 4 floods: 8 tries, as the official app
  int d, f, r;
  TEST_ASSERT_EQUAL(8, run_cycle(true, false, 10, &d, &f, &r));
  TEST_ASSERT_EQUAL(4, d); TEST_ASSERT_EQUAL(4, f); TEST_ASSERT_EQUAL(1, r);
}

void test_policy_no_route() {   // the radio floods every try; no reset (there is no route to forget)
  int d, f, r;
  TEST_ASSERT_EQUAL(8, run_cycle(false, false, 10, &d, &f, &r));
  TEST_ASSERT_EQUAL(0, d); TEST_ASSERT_EQUAL(8, f); TEST_ASSERT_EQUAL(0, r);
}

void test_policy_auto_off_one_try() {
  int d, f, r;
  TEST_ASSERT_EQUAL(1, run_cycle(true, true, 10, &d, &f, &r));
  TEST_ASSERT_EQUAL(1, d);
  TEST_ASSERT_EQUAL(1, run_cycle(false, true, 10, &d, &f, &r));
  TEST_ASSERT_EQUAL(1, f);
}

void test_long_text_gets_the_four_tries_that_fit() {   // over 158 bytes: no room for the 5th try's attempt byte
  int d, f, r;
  TEST_ASSERT_EQUAL(4, run_cycle(true, false, 160, &d, &f, &r));
  TEST_ASSERT_EQUAL(0, r);
  Cycle c = {};
  TEST_ASSERT_EQUAL(4, maxTries(c, 159));
  TEST_ASSERT_EQUAL(8, maxTries(c, 158));
  for (uint32_t a = 0; a < 8; a++) TEST_ASSERT_TRUE(attemptFits(a, 158));
}

void test_route_learned_after_a_flood_goes_on() {
  Cycle c = {};
  TEST_ASSERT_EQUAL(P_SEND, next(c, false)); count(c);    // try 1 floods (no route)
  TEST_ASSERT_EQUAL(P_SEND, next(c, true));  count(c);    // a path came back: the radio goes direct
  TEST_ASSERT_EQUAL(P_SEND, next(c, true));  count(c);
  TEST_ASSERT_EQUAL(P_SEND, next(c, true));  count(c);    // try 4
  TEST_ASSERT_EQUAL(P_RESET_FLOOD, next(c, true)); count(c);   // try 5: the one reset, then flood
  for (int i = 0; i < 3; i++) { TEST_ASSERT_EQUAL(P_SEND, next(c, false)); count(c); }
  TEST_ASSERT_EQUAL(P_FAIL, next(c, false));
  TEST_ASSERT_EQUAL(8, tries(c));
}

void test_attempt_fits_meshcore_extra_byte() {
  TEST_ASSERT_TRUE(attemptFits(0, 160));
  TEST_ASSERT_TRUE(attemptFits(3, 160));
  TEST_ASSERT_FALSE(attemptFits(4, 159));   // needs 2 bytes of room
  TEST_ASSERT_TRUE(attemptFits(4, 158));
  TEST_ASSERT_TRUE(attemptFits(255, 10));
  TEST_ASSERT_FALSE(attemptFits(256, 10));
}

void test_full_timing_eight_tries() {
  // estimate 5 s, no jitter, polled every 500 ms like UITask: 8 waits of 6 s, each noticed on the next poll
  Cycle c = {}; bool known = true; uint32_t now = 0, sent = 0; int sends = 0;
  next(c, known); count(c); sends++;
  uint32_t timeout = waitFor(5000, 0);
  bool failed = false;
  while (!failed && now < 200000) {
    now += 500;
    if (decide(true, now, sent, timeout) != RETRY) continue;
    Plan p = next(c, known);
    if (p == P_FAIL) { failed = true; break; }
    if (p == P_RESET_FLOOD) known = false;
    count(c); sends++; sent = now;
    timeout = waitFor(5000, 0);
  }
  TEST_ASSERT_TRUE(failed);
  TEST_ASSERT_EQUAL(8, sends);
  TEST_ASSERT_EQUAL_UINT32(52000, now);   // 8 x 6.5 s
}

void test_resume_after_restart() {
  const uint32_t sent = 1798070000;
  TEST_ASSERT_TRUE(resumes(sent + 20, sent, 6000));
  TEST_ASSERT_TRUE(resumes(sent + RESUME_MAX_S, sent, 6000));
  TEST_ASSERT_FALSE(resumes(sent + RESUME_MAX_S + 1, sent, 6000));
  TEST_ASSERT_TRUE(resumes(sent - 60, sent, 6000));    // the saved clock is up to a minute behind
  TEST_ASSERT_FALSE(resumes(sent - 3600, sent, 6000)); // a clock that went back says nothing about the age
  TEST_ASSERT_FALSE(resumes(0, sent, 6000));           // power was lost: age unknown
  TEST_ASSERT_FALSE(resumes(sent + 20, sent, 0));      // it never went out
}

void test_restart_keeps_the_try_count() {
  // 3 tries made, restart, read back from the saved flags: 5 more, never 8 more
  Cycle c = {}; for (int i = 0; i < 3; i++) count(c);
  Cycle back = unpack(pack(0, c));
  int sends = 0; bool known = true;
  for (Plan p; (p = next(back, known)) != P_FAIL; count(back), sends++) if (p == P_RESET_FLOOD) known = false;
  TEST_ASSERT_EQUAL(5, sends);
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_timeout_is_estimate_plus_20_percent);
  RUN_TEST(test_wait_is_estimate_x12_plus_up_to_1s);
  RUN_TEST(test_decide_waits_until_timeout);
  RUN_TEST(test_millis_wrap);
  RUN_TEST(test_flags_pack_keeps_deleted_bit_and_reads_old_messages);
  RUN_TEST(test_policy_route_known);
  RUN_TEST(test_policy_no_route);
  RUN_TEST(test_policy_auto_off_one_try);
  RUN_TEST(test_long_text_gets_the_four_tries_that_fit);
  RUN_TEST(test_route_learned_after_a_flood_goes_on);
  RUN_TEST(test_attempt_fits_meshcore_extra_byte);
  RUN_TEST(test_full_timing_eight_tries);
  RUN_TEST(test_resume_after_restart);
  RUN_TEST(test_restart_keeps_the_try_count);
  return UNITY_END();
}
