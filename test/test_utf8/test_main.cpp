// Native tests: UTF-8 cuts in the message store and compose field (src/ui/MSUtf8.h).
#include <unity.h>
#include "MSUtf8.h"

void setUp() {}
void tearDown() {}

void test_ascii_fits_and_cuts() {
  TEST_ASSERT_EQUAL(5, MSUtf8::fitLen("hello", 160));
  TEST_ASSERT_EQUAL(3, MSUtf8::fitLen("hello", 3));
  char d[4]; utf8_copy(d, "hello", sizeof(d));
  TEST_ASSERT_EQUAL(0, strcmp(d, "hel"));
}

void test_never_inside_a_character() {
  const char* s = "ab\xC3\xA9" "cd";            // "abécd": é is 2 bytes at 2-3
  TEST_ASSERT_EQUAL(2, MSUtf8::fitLen(s, 3));   // 3 would end inside é
  TEST_ASSERT_EQUAL(4, MSUtf8::fitLen(s, 4));
  const char* e = "x\xF0\x9F\x91\x8D";          // "x👍": the emoji is 4 bytes
  for (size_t m = 1; m < 5; m++) TEST_ASSERT_EQUAL(1, MSUtf8::fitLen(e, m));
  TEST_ASSERT_EQUAL(5, MSUtf8::fitLen(e, 5));
  char d[4]; utf8_copy(d, e, sizeof(d));
  TEST_ASSERT_EQUAL(0, strcmp(d, "x"));
}

void test_null_and_empty() {
  char d[8] = "zz";
  utf8_copy(d, nullptr, sizeof(d)); TEST_ASSERT_EQUAL(0, d[0]);
  utf8_copy(d, "", sizeof(d)); TEST_ASSERT_EQUAL(0, d[0]);
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_ascii_fits_and_cuts);
  RUN_TEST(test_never_inside_a_character);
  RUN_TEST(test_null_and_empty);
  return UNITY_END();
}
