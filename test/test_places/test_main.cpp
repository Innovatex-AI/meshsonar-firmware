// Native tests: map place label selection (MSPlaceLabels.h) and the moving-beacon / SOS gates (MSBeacon.h).
#include <unity.h>
#include "MSPlaceLabels.h"
#include "MSBeacon.h"
#include "MSPlaceNames.h"
#include <stdlib.h>
#include <string.h>

using namespace MSPlaceLabels;

void setUp() {}
void tearDown() {}

void test_lower_bound() {
  const int16_t lat[] = { 10, 20, 20, 30, 40 };
  TEST_ASSERT_EQUAL(0, lower_bound(lat, 5, 5));
  TEST_ASSERT_EQUAL(1, lower_bound(lat, 5, 20));
  TEST_ASSERT_EQUAL(3, lower_bound(lat, 5, 21));
  TEST_ASSERT_EQUAL(5, lower_bound(lat, 5, 99));
}

void test_rank_counts_neighbours() {
  // three close places and one far one (1/100 degree units)
  const int16_t lat[] = { 4000, 4001, 4002, 4500 };
  const int16_t lon[] = { -8300, -8301, -8299, -8300 };
  uint8_t r[4];
  compute_rank(lat, lon, 4, 30, r);
  TEST_ASSERT_EQUAL(2, r[0]); TEST_ASSERT_EQUAL(2, r[1]); TEST_ASSERT_EQUAL(2, r[2]); TEST_ASSERT_EQUAL(0, r[3]);
}

void test_pick_no_overlap_best_first() {
  Box b[4] = { { 0, 0, 50, 12 }, { 10, 5, 60, 17 }, { 100, 0, 150, 12 }, { 200, 0, 250, 12 } };
  uint8_t rk[4] = { 1, 9, 5, 0 };
  int order[4] = { 0, 1, 2, 3 }, out[4];
  int k = pick(b, rk, order, 4, 4, out);
  TEST_ASSERT_EQUAL(3, k);
  TEST_ASSERT_EQUAL(1, out[0]);   // highest rank first; box 0 overlaps it and is dropped
  TEST_ASSERT_EQUAL(2, out[1]);
  TEST_ASSERT_EQUAL(3, out[2]);
  int order2[4] = { 0, 1, 2, 3 };
  TEST_ASSERT_EQUAL(2, pick(b, rk, order2, 4, 2, out));   // per-screen cap
}

void test_beacon_gate() {
  using namespace MSBeacon;
  double la = 40.0, lo = -83.0;
  TEST_ASSERT_EQUAL(NO_FIX, should_send(false, la, lo, true, la, lo, 1000000, 0, 500, false, 0, 0, 0));
  TEST_ASSERT_EQUAL(NOT_FAR, should_send(true, la, lo, false, 0, 0, 1000000, 0, 500, false, 0, 0, 0));
  // 1.1 km north, 10 minutes later: sends at 500 m and 1 km, not at 5 km
  double la2 = la + 0.01;
  TEST_ASSERT_EQUAL(SEND, should_send(true, la2, lo, true, la, lo, 700000, 100000, 500, false, 0, 0, 0));
  TEST_ASSERT_EQUAL(SEND, should_send(true, la2, lo, true, la, lo, 700000, 100000, 1000, false, 0, 0, 0));
  TEST_ASSERT_EQUAL(NOT_FAR, should_send(true, la2, lo, true, la, lo, 700000, 100000, 5000, false, 0, 0, 0));
  // under 5 minutes since the last one: never
  TEST_ASSERT_EQUAL(TOO_SOON, should_send(true, la2, lo, true, la, lo, 200000, 100000, 500, false, 0, 0, 0));
  // inside the home zone: never
  TEST_ASSERT_EQUAL(IN_HOME, should_send(true, la2, lo, true, la, lo, 700000, 100000, 500, true, la2, lo + 0.001, 500));
  // millis wrap
  TEST_ASSERT_EQUAL(SEND, should_send(true, la2, lo, true, la, lo, 400000, 0xFFFFFFFFu - 1000, 500, false, 0, 0, 0));
  TEST_ASSERT_FLOAT_WITHIN(5.0, 1112.0, dist_m(la, lo, la2, lo));
}

void test_sos_repeats() {
  using namespace MSBeacon;
  TEST_ASSERT_TRUE(sos_due(0, 5, 0));
  TEST_ASSERT_FALSE(sos_due(1, 100000, 0));
  TEST_ASSERT_TRUE(sos_due(1, 120000, 0));
  TEST_ASSERT_FALSE(sos_due(5, 999999, 0));
}

// the built-in table: sorted, every packed name unpacks to a name, and both countries in it
void test_table_is_sound() {
  for (int i = 0; i < MS_PLACES_COUNT; i++) {
    if (i) TEST_ASSERT_TRUE(MS_PLACE_LAT[i] >= MS_PLACE_LAT[i - 1]);
    TEST_ASSERT_TRUE(MS_PLACE_ST[i] < MS_PLACES_STATES);
    char n[64]; MSPlaceNames::get(i, n, sizeof(n));
    TEST_ASSERT_TRUE(strlen(n) >= 2 && strlen(n) < 48);   // the screens give it 48 bytes
    for (const char* p = n; *p; p++) TEST_ASSERT_TRUE(*p >= 32 && *p < 127);
  }
  char s[6]; TEST_ASSERT_EQUAL_STRING("", MSPlaceNames::get(MS_PLACES_COUNT, s, sizeof(s)));
  char one[4]; MSPlaceNames::get(0, one, sizeof(one)); TEST_ASSERT_TRUE(strlen(one) <= 3);   // cut, never past the end
}
static bool has(const char* name, const char* st, int lat, int lon) {
  char n[64];
  for (int i = 0; i < MS_PLACES_COUNT; i++)
    if (!strcmp(MSPlaceNames::get(i, n, sizeof(n)), name) && !strcmp(MS_PLACE_STATE[MS_PLACE_ST[i]], st))
      return abs(MS_PLACE_LAT[i] - lat) < 15 && abs(MS_PLACE_LON[i] - lon) < 15;
  return false;
}
void test_us_and_canada() {
  TEST_ASSERT_TRUE(has("Columbus", "OH", 3996, -8300));
  TEST_ASSERT_TRUE(has("Toronto", "ON", 4371, -7940));
  TEST_ASSERT_TRUE(has("Calgary", "AB", 5105, -11408));
  TEST_ASSERT_TRUE(has("Montreal", "QC", 4551, -7359));
  TEST_ASSERT_TRUE(has("Halifax", "NS", 4465, -6357));
  TEST_ASSERT_TRUE(has("Ottawa", "ON", 4541, -7570));
  TEST_ASSERT_FALSE(has("Centretown", "ON", 4542, -7570));   // parts of a city would hide its name
  TEST_ASSERT_FALSE(has("Beltline", "AB", 5104, -11407));
  TEST_ASSERT_TRUE(has("St. John's", "NL", 4756, -5271));
  TEST_ASSERT_TRUE(has("Saskatoon", "SK", 5212, -10667));
  TEST_ASSERT_TRUE(has("Whitehorse", "YT", 6072, -13505));
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_lower_bound);
  RUN_TEST(test_rank_counts_neighbours);
  RUN_TEST(test_pick_no_overlap_best_first);
  RUN_TEST(test_beacon_gate);
  RUN_TEST(test_sos_repeats);
  RUN_TEST(test_table_is_sound);
  RUN_TEST(test_us_and_canada);
  return UNITY_END();
}
