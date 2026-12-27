// Native tests: screen keyboard key picking (src/ui/MSKeySnap.h).
#include <unity.h>
#include "MSKeySnap.h"

using MSKeySnap::Rect;
void setUp() {}
void tearDown() {}

// the landscape layout: 320 x 178 keyboard at y 62, pad 2, gap 3, 10 keys in the top row (30 x 41 px)
static Rect keys[10];
static bool hidden5 = false;
static int snap(int x, int y, int max_d = 14) {
  return MSKeySnap::snap_key(10, [](int i, Rect& r) { if (hidden5 && i == 5) return false; r = keys[i]; return true; }, x, y, max_d);
}
static void make_row() {
  for (int i = 0; i < 10; i++) { int x = 2 + i * 32; keys[i] = { x, 64, x + 28, 104 }; }   // 29 px keys, 3 px gaps
}

void test_inside_a_key() { make_row(); TEST_ASSERT_EQUAL(0, snap(10, 80)); TEST_ASSERT_EQUAL(9, snap(300, 70)); TEST_ASSERT_EQUAL(4, snap(2 + 4 * 32, 64)); }
void test_gap_goes_to_the_nearest_key() {
  make_row();
  // gap between key 0 (x2..30) and key 1 (x34..62): 31 is 1 px from key 0, 33 is 1 px from key 1
  TEST_ASSERT_EQUAL(0, snap(31, 80));
  TEST_ASSERT_EQUAL(1, snap(33, 80));
  TEST_ASSERT_EQUAL(0, snap(32, 80));   // dead centre: the left key (ties go to the lower index)
}
void test_edges_snap_in() {
  make_row();
  TEST_ASSERT_EQUAL(0, snap(0, 80));     // left padding
  TEST_ASSERT_EQUAL(9, snap(319, 80));   // right padding
  TEST_ASSERT_EQUAL(3, snap(110, 62));   // above the row, in the keyboard's top padding
  TEST_ASSERT_EQUAL(3, snap(110, 106));  // below it
}
void test_far_away_types_nothing() {
  make_row();
  TEST_ASSERT_EQUAL(-1, snap(110, 30));   // 34 px above the keys: the finger slid off, the press is cancelled
  TEST_ASSERT_EQUAL(-1, snap(110, 130));
  TEST_ASSERT_EQUAL(3, snap(110, 50));    // 14 px: still the key
  TEST_ASSERT_EQUAL(-1, snap(110, 49));   // 15 px: too far
}
void test_corner_distance_is_euclidean() {
  make_row();
  // 10 px left and 11 px above key 0: sqrt(221) = 14.9 > 14
  keys[0] = { 40, 64, 60, 104 };
  for (int i = 1; i < 10; i++) keys[i] = { 400, 400, 410, 410 };
  TEST_ASSERT_EQUAL(-1, snap(30, 53));    // 10 and 11 px: 14.9
  TEST_ASSERT_EQUAL(-1, snap(30, 54));    // 10 and 10 px: 14.1, just out of reach
  TEST_ASSERT_EQUAL(0, snap(31, 54));     // 9 and 10 px: 13.5
}
void test_hidden_keys_are_skipped() {
  make_row(); hidden5 = true;
  // key 5 (x162..190) cannot be pressed: its left part goes to key 4 (x130..158), its right part to key 6 (x194..222)
  TEST_ASSERT_EQUAL(4, snap(167, 80));
  TEST_ASSERT_EQUAL(6, snap(185, 80));
  TEST_ASSERT_EQUAL(-1, snap(176, 80));   // its middle is 18 px from both: nothing
  hidden5 = false;
}
void test_landscape_rows_are_40px_or_more() {
  // MSUI.cpp landscape: keyboard 240 - 62 = 178 px, pad 2, gap 3, 4 rows
  TEST_ASSERT_TRUE(MSKeySnap::row_height(178, 4, 2, 3) >= 40);
  // portrait: 320 - 123 = 197 px, pad 1, gap 2
  TEST_ASSERT_TRUE(MSKeySnap::row_height(197, 4, 1, 2) >= 40);
  // the old landscape layout (keyboard from y 101) did not make it
  TEST_ASSERT_TRUE(MSKeySnap::row_height(139, 4, 2, 3) < 40);
}

// V4-R8: a press between two letters goes to the one the word goes on with, a press on the middle of a letter never does
static bool row24(int i, Rect& r) { if (i < 0 || i > 9) return false; r = { i * 24 + 1, 100, i * 24 + 22, 146 }; return true; }
void test_between_two_letters_the_likely_one() {
  auto third = [](int i) { return i == 3 ? 0.9f : 0.01f; };
  TEST_ASSERT_EQUAL_INT(3, likely_key(10, row24, third, 2, 67, 120));   // 7 px right of the middle of 2, 17 px from 3
  TEST_ASSERT_EQUAL_INT(3, likely_key(10, row24, third, 4, 101, 120));
  for (int k = 0; k < 10; k++)
    for (int dx = -3; dx <= 3; dx++) TEST_ASSERT_EQUAL_INT(k, likely_key(10, row24, third, k, k * 24 + 11 + dx, 123));
  TEST_ASSERT_EQUAL_INT(5, likely_key(10, row24, [](int) { return 0.1f; }, 5, 140, 120));   // all the same: the nearest
  TEST_ASSERT_EQUAL_INT(5, likely_key(10, row24, [](int) { return 0.0f; }, 5, 140, 120));   // nothing known: as it was
  TEST_ASSERT_EQUAL_INT(2, likely_key(10, row24, [](int i) { return i == 3 ? -1.0f : 0.1f; }, 2, 70, 120));   // 3 is no letter
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_inside_a_key);
  RUN_TEST(test_gap_goes_to_the_nearest_key);
  RUN_TEST(test_edges_snap_in);
  RUN_TEST(test_far_away_types_nothing);
  RUN_TEST(test_corner_distance_is_euclidean);
  RUN_TEST(test_hidden_keys_are_skipped);
  RUN_TEST(test_landscape_rows_are_40px_or_more);
  RUN_TEST(test_between_two_letters_the_likely_one);
  return UNITY_END();
}
