// Native tests: the people records and the heard list of the T-Deck (src/ui/MSPeople.h)
#define MS_TDECK_UI
#include <unity.h>
#include <string.h>
#include "MSPeople.cpp"
using namespace MSPeople;
static Rec R[4]; static Heard H[3]; static uint8_t B[2000];
static const uint8_t A1[6] = { 1, 2, 3, 4, 5, 6 }, A2[6] = { 9, 2, 3, 4, 5, 6 };
void setUp() {} void tearDown() {}
void test_set_and_clear() {
  Store s; s.init(R, 4);
  TEST_ASSERT_TRUE(s.set(A1, "Dad", nullptr, -1)); TEST_ASSERT_TRUE(s.set(A1, nullptr, "red truck", 1));
  TEST_ASSERT_EQUAL_STRING("Dad", s.find(A1)->nick); TEST_ASSERT_EQUAL_STRING("red truck", s.find(A1)->note); TEST_ASSERT_EQUAL(1, s.blocked());
  s.set(A1, "", "", -1); TEST_ASSERT_NOT_NULL(s.find(A1)); s.set(A1, nullptr, nullptr, 0); TEST_ASSERT_NULL(s.find(A1)); TEST_ASSERT_EQUAL(0, s.blocked());
  TEST_ASSERT_TRUE(s.set(A2, "", "", 0)); TEST_ASSERT_EQUAL(0, s.count());
}
void test_names() {
  Store s; s.init(R, 4); s.set(A1, "Dad", nullptr, 0); TEST_ASSERT_TRUE(s.realName(A1, "W8ABC mobile in the red truck")); TEST_ASSERT_FALSE(s.realName(A2, "x"));
  TEST_ASSERT_NOT_NULL(s.byName("W8ABC mobile in the red truck", 23)); TEST_ASSERT_NOT_NULL(s.byName("W8ABC mobile in the red", 23));
  TEST_ASSERT_NULL(s.byName("W8ABC", 23)); TEST_ASSERT_NULL(s.byName("", 23)); TEST_ASSERT_TRUE(sameName("Abc", "aBC")); TEST_ASSERT_FALSE(sameName("Abc", "ab"));
}
void test_limits() {
  Store s; s.init(R, 4);
  s.set(A1, "1234567890123456789012345678901234567890", nullptr, 0); TEST_ASSERT_EQUAL(31, strlen(s.find(A1)->nick));
  s.set(A1, "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\xC3\xA9", nullptr, 0); TEST_ASSERT_EQUAL(30, strlen(s.find(A1)->nick));   // a letter is never cut in half
  char o[8]; clean(o, 8, "a\xFF\n\xC3" "b"); TEST_ASSERT_EQUAL_STRING("ab", o);
  for (int i = 1; i < 4; i++) { uint8_t k[6] = { (uint8_t)(20 + i) }; TEST_ASSERT_TRUE(s.set(k, "n", nullptr, 0)); }
  TEST_ASSERT_FALSE(s.set(A2, "n", nullptr, 0));
}
void test_file() {
  Store s, t; static Rec R2[4]; s.init(R, 4); t.init(R2, 4); s.set(A1, "Dad", "note", 1); s.realName(A1, "W8ABC"); s.set(A2, "", "x", 0);
  size_t n = s.encode(B, sizeof(B)); TEST_ASSERT_EQUAL(s.encode(nullptr, 0), n); TEST_ASSERT_TRUE(t.decode(B, n));
  TEST_ASSERT_EQUAL(2, t.count()); TEST_ASSERT_EQUAL(1, t.blocked()); TEST_ASSERT_EQUAL_STRING("W8ABC", t.find(A1)->real);
  for (size_t k = 0; k < n; k++) TEST_ASSERT_FALSE(t.decode(B, k));
  TEST_ASSERT_EQUAL(0, s.encode(B, 20));
}
static Heard mk(uint8_t k, uint32_t at) { Heard h; memset(&h, 0, sizeof(h)); h.key[0] = k; h.last = at; strcpy(h.name, "n"); return h; }
void test_heard() {
  HeardList l, m; static Heard H2[3]; l.init(H, 3); m.init(H2, 3);
  Heard a = mk(1, 10); a.lat = 5; l.add(a); l.add(mk(2, 20)); l.seenAll(); l.add(mk(3, 30)); TEST_ASSERT_EQUAL(1, l.unseen());
  l.add(mk(1, 40)); TEST_ASSERT_EQUAL(3, l.count()); TEST_ASSERT_EQUAL(1, l.at(0).key[0]); TEST_ASSERT_EQUAL(5, l.at(0).lat); TEST_ASSERT_EQUAL(1, l.unseen());
  l.add(mk(4, 50)); TEST_ASSERT_EQUAL(3, l.count()); TEST_ASSERT_NULL(l.find(mk(2, 0).key)); TEST_ASSERT_EQUAL(4, l.at(0).key[0]);
  size_t n = l.encode(B, sizeof(B)); TEST_ASSERT_TRUE(m.decode(B, n)); TEST_ASSERT_EQUAL(3, m.count()); B[30] ^= 1; TEST_ASSERT_FALSE(m.decode(B, n)); TEST_ASSERT_EQUAL(80, sizeof(Heard));
}
int main(int, char**) { UNITY_BEGIN(); RUN_TEST(test_set_and_clear); RUN_TEST(test_names); RUN_TEST(test_limits); RUN_TEST(test_file); RUN_TEST(test_heard); return UNITY_END(); }
