#include <unity.h>
#include <string.h>
#include "MSCliCore.h"
using namespace MSCliCore;
void setUp() {} void tearDown() {}
static int at(const Offer* o, int n, const char* t) { for (int i = 0; i < n; i++) if (!strcmp(o[i].text, t)) return i; return -1; }

static void test_typing() {
  Offer o[12]; int n = offers("get t", F_RPT, o, 12);
  TEST_ASSERT_TRUE(at(o, n, "get tx") >= 0); TEST_ASSERT_TRUE(at(o, n, "get txdelay") >= 0);
  n = offers("adv", F_RPT, o, 12);
  TEST_ASSERT_EQUAL_STRING("advert", o[0].text); TEST_ASSERT_TRUE(o[0].complete);
  TEST_ASSERT_TRUE(at(o, n, "get advert.interval") > 0);   // a word inside comes after
  n = offers("power", F_RPT, o, 12);                       // by its meaning
  TEST_ASSERT_TRUE(at(o, n, "get tx") >= 0); TEST_ASSERT_TRUE(at(o, n, "powersaving") == 1 || at(o, n, "powersaving") == 0);
  n = offers("ra", F_RPT, o, 12);                          // its name before its meaning
  TEST_ASSERT_EQUAL_STRING("get radio", o[0].text); TEST_ASSERT_TRUE(at(o, n, "clock sync") != 0);
  n = offers("set tx", F_RPT, o, 12);
  TEST_ASSERT_TRUE(at(o, n, "set tx ") >= 0);
}
static void test_values() {
  Offer o[12]; int n = offers("set tx ", F_RPT, o, 12);
  TEST_ASSERT_EQUAL_STRING("set tx 22", o[0].text); TEST_ASSERT_TRUE(o[0].complete); TEST_ASSERT_EQUAL(5, n);
  n = offers("set repeat o", F_RPT, o, 12); TEST_ASSERT_EQUAL(2, n);
  n = offers("set loop.detect m", F_RPT, o, 12); TEST_ASSERT_EQUAL(2, n);
  TEST_ASSERT_EQUAL_STRING("set loop.detect minimal", o[0].text);
  n = offers("set repeat on", F_RPT, o, 12); TEST_ASSERT_EQUAL(0, n);   // done: nothing left to offer
}
static void test_types() {
  Offer o[40]; int n = offers("nei", F_ROOM, o, 40); TEST_ASSERT_EQUAL(-1, at(o, n, "neighbors"));
  n = offers("nei", F_RPT, o, 40); TEST_ASSERT_TRUE(at(o, n, "neighbors") >= 0);
  n = offers("", F_SENSOR, o, 40); TEST_ASSERT_TRUE(n > 4); TEST_ASSERT_EQUAL(-1, at(o, n, "neighbors"));
}
static void test_find() {
  TEST_ASSERT_EQUAL_STRING("clock sync", find("clock sync")->name);
  TEST_ASSERT_EQUAL_STRING("clock", find("clock")->name);
  TEST_ASSERT_EQUAL_STRING("tx", find("set tx 20")->name);
  TEST_ASSERT_EQUAL_STRING("region put", find("region put home")->name);
  TEST_ASSERT_EQUAL_STRING("flood.max", find("get flood.max")->name);
  TEST_ASSERT_NULL(find("hello")); TEST_ASSERT_NULL(find("get txx"));
}
static void tidied(const char* in, const char* want) { char b[80]; strcpy(b, in); tidy(b); TEST_ASSERT_EQUAL_STRING(want, b); }
static void test_tidy() {
  tidied("VEr", "ver"); tidied("  Clock Sync ", "clock sync"); tidied("Get TX", "get tx"); tidied("Set Repeat ON", "set repeat on");
  tidied("Set name My Repeater", "set name My Repeater"); tidied("Password AbC", "password AbC"); tidied("Test", "Test"); tidied("Powersaving On", "powersaving on");
  TEST_ASSERT_TRUE(asksForList("?")); TEST_ASSERT_TRUE(asksForList("Help ")); TEST_ASSERT_FALSE(asksForList("helper")); TEST_ASSERT_FALSE(asksForList("ver"));
}
static void test_needs() {
  TEST_ASSERT_TRUE(needsValue("set tx")); TEST_ASSERT_TRUE(needsValue("set tx  ")); TEST_ASSERT_FALSE(needsValue("set tx 5"));
  TEST_ASSERT_TRUE(needsValue("time")); TEST_ASSERT_FALSE(needsValue("get tx")); TEST_ASSERT_FALSE(needsValue("gps"));
  TEST_ASSERT_FALSE(needsValue("clock")); TEST_ASSERT_FALSE(needsValue("set ro.password")); TEST_ASSERT_FALSE(needsValue("something"));
}
static void test_warn() {
  TEST_ASSERT_NOT_NULL(warning("reboot")); TEST_ASSERT_NOT_NULL(warning("set radio 910,62.5,7,5")); TEST_ASSERT_NOT_NULL(warning("password abc"));
  TEST_ASSERT_NULL(warning("set radio.rxgain on")); TEST_ASSERT_NULL(warning("get radio")); TEST_ASSERT_NULL(warning("set repeat on"));
  TEST_ASSERT_NOT_NULL(warning("set repeat off"));
}
static void test_table() {   // names once per form, every setter says what it takes, everything fits its buffers
  for (int i = 0; i < CMD_N; i++) {
    TEST_ASSERT_TRUE(strlen(CMDS[i].name) < 30); TEST_ASSERT_TRUE(CMDS[i].types != 0);
    if (canSet(CMDS[i])) TEST_ASSERT_NOT_NULL_MESSAGE(CMDS[i].args, CMDS[i].name);
    if (i) TEST_ASSERT_TRUE(CMDS[i].group >= CMDS[i - 1].group);
    for (int j = 0; j < i; j++) TEST_ASSERT_TRUE_MESSAGE(strcmp(CMDS[i].name, CMDS[j].name) != 0, CMDS[i].name);
  }
}
int main() { UNITY_BEGIN(); RUN_TEST(test_typing); RUN_TEST(test_values); RUN_TEST(test_types); RUN_TEST(test_find); RUN_TEST(test_tidy); RUN_TEST(test_needs); RUN_TEST(test_warn); RUN_TEST(test_table); return UNITY_END(); }
