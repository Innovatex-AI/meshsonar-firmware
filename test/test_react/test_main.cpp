// Native tests: emoji reactions of other MeshCore apps (src/ui/MSReact.cpp). The values are the phone app's own test values.
#include <unity.h>
#include <stdio.h>
#include <string.h>
#include "MSReact.h"
#include "../support/sha256_lite.h"

void setUp() {}
void tearDown() {}
using MSReact::Reaction;

void test_hashes() {
  char h[9];
  MSReact::longHash("Hello mesh", 1733400000, false, sha256_lite, h); TEST_ASSERT_EQUAL_STRING("zd3bpqv3", h);
  MSReact::longHash("ok", 0, false, sha256_lite, h); TEST_ASSERT_EQUAL_STRING("e1bsy6zx", h);
  // heard on the air on Public, Dec 25 2026: r:eb83:02 names this message
  MSReact::shortHash("HO's everywhere tonight for some reason", 1798250067, "CDPMobile", h); TEST_ASSERT_EQUAL_STRING("eb83", h);
}

static void emoji_is(const char* wire, const char* emoji, const char* target) {
  Reaction r;
  TEST_ASSERT_TRUE_MESSAGE(MSReact::parse(wire, r), wire);
  TEST_ASSERT_EQUAL_STRING(emoji, r.emoji); TEST_ASSERT_EQUAL_STRING(target, r.target);
}
void test_reads_every_form() {
  emoji_is("r:0000:00", "👍", ""); emoji_is("r:0000:01", "❤️", ""); emoji_is("r:eb83:02", "😂", ""); emoji_is("r:0000:05", "🔥", "");
  emoji_is("r:0000:06", "😀", ""); emoji_is("r:0000:b7", "🚀", "");
  emoji_is("@[Bob]👍\nzd3bpqv3", "👍", "Bob"); emoji_is("❤️@[Bob]\nZD3BPQV3", "❤️", "Bob"); emoji_is("😂\nzd3bpqv3", "😂", "");
  emoji_is("@[a]b]👍🏽\nzd3bpqv3", "👍🏽", "a]b"); emoji_is("🇺🇸\nzd3bpqv3", "🇺🇸", ""); emoji_is("❤️‍🔥\nzd3bpqv3", "❤️‍🔥", ""); emoji_is("1️⃣\nzd3bpqv3", "1️⃣", "");
}

void test_leaves_ordinary_text() {
  Reaction r; char b[48];
  for (const char* t : {"hello\nabcdefgh", "👍 nice\nzd3bpqv3", "👍", "@[Bob] hi", "ok\nfine", "r:eb83:b8", "r:eb83:2", "r:EB83:02", "r:eb83:02 ok", "r: 02", "",
                        "\nabcdefgh", "@[\nabcdefgh", "@[]\nabcdefgh", "]\nabcdefgh", "\xF0\x9F\nabcdefgh", "👍👍\nabcdefgh"}) {
    TEST_ASSERT_TRUE_MESSAGE(!MSReact::parse(t, r), t);
    TEST_ASSERT_TRUE(MSReact::shown(t, b, sizeof(b)) == t);
  }
  TEST_ASSERT_EQUAL_STRING("Reacted 😂", MSReact::shown("r:eb83:02", b, sizeof(b)));
}

void test_names_its_message() {
  Reaction r; char w[40], h[9];
  TEST_ASSERT_TRUE(MSReact::parse("r:eb83:02", r));
  TEST_ASSERT_TRUE(MSReact::names(r, "HO's everywhere tonight for some reason", 1798250067, "CDPMobile", false, sha256_lite));
  TEST_ASSERT_FALSE(MSReact::names(r, "HO's everywhere tonight for some reason", 1798250068, "CDPMobile", false, sha256_lite));
  TEST_ASSERT_TRUE(MSReact::parse("@[Bob]👍\nzd3bpqv3", r));
  TEST_ASSERT_TRUE(MSReact::names(r, "Hello mesh", 1733400000, "Bob", false, sha256_lite));
  TEST_ASSERT_FALSE(MSReact::names(r, "Hello mesh", 1733400000, "Zed", false, sha256_lite));
  MSReact::longHash("Meet at the tower", 0, true, sha256_lite, h); snprintf(w, sizeof(w), "@[A1B2C3D4]👍\n%s", h);
  TEST_ASSERT_TRUE(MSReact::parse(w, r));
  TEST_ASSERT_TRUE(MSReact::names(r, "Meet at the tower", 1733400000, "Ann", true, sha256_lite));   // a room post: no time in the hash
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_hashes); RUN_TEST(test_reads_every_form); RUN_TEST(test_leaves_ordinary_text); RUN_TEST(test_names_its_message);
  return UNITY_END();
}
