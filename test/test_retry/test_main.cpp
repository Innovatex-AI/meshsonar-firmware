// Native tests: DM retry policy (src/ui/MSRetry.h, used by UITask::sendAttempt and checkTimeouts).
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

void test_waits_grow_with_jitter() {
  // base 6000: x1, x1.5, x2, x2.5, x3 and 0-25 % jitter on top
  TEST_ASSERT_EQUAL_UINT32(6000, waitFor(5000, 0, 0));
  TEST_ASSERT_EQUAL_UINT32(9000, waitFor(5000, 1, 0));
  TEST_ASSERT_EQUAL_UINT32(12000, waitFor(5000, 2, 0));
  TEST_ASSERT_EQUAL_UINT32(15000, waitFor(5000, 3, 0));
  TEST_ASSERT_EQUAL_UINT32(18000, waitFor(5000, 4, 0));
  TEST_ASSERT_EQUAL_UINT32(18000, waitFor(5000, 9, 0));          // capped at try 5
  TEST_ASSERT_EQUAL_UINT32(6000 + 1494, waitFor(5000, 0, 255));  // max jitter: 255/1024 of the base
  TEST_ASSERT_EQUAL_UINT32(6000 + 1494, waitFor(5000, 0, 0xFFFFFFFFu));
  for (uint32_t r = 0; r < 1000; r += 37) {
    uint32_t w = waitFor(5000, 2, r * 2654435761u);
    TEST_ASSERT_TRUE(w >= 12000 && w <= 12000 + 1500);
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

void test_flags_pack_keeps_deleted_bit() {
  Cycle c = { 3, 2, true };
  uint8_t f = pack(0x01, c);
  TEST_ASSERT_EQUAL_UINT8(0x01, f & 0x01);
  Cycle u = unpack(f);
  TEST_ASSERT_EQUAL(3, u.direct); TEST_ASSERT_EQUAL(2, u.flood); TEST_ASSERT_TRUE(u.no_auto);
  Cycle z = {}; TEST_ASSERT_EQUAL_UINT8(0x01, pack(f, z));   // a new cycle clears the counts, keeps "deleted"
  TEST_ASSERT_EQUAL(0, tries(unpack(0)));                    // messages saved before 0.4: no counts
}

// simulate UITask: the route stays known, no ACK ever arrives
static int run_cycle(bool route_known, bool no_auto, int* directs, int* floods, int* resets) {
  Cycle c = {}; c.no_auto = no_auto;
  *directs = *floods = *resets = 0;
  bool known = route_known;
  for (int guard = 0; guard < 20; guard++) {
    Plan p = next(c, known);
    if (p == P_FAIL) break;
    if (p == P_RESET_FLOOD) { (*resets)++; known = false; }   // resetPathTo: MeshCore floods from now on
    bool flood = !known;
    if (flood) (*floods)++; else (*directs)++;
    count(c, flood);
    known = route_known && !(*resets);   // no path return arrives (no ACK), so the route stays forgotten
  }
  return *directs + *floods;
}

void test_policy_route_known() {
  int d, f, r;
  TEST_ASSERT_EQUAL(5, run_cycle(true, false, &d, &f, &r));
  TEST_ASSERT_EQUAL(3, d); TEST_ASSERT_EQUAL(2, f); TEST_ASSERT_EQUAL(1, r);
}

void test_policy_no_route() {
  int d, f, r;
  TEST_ASSERT_EQUAL(2, run_cycle(false, false, &d, &f, &r));
  TEST_ASSERT_EQUAL(0, d); TEST_ASSERT_EQUAL(2, f); TEST_ASSERT_EQUAL(0, r);
}

void test_policy_auto_off_one_try() {
  int d, f, r;
  TEST_ASSERT_EQUAL(1, run_cycle(true, true, &d, &f, &r));
  TEST_ASSERT_EQUAL(1, d);
  TEST_ASSERT_EQUAL(1, run_cycle(false, true, &d, &f, &r));
  TEST_ASSERT_EQUAL(1, f);
}

void test_route_learned_after_a_flood_goes_direct() {
  Cycle c = {};
  TEST_ASSERT_EQUAL(P_SEND, next(c, false)); count(c, true);    // flood 1
  TEST_ASSERT_EQUAL(P_SEND, next(c, true));  count(c, false);   // a path came back: direct 1
  TEST_ASSERT_EQUAL(P_SEND, next(c, true));  count(c, false);
  TEST_ASSERT_EQUAL(P_SEND, next(c, true));  count(c, false);   // direct 3
  TEST_ASSERT_EQUAL(P_RESET_FLOOD, next(c, true)); count(c, true);   // flood 2 (forget the route)
  TEST_ASSERT_EQUAL(P_FAIL, next(c, false));
  TEST_ASSERT_EQUAL(5, tries(c));
}

void test_attempt_fits_meshcore_extra_byte() {
  TEST_ASSERT_TRUE(attemptFits(0, 160));
  TEST_ASSERT_TRUE(attemptFits(3, 160));
  TEST_ASSERT_FALSE(attemptFits(4, 159));   // needs 2 bytes of room
  TEST_ASSERT_TRUE(attemptFits(4, 158));
  TEST_ASSERT_TRUE(attemptFits(255, 10));
  TEST_ASSERT_FALSE(attemptFits(256, 10));
}

void test_full_timing_five_tries() {
  // estimate 5 s, no jitter, polled every 500 ms like UITask: waits 6, 9, 12, 15, 18 s -> fails after 60 s + polls
  Cycle c = {}; bool known = true; uint32_t now = 0, sent = 0; int sends = 0;
  Plan p = next(c, known); count(c, false); sends++;
  uint32_t timeout = waitFor(5000, tries(c) - 1, 0);
  bool failed = false;
  while (!failed && now < 200000) {
    now += 500;
    if (decide(true, now, sent, timeout) != RETRY) continue;
    p = next(c, known);
    if (p == P_FAIL) { failed = true; break; }
    if (p == P_RESET_FLOOD) known = false;
    count(c, !known); sends++; sent = now;
    timeout = waitFor(5000, tries(c) - 1, 0);
  }
  TEST_ASSERT_TRUE(failed);
  TEST_ASSERT_EQUAL(5, sends);
  TEST_ASSERT_EQUAL_UINT32(62500, now);   // 6.5 + 9.5 + 12.5 + 15.5 + 18.5 s (each timeout noticed on the next poll)
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_timeout_is_estimate_plus_20_percent);
  RUN_TEST(test_waits_grow_with_jitter);
  RUN_TEST(test_decide_waits_until_timeout);
  RUN_TEST(test_millis_wrap);
  RUN_TEST(test_flags_pack_keeps_deleted_bit);
  RUN_TEST(test_policy_route_known);
  RUN_TEST(test_policy_no_route);
  RUN_TEST(test_policy_auto_off_one_try);
  RUN_TEST(test_route_learned_after_a_flood_goes_direct);
  RUN_TEST(test_attempt_fits_meshcore_extra_byte);
  RUN_TEST(test_full_timing_five_tries);
  return UNITY_END();
}
