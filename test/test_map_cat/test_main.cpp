// Native tests: the map pack catalog (src/net/MSMapCat.h).
#include <unity.h>
#include "MSMapCat.h"
struct R { char slug[12]; char name[28]; float lat, lon, w, s, e, n; uint32_t size; char sha[65]; char file[40]; };
#define SHA "dd70c57f6e0a52ed0e55a486c6f8d22c42c6ed3d2881dc0908b9eac6c397d2a0"
void setUp() {} void tearDown() {}
void test_lines() {
  const char* t = "abi|Abilene|32.3521|-99.5801|-101.184|31.230|-98.157|33.399|5236287|" SHA "|abi-20261108-slim.msmp\r\n"
                  "# note\n\n"
                  "bad|No sha|1|2|3|4|5|6|99999|xyz|bad.msmp\n"
                  "evil|Path|1|2|3|4|5|6|99999|" SHA "|../x.msmp\n"
                  "tiny|Small|1|2|3|4|5|6|100|" SHA "|tiny.msmp\n"
                  "alb|Albany|43.4322|-74.5508|-75.860|41.848|-73.241|45.016|5648679|" SHA "|alb-20261108-slim.msmp";   // no last line end
  R r[8]; TEST_ASSERT_EQUAL(2, MSMapCat::parse(t, strlen(t), r, 8));
  TEST_ASSERT_EQUAL_STRING("abi", r[0].slug); TEST_ASSERT_EQUAL_STRING("Abilene", r[0].name); TEST_ASSERT_EQUAL_UINT32(5236287, r[0].size);
  TEST_ASSERT_EQUAL_STRING("abi-20261108-slim.msmp", r[0].file); TEST_ASSERT_EQUAL_STRING("alb", r[1].slug);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, -99.5801f, r[0].lon); TEST_ASSERT_FLOAT_WITHIN(0.001f, 33.399f, r[0].n);
  TEST_ASSERT_EQUAL(1, MSMapCat::parse(t, strlen(t), r, 1));
}
void test_versions() {
  char s[12]; MSMapCat::slugOf("abq-20261108-slim.msmp", s, sizeof(s)); TEST_ASSERT_EQUAL_STRING("abq", s);
  TEST_ASSERT_TRUE(MSMapCat::newerOf("abq-20261108-slim.msmp", "abq", "abq-20270101-slim.msmp"));
  TEST_ASSERT_FALSE(MSMapCat::newerOf("abq-20261108-slim.msmp", "abq", "abq-20261108-slim.msmp"));
  TEST_ASSERT_FALSE(MSMapCat::newerOf("abq-20261108-slim.msmp", "ab", "ab-20270101-slim.msmp"));
}
void test_same_map_stored_smaller() {
  TEST_ASSERT_TRUE(MSMapCat::sameMap("abq-20261108-slim.msmp", "abq-20261108-slim2.msmp"));
  TEST_ASSERT_TRUE(MSMapCat::sameMap("abq-20261108-slim2.msmp", "abq-20261108-slim2.msmp"));
  TEST_ASSERT_FALSE(MSMapCat::sameMap("abq-20261108-slim.msmp", "abq-20270101-slim2.msmp"));
  TEST_ASSERT_FALSE(MSMapCat::sameMap("abq-20261108-slim.msmp", "abi-20261108-slim2.msmp"));
  TEST_ASSERT_TRUE(MSMapCat::sameMap("map.msmp", "map.msmp")); TEST_ASSERT_FALSE(MSMapCat::sameMap("map.msmp", "abq-20261108-slim.msmp"));
}
void test_search_and_box() {
  TEST_ASSERT_TRUE(MSMapCat::hasWord("Columbus (CMH)", "colu")); TEST_ASSERT_TRUE(MSMapCat::hasWord("Columbus (CMH)", "cmh"));
  TEST_ASSERT_FALSE(MSMapCat::hasWord("Columbus", "dayton")); TEST_ASSERT_TRUE(MSMapCat::hasWord("Columbus", ""));
  TEST_ASSERT_TRUE(MSMapCat::inBox(-84, 39, -82, 41, 40, -83)); TEST_ASSERT_FALSE(MSMapCat::inBox(-84, 39, -82, 41, 42, -83));
  TEST_ASSERT_FLOAT_WITHIN(1, 111.2f, (float)MSMapCat::km(40, -83, 41, -83));
}
int main() { UNITY_BEGIN(); RUN_TEST(test_lines); RUN_TEST(test_versions); RUN_TEST(test_same_map_stored_smaller); RUN_TEST(test_search_and_box); return UNITY_END(); }
