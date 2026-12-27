// Word suggestions and the keypad's word search (src/ui/MSPredict.*)
#include <unity.h>
#include <string.h>
#include <string>
#include "MSPredict.h"
using namespace MSPredict;

void setUp() {}
void tearDown() {}

static Word w[8];
static bool has(const char* typed, const char* want, int within = 6) {
  int n = complete(typed, w, within);
  for (int i = 0; i < n; i++) if (strcmp(w[i], want) == 0) return true;
  return false;
}
static const char* first(const char* typed) { return complete(typed, w, 6) ? w[0] : ""; }

static void test_complete() {
  TEST_ASSERT_TRUE(has("rep", "repeater"));
  TEST_ASSERT_TRUE(has("morn", "morning", 1));
  TEST_ASSERT_TRUE(has("batt", "battery", 1));
  TEST_ASSERT_TRUE(has("ward", "wardrive"));
  TEST_ASSERT_EQUAL(0, complete("", w, 6));
  TEST_ASSERT_EQUAL(0, complete("xqzj", w, 6));
  TEST_ASSERT_EQUAL(0, complete("caf\xc3\xa9", w, 6));
  TEST_ASSERT_EQUAL(0, complete("abcdefghijklmnopqrstuvw", w, 6));
  TEST_ASSERT_EQUAL(0, complete("a", w, 0));
}
static void test_capitals() {
  TEST_ASSERT_EQUAL_STRING("Morning", first("Morn"));
  TEST_ASSERT_EQUAL_STRING("MORNING", first("MORN"));
  TEST_ASSERT_EQUAL_STRING("Monday", first("monday"));
  TEST_ASSERT_EQUAL_STRING("MONDAY", first("MOND"));
  TEST_ASSERT_TRUE(has("rss", "RSSI"));
  TEST_ASSERT_TRUE(has("Rss", "RSSI"));
  TEST_ASSERT_TRUE(has("meshs", "MeshSonar"));
  TEST_ASSERT_TRUE(has("MESHS", "MESHSONAR"));
  TEST_ASSERT_EQUAL_STRING("I", first("i"));
}
static void test_apostrophe() {
  TEST_ASSERT_EQUAL_STRING("don't", first("dont"));
  TEST_ASSERT_EQUAL_STRING("Don't", first("Dont"));
  TEST_ASSERT_EQUAL_STRING("I'm", first("im"));
  TEST_ASSERT_EQUAL_STRING("don't", first("don'"));
  TEST_ASSERT_TRUE(has("well", "we'll"));
  complete("well", w, 6);
  for (int i = 0; i < 6; i++) TEST_ASSERT_TRUE(strcmp(w[i], "well") != 0);   // what is typed is not offered again
}
static std::string dig(const char* s) { std::string d; for (; *s; s++) if (char c = digitOf(*s)) d += c; return d; }
static void test_digits() {
  int ex = 0;
  int n = fromDigits(dig("hello").c_str(), w, 5, &ex);
  TEST_ASSERT_TRUE(n > 0 && ex > 0);
  TEST_ASSERT_EQUAL_STRING("hello", w[0]);
  fromDigits(dig("dont").c_str(), w, 5, &ex); TEST_ASSERT_TRUE(ex > 0);
  bool found = false; for (int i = 0; i < ex; i++) found |= strcmp(w[i], "don't") == 0;
  TEST_ASSERT_TRUE(found);
  TEST_ASSERT_EQUAL(0, fromDigits("", w, 5, &ex));
  TEST_ASSERT_EQUAL(0, fromDigits("99999999", w, 5, &ex));
  TEST_ASSERT_EQUAL(0, fromDigits("2222222222222222222222", w, 5, &ex));
  TEST_ASSERT_EQUAL('7', digitOf('S')); TEST_ASSERT_EQUAL('9', digitOf('z')); TEST_ASSERT_EQUAL(0, digitOf('1'));
}
static void test_keypad() {
  Keypad k;
  for (char c : dig("signal")) TEST_ASSERT_TRUE(k.press(c));
  TEST_ASSERT_EQUAL_STRING("signal", k.text());
  k.setCase(Keypad::FIRST); TEST_ASSERT_EQUAL_STRING("Signal", k.text());
  k.setCase(Keypad::ALL); TEST_ASSERT_EQUAL_STRING("SIGNAL", k.text());
  k.setCase(Keypad::LOWER);
  while (k.active()) { size_t n = strlen(k.text()); TEST_ASSERT_TRUE(n > 0); TEST_ASSERT_TRUE(k.back()); }
  TEST_ASSERT_EQUAL_STRING("", k.text());
  TEST_ASSERT_FALSE(k.back());
  // part of a word: as many letters as keys, then the chosen word in full
  for (char c : dig("repea")) k.press(c);
  TEST_ASSERT_EQUAL(5, (int)strlen(k.text()));
  k.next(); TEST_ASSERT_TRUE(k.picked() == 1 || k.count() == 1);
  for (int i = 0; i < 20; i++) { k.next(); TEST_ASSERT_TRUE(k.picked() < k.count()); }
  // nothing fits: still a letter for each key, and no end run over
  k.clear();
  for (int i = 0; i < 15; i++) TEST_ASSERT_TRUE(k.press('9'));
  TEST_ASSERT_FALSE(k.press('9')); TEST_ASSERT_FALSE(k.press('1')); TEST_ASSERT_FALSE(k.press('0'));
  TEST_ASSERT_EQUAL(15, (int)strlen(k.text()));
  k.next(); TEST_ASSERT_EQUAL(15, (int)strlen(k.text()));
}
// every prefix of two letters: no repeats, the order is stable, never longer than asked
static void test_all() {
  for (char a = 'a'; a <= 'z'; a++) for (char b = 'a'; b <= 'z'; b++) {
    char t[3] = { a, b, 0 };
    int n = complete(t, w, 6);
    TEST_ASSERT_TRUE(n >= 0 && n <= 6);
    for (int i = 0; i < n; i++) {
      TEST_ASSERT_TRUE(strlen(w[i]) < (size_t)WORD_MAX);
      for (int j = 0; j < i; j++) TEST_ASSERT_TRUE(strcmp(w[i], w[j]) != 0);
    }
  }
}

void test_next_letters() {
  float p[26], sum = 0;
  TEST_ASSERT_TRUE(nextLetters("batter", p)); TEST_ASSERT_TRUE(p['y' - 'a'] > 0.5f);
  TEST_ASSERT_TRUE(nextLetters("TH", p)); TEST_ASSERT_TRUE(p['e' - 'a'] > p['r' - 'a']); TEST_ASSERT_EQUAL_FLOAT(0, p['q' - 'a']);
  TEST_ASSERT_TRUE(nextLetters("", p)); for (float v : p) sum += v; TEST_ASSERT_FLOAT_WITHIN(0.001f, 1, sum);
  TEST_ASSERT_FALSE(nextLetters("zqx", p)); TEST_ASSERT_FALSE(nextLetters("a1", p));
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_complete); RUN_TEST(test_capitals); RUN_TEST(test_apostrophe);
  RUN_TEST(test_digits); RUN_TEST(test_keypad); RUN_TEST(test_all); RUN_TEST(test_next_letters);
  return UNITY_END();
}
