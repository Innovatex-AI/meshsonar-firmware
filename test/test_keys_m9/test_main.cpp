// Native tests: the ThinkNode M9's keyboard chip (src/board/MSKeysM9Core.h): one press, one letter.
#include <unity.h>
#include "MSKeysM9Core.h"

using namespace MSKeysM9;
void setUp() {}
void tearDown() {}

static Guard g; static uint32_t now;
static bool press(uint8_t c, uint32_t after) { now += after; pressed(g, 0, now); return pressed(g, c, now); }   // the chip is empty in between
static void fresh() { g = Guard(); now = 10000; }

void test_empty_is_no_key() { fresh(); TEST_ASSERT_FALSE(pressed(g, 0x00, 1)); TEST_ASSERT_FALSE(pressed(g, 0xFF, 2)); TEST_ASSERT_TRUE(pressed(g, 'a', 3)); }
void test_a_key_that_comes_twice_is_one_press() {
  fresh();
  TEST_ASSERT_TRUE(press('t', 0)); TEST_ASSERT_FALSE(press('t', 30)); TEST_ASSERT_TRUE(press('h', 200)); TEST_ASSERT_FALSE(press('h', 60));
}
void test_double_letters_are_written() {
  fresh();
  for (const char* p = "hel"; *p; p++) TEST_ASSERT_TRUE(press(*p, 180));
  TEST_ASSERT_TRUE(press('l', 180)); TEST_ASSERT_TRUE(press('o', 180));
  fresh();                                 // a slow writer: 600 ms a letter
  for (const char* p = "hel"; *p; p++) TEST_ASSERT_TRUE(press(*p, 600));
  TEST_ASSERT_FALSE(press('l', 200)); TEST_ASSERT_TRUE(press('l', 600));
}
void test_a_pause_does_not_change_the_pace() {
  fresh(); press('a', 0); press('b', 150); press('c', 150); uint32_t p = g.pace; press('d', 4000);
  TEST_ASSERT_EQUAL_UINT32(p, g.pace);
}
void test_arrows_repeat_quickly() { fresh(); TEST_ASSERT_TRUE(press(0xB6, 0)); TEST_ASSERT_FALSE(press(0xB6, 40)); TEST_ASSERT_TRUE(press(0xB6, 90)); TEST_ASSERT_TRUE(press(0xB6, 90)); }
void test_88_is_a_key_only_after_an_empty_read() {
  fresh();
  TEST_ASSERT_FALSE(pressed(g, 0x88, now)); TEST_ASSERT_FALSE(pressed(g, 0x88, now + 500));   // the chip whose empty value is 0x88
  TEST_ASSERT_TRUE(press(0x88, 1000));
}
void test_every_key_has_its_meaning() {
  for (int c = 0x20; c < 0x7F; c++) TEST_ASSERT_EQUAL_HEX8(c, key(c));
  const uint8_t same[] = { 0x0D, 0x08, 0x89, 0xB4, 0xB5, 0xB6, 0xB7, 0x81, 0x82, 0x83, 0x84, 0x85, 0x90 };
  for (uint8_t c : same) TEST_ASSERT_EQUAL_HEX8(c, key(c));
  TEST_ASSERT_EQUAL_HEX8(0x1B, key(0x86)); TEST_ASSERT_EQUAL_HEX8(0x84, key(0x87)); TEST_ASSERT_EQUAL_HEX8(0x83, key(0x88)); TEST_ASSERT_EQUAL_HEX8(0x83, key(0xA3));
  TEST_ASSERT_EQUAL_HEX8(0, key(0xC0)); TEST_ASSERT_EQUAL_HEX8(0, key(0x01));
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_empty_is_no_key); RUN_TEST(test_a_key_that_comes_twice_is_one_press); RUN_TEST(test_double_letters_are_written);
  RUN_TEST(test_a_pause_does_not_change_the_pace); RUN_TEST(test_arrows_repeat_quickly); RUN_TEST(test_88_is_a_key_only_after_an_empty_read);
  RUN_TEST(test_every_key_has_its_meaning);
  return UNITY_END();
}
