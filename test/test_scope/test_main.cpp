// Native tests: flood scope names and region answers (src/ui/MSScope.h, used by MSScopes and MSCmd::setFloodScope).
#include <unity.h>
#include <string.h>
#include <stdio.h>
#include "MSScope.h"

using namespace MSScope;

void setUp() {}
void tearDown() {}

void test_canonical_names() {
  char o[32];
  TEST_ASSERT_TRUE(canonical("ohio", o, sizeof(o)));  TEST_ASSERT_EQUAL_STRING("#ohio", o);
  TEST_ASSERT_TRUE(canonical("#ohio", o, sizeof(o))); TEST_ASSERT_EQUAL_STRING("#ohio", o);
  TEST_ASSERT_TRUE(canonical("  #us-oh_cmh.1 ", o, sizeof(o))); TEST_ASSERT_EQUAL_STRING("#us-oh_cmh.1", o);
  TEST_ASSERT_TRUE(canonical("Ohio", o, sizeof(o)));  TEST_ASSERT_EQUAL_STRING("#Ohio", o);   // case kept (key is case-sensitive)
}

void test_refused_names() {
  char o[32];
  TEST_ASSERT_FALSE(canonical("$private", o, sizeof(o)));
  TEST_ASSERT_FALSE(canonical("*", o, sizeof(o)));
  TEST_ASSERT_FALSE(canonical("#", o, sizeof(o)));
  TEST_ASSERT_FALSE(canonical("two words", o, sizeof(o)));
  TEST_ASSERT_FALSE(canonical("##ohio", o, sizeof(o)));
  TEST_ASSERT_FALSE(canonical("abcdefghijabcdefghijabcdefghij", o, sizeof(o)));   // 30 > 29
  TEST_ASSERT_TRUE(canonical("abcdefghijabcdefghijabcdefghi", o, sizeof(o)));     // 29
  TEST_ASSERT_FALSE(canonical("", o, sizeof(o)));
  TEST_ASSERT_TRUE(canonical("  ", o, sizeof(o), true)); TEST_ASSERT_EQUAL_STRING("", o);   // empty = none, when allowed
}

void test_region_answer() {
  // repeater clock (4 bytes), then "name,name," as RegionMap::exportNamesTo writes it
  const uint8_t a[] = { 1, 2, 3, 4, '*', ',', 'o', 'h', 'i', 'o', ',', 'c', 'm', 'h', ',', '$', 'x', ',', 'o', 'h', 'i', 'o', ',' };
  List l; l.clear();
  TEST_ASSERT_EQUAL(2, l.addAnswer(a, sizeof(a)));
  TEST_ASSERT_EQUAL(2, l.n);
  TEST_ASSERT_EQUAL_STRING("#ohio", l.name[0]);
  TEST_ASSERT_EQUAL_STRING("#cmh", l.name[1]);
  const uint8_t b[] = { 0, 0, 0, 0, 'c', 'm', 'h', ',', 'd', 'a', 'y' };   // no trailing comma
  TEST_ASSERT_EQUAL(1, l.addAnswer(b, sizeof(b)));
  TEST_ASSERT_EQUAL_STRING("#day", l.name[2]);
  TEST_ASSERT_EQUAL(0, l.addAnswer(b, 4));   // clock only: no regions
  const uint8_t c[] = { 0, 0, 0, 0, 'a', 0, 'b', ',' };   // stops at a NUL
  TEST_ASSERT_EQUAL(1, l.addAnswer(c, sizeof(c)));
}

void test_list_is_bounded() {
  List l; l.clear();
  char nm[8];
  for (int i = 0; i < 40; i++) { snprintf(nm, sizeof(nm), "r%d", i); l.add(nm, strlen(nm)); }
  TEST_ASSERT_EQUAL(List::MAX, l.n);
}

void test_channel_key() {
  const uint8_t s[16] = { 0x8b, 0x33, 0x87, 0xe9, 0xc5, 0xcd, 0xea, 0x6a };
  char k[14]; channelKey(s, k);
  TEST_ASSERT_EQUAL_STRING("c8b3387e9c5cd", k);
  TEST_ASSERT_EQUAL(13, (int)strlen(k));
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_canonical_names);
  RUN_TEST(test_refused_names);
  RUN_TEST(test_region_answer);
  RUN_TEST(test_list_is_bounded);
  RUN_TEST(test_channel_key);
  return UNITY_END();
}
