// Native tests: MeshSonar notes in wardriving pings (src/drive/MSPingNotes.h), the rules of the app's ping_notes.dart.
#include <unity.h>
#include <string.h>
#include "MSPingNotes.h"

using namespace MSPingNotes;

static uint32_t seq = 0;
static uint32_t fake_rnd() { seq = seq * 1664525u + 1013904223u; return seq; }
static const uint32_t MIN = 60000;

void setUp() { seq = 7; }
void tearDown() {}

void test_city_from_region_names() {
  char c[32];
  TEST_ASSERT_TRUE(cityOf("Columbus, OH", c, sizeof(c))); TEST_ASSERT_EQUAL_STRING("Columbus", c);
  TEST_ASSERT_TRUE(cityOf("Connecticut Statewide", c, sizeof(c))); TEST_ASSERT_EQUAL_STRING("Connecticut", c);
  TEST_ASSERT_TRUE(cityOf("Gulfport/Biloxi", c, sizeof(c))); TEST_ASSERT_EQUAL_STRING("Gulfport/Biloxi", c);
  TEST_ASSERT_TRUE(cityOf("St. Louis", c, sizeof(c))); TEST_ASSERT_EQUAL_STRING("St. Louis", c);
  TEST_ASSERT_TRUE(cityOf("Almer\xC3\xAD" "a", c, sizeof(c)));
  TEST_ASSERT_FALSE(cityOf("SWOH", c, sizeof(c)));                       // shouting code, not a place name
  TEST_ASSERT_FALSE(cityOf("Region 7 test", c, sizeof(c)));              // digits
  TEST_ASSERT_FALSE(cityOf("A very long region name that never fits", c, sizeof(c)));
  TEST_ASSERT_FALSE(cityOf("", c, sizeof(c)));
}

void test_render_fills_city_and_link() {
  char o[MSPingNotes::NOTE_MAX];
  TEST_ASSERT_TRUE(render("Propagation for {city} right now: {url}/propagation", "Austin", "aus.meshsonar.com", o, sizeof(o)));
  TEST_ASSERT_EQUAL_STRING("Propagation for Austin right now: aus.meshsonar.com/propagation", o);
  char small[10];
  TEST_ASSERT_FALSE(render("{city} map {url}", "Austin", "aus.meshsonar.com", small, sizeof(small)));
}

void test_every_note_fits_a_ping() {
  // "MS:" + 10 + space + note, after "name: " (32) must stay inside MeshCore's 160-byte channel text
  char o[MSPingNotes::NOTE_MAX];
  for (int i = 0; i < COUNT; i++) {
    TEST_ASSERT_TRUE(render(CATALOGUE[i].t, "Abcdefghijklmnopqrstuv", "abcdefghijkl.meshsonar.com", o, sizeof(o)));
    TEST_ASSERT_TRUE(32 + 2 + 14 + strlen(o) <= 160);
  }
}

void test_start_note_then_gap_and_heard_rule() {
  Planner p; p.begin(0, fake_rnd);
  char o[MSPingNotes::NOTE_MAX];
  TEST_ASSERT_TRUE(p.next(0, true, "Austin", "aus.meshsonar.com", o, sizeof(o)));   // first ping: a start note
  TEST_ASSERT_EQUAL(START, CATALOGUE[p.pending].kind);
  p.sent(0); p.result(2);
  TEST_ASSERT_FALSE(p.next(5 * MIN, true, "Austin", "aus.meshsonar.com", o, sizeof(o)));   // not due yet
  p.result(0);
  TEST_ASSERT_FALSE(p.next(19 * MIN, true, "Austin", "aus.meshsonar.com", o, sizeof(o)));  // due, but the last ping went unheard
  p.result(1);
  TEST_ASSERT_TRUE(p.next(19 * MIN + 30000, true, "Austin", "aus.meshsonar.com", o, sizeof(o)));
  TEST_ASSERT_EQUAL(MID, CATALOGUE[p.pending].kind);
}

void test_gap_is_12_to_18_minutes() {
  for (int k = 0; k < 50; k++) {
    Planner p; p.begin(0, fake_rnd);
    TEST_ASSERT_TRUE(p.gap >= 12 * MIN && p.gap <= 18 * MIN);
  }
}

void test_no_city_uses_city_free_notes_only() {
  Planner p; p.begin(0, fake_rnd);
  char o[MSPingNotes::NOTE_MAX];
  TEST_ASSERT_TRUE(p.next(0, true, "", "meshsonar.com", o, sizeof(o)));
  TEST_ASSERT_EQUAL_STRING("Coverage drive starting. Who hears this? meshsonar.com", o);
}

void test_notes_off_and_no_repeats() {
  Planner p; p.begin(0, fake_rnd);
  char o[MSPingNotes::NOTE_MAX];
  TEST_ASSERT_FALSE(p.next(0, false, "Austin", "x", o, sizeof(o)));
  uint32_t used = 0;
  uint32_t t = 0;
  p.result(1);
  for (int i = 0; i < 40; i++) {
    t += 30 * MIN;
    if (p.next(t, true, "Austin", "x", o, sizeof(o))) {
      TEST_ASSERT_FALSE(used & (1UL << p.pending));
      used |= 1UL << p.pending;
      p.sent(t);
    }
    p.result(1);
  }
}

void test_end_note_only_after_10_minutes() {
  Planner p; p.begin(0, fake_rnd);
  char o[MSPingNotes::NOTE_MAX];
  TEST_ASSERT_FALSE(p.end(9 * MIN, true, "Austin", "x", o, sizeof(o)));
  TEST_ASSERT_TRUE(p.end(11 * MIN, true, "Austin", "x", o, sizeof(o)));
  TEST_ASSERT_EQUAL(END, CATALOGUE[p.pending].kind);
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_city_from_region_names);
  RUN_TEST(test_render_fills_city_and_link);
  RUN_TEST(test_every_note_fits_a_ping);
  RUN_TEST(test_start_note_then_gap_and_heard_rule);
  RUN_TEST(test_gap_is_12_to_18_minutes);
  RUN_TEST(test_no_city_uses_city_free_notes_only);
  RUN_TEST(test_notes_off_and_no_repeats);
  RUN_TEST(test_end_note_only_after_10_minutes);
  return UNITY_END();
}
