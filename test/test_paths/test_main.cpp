// Native tests: the paths of one message (src/ui/MSPathCore.cpp)
#include <unity.h>
#include <string.h>
#include <stdlib.h>
#include "MSPathCore.h"
using namespace MSPathCore;
static Rec all[KEEP + WAIT];
void setUp() { memset(all, 0, sizeof(all)); }
void tearDown() {}
static uint8_t L(int hops, int size) { return (uint8_t)(hops | (size - 1) << 6); }

void test_same_repeaters_are_one_path() {
  Rec r = {}; r.t0 = 1000;
  const uint8_t a[] = { 0x3C, 0x11, 0x5A, 0x22 }, b[] = { 0x5A, 0x22, 0x3C, 0x11 };
  TEST_ASSERT_TRUE(add(r, L(2, 2), a, 10, -90, 1000));
  TEST_ASSERT_FALSE(add(r, L(2, 2), a, 24, -80, 1700));    // heard again, stronger
  TEST_ASSERT_TRUE(add(r, L(2, 2), b, -4, -110, 2250));    // the other way round is another path
  TEST_ASSERT_TRUE(add(r, L(1, 2), a, -4, -110, 2300));    // a shorter one too
  TEST_ASSERT_TRUE(add(r, 0, a, 40, -50, 2400));           // straight from the sender
  TEST_ASSERT_EQUAL(4, r.n); TEST_ASSERT_EQUAL(2, r.p[0].copies); TEST_ASSERT_EQUAL(24, r.p[0].snr4); TEST_ASSERT_EQUAL(-80, r.p[0].rssi);
  TEST_ASSERT_EQUAL(0, r.p[0].dt100); TEST_ASSERT_EQUAL(12, r.p[1].dt100); TEST_ASSERT_EQUAL(0, r.p[3].hops());
  TEST_ASSERT_EQUAL(5, copies(r));
}
void test_other_id_size_is_the_same_path() {
  Rec r = {}; const uint8_t one[] = { 0x3C, 0x5A }, two[] = { 0x3C, 0x11, 0x5A, 0x22 }, other[] = { 0x3C, 0x11, 0x5B, 0x22 };
  TEST_ASSERT_TRUE(add(r, L(2, 1), one, 0, 0, 0)); TEST_ASSERT_FALSE(add(r, L(2, 2), two, 0, 0, 0)); TEST_ASSERT_TRUE(add(r, L(2, 2), other, 0, 0, 0));
  TEST_ASSERT_EQUAL(2, r.n); TEST_ASSERT_EQUAL(2, r.p[0].size()); TEST_ASSERT_TRUE(memcmp(two, r.p[0].hop, 4) == 0);
}
void test_limits() {
  Rec r = {}; uint8_t h[64] = {};
  TEST_ASSERT_FALSE(add(r, L(33, 2), h, 0, 0, 0)); TEST_ASSERT_FALSE(add(r, L(1, 4), h, 0, 0, 0)); TEST_ASSERT_EQUAL(0, r.n);
  TEST_ASSERT_TRUE(add(r, L(32, 2), h, 0, 0, 0)); TEST_ASSERT_TRUE(add(r, L(63, 1), h, 0, 0, 0));
  for (int i = 0; i < 20; i++) { h[0] = 1 + i; add(r, L(3, 1), h, 0, 0, 0); }
  TEST_ASSERT_EQUAL(MAX_PATHS, r.n); TEST_ASSERT_EQUAL(10, r.more); TEST_ASSERT_EQUAL(22, copies(r));
}
void test_store_from_packet_to_message() {
  Store s; s.recs = all; const uint8_t h1[8] = { 1 }, h2[8] = { 2 }, zero[8] = {}, p[] = { 0x3C };
  add(*s.wait(h1, 100), L(1, 1), p, 0, 0, 100);
  TEST_ASSERT_NULL(s.byId(7)); TEST_ASSERT_NULL(s.byHash(zero)); TEST_ASSERT_NULL(s.claim(h2, 7));
  Rec* r = s.claim(h1, 7); TEST_ASSERT_NOT_NULL(r); TEST_ASSERT_EQUAL(1, r->n); TEST_ASSERT_TRUE(s.byHash(h1) == r); TEST_ASSERT_TRUE(s.byId(7) == r);
  for (int i = 0; i < 3 * WAIT; i++) { uint8_t h[8] = { 9, (uint8_t)(i + 1) }; s.wait(h, 200); }   // other traffic never pushes a message out
  TEST_ASSERT_TRUE(s.byHash(h1) == r);
  Rec* o = s.make(8, h2, 50); TEST_ASSERT_TRUE(s.make(8, h1, 60) == o); TEST_ASSERT_EQUAL(50, o->t0);
}
void test_saved_and_read_again() {
  static Rec back[KEEP + WAIT]; memset(back, 0, sizeof(back)); static uint8_t f[40000];
  Store s; s.recs = all; srand(5);
  for (uint32_t id = 1; id <= 150; id++) {
    uint8_t h[8]; for (auto& x : h) x = 1 + rand() % 255;
    Rec* r = s.make(id, h, 0); int n = 1 + rand() % 5;
    for (int i = 0; i < n; i++) { uint8_t p[64]; for (auto& x : p) x = rand(); int sz = 1 + rand() % 3; add(*r, L(rand() % 12, sz), p, rand() % 40 - 20, -90, i * 300); }
  }
  size_t len = s.save(f, sizeof(f)); TEST_ASSERT_TRUE(len > 0);
  Store t; t.recs = back; TEST_ASSERT_EQUAL(KEEP, t.load(f, len));
  for (uint32_t id = 150 - KEEP + 1; id <= 150; id++) {
    Rec *a = s.byId(id), *b = t.byId(id); TEST_ASSERT_NOT_NULL(b); TEST_ASSERT_EQUAL(a->n, b->n);
    for (int i = 0; i < a->n; i++) { TEST_ASSERT_TRUE(same(a->p[i], b->p[i].len, b->p[i].hop)); TEST_ASSERT_EQUAL(a->p[i].dt100, b->p[i].dt100); TEST_ASSERT_EQUAL(a->p[i].snr4, b->p[i].snr4); }
  }
  uint8_t h[8] = { 7 }; t.make(999, h, 0); TEST_ASSERT_NULL(t.byId(150 - KEEP + 1)); TEST_ASSERT_NOT_NULL(t.byId(150));   // the oldest goes first
  size_t small = s.save(f, 200); TEST_ASSERT_TRUE(small > 0 && small <= 200);
  memset(back, 0, sizeof(back)); Store u; u.recs = back; TEST_ASSERT_TRUE(u.load(f, small) > 0); TEST_ASSERT_NOT_NULL(u.byId(150));   // no room: the newest are kept
}
void test_broken_files_are_harmless() {
  static uint8_t f[300]; Store s; s.recs = all; srand(9);
  for (int k = 0; k < 20000; k++) { for (auto& x : f) x = rand() % (k & 1 ? 256 : 14); s.load(f, rand() % sizeof(f)); }
  for (auto& r : all) { TEST_ASSERT_TRUE(r.n <= MAX_PATHS); for (int i = 0; i < r.n; i++) TEST_ASSERT_TRUE(valid(r.p[i].len)); }
}
int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_same_repeaters_are_one_path); RUN_TEST(test_other_id_size_is_the_same_path); RUN_TEST(test_limits);
  RUN_TEST(test_store_from_packet_to_message); RUN_TEST(test_saved_and_read_again); RUN_TEST(test_broken_files_are_harmless);
  return UNITY_END();
}
