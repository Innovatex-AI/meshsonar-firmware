// Native tests: BLE hand-off records (src/net/MSHandRec.h): which records an app is offered, and the frame bytes.
#include <unity.h>
#include "MSHandRec.h"

using namespace MSHandRec;

static Rec rec(uint8_t len, const char* region) {
  Rec r = {};
  r.seq = 0x01020304; r.ts = 1798070000; r.ms = 250; r.lat = 45421500; r.lon = -75697200; r.snr4 = -21; r.rssi = -101; r.len = len;
  strcpy(r.region, region);
  for (int i = 0; i < len; i++) r.raw[i] = (uint8_t)(i + 1);
  return r;
}

void setUp() {}
void tearDown() {}

void test_versions() {
  TEST_ASSERT_EQUAL(2, answer(0)); TEST_ASSERT_EQUAL(2, answer(1)); TEST_ASSERT_EQUAL(2, answer(2));
  TEST_ASSERT_EQUAL(3, answer(3)); TEST_ASSERT_EQUAL(3, answer(9));
}

void test_who_is_offered_what() {
  TEST_ASSERT_TRUE(offered("CMH", "CMH", false));
  TEST_ASSERT_FALSE(offered("DAY", "CMH", false));   // an older app would file it under CMH
  TEST_ASSERT_TRUE(offered("DAY", "CMH", true));
  TEST_ASSERT_TRUE(offered("DAY", "", true));        // the radio does not know where it is now: the record does
  TEST_ASSERT_FALSE(offered("CMH", "", false));
  TEST_ASSERT_FALSE(offered("", "CMH", true));       // region not known yet
  TEST_ASSERT_FALSE(offered("", "", false));
}

void test_v2_frame_is_unchanged() {   // the layout every released app reads
  Rec r = rec(184, "YOW");
  uint8_t f[FRAME_MAX];
  TEST_ASSERT_EQUAL(2, parts(r, false));
  TEST_ASSERT_EQUAL(176, frame(f, 0xE9, r, 0, false));
  const uint8_t head[HDR] = { 0xE9, 4, 3, 2, 1, 0xF0, 0x5E, 0x2C, 0x6B, 0xFA, 0x00, 0xBC, 0x13, 0xB5, 0x02, 0xD0, 0xF3, 0x7C, 0xFB, 0xEB, 0x9B, 0, 0, 2, 184 };
  TEST_ASSERT_EQUAL_MEMORY(head, f, HDR);
  TEST_ASSERT_EQUAL_MEMORY(r.raw, f + 25, 151);
  TEST_ASSERT_EQUAL(25 + 33, frame(f, 0xE9, r, 1, false));
  TEST_ASSERT_EQUAL_MEMORY(r.raw + 151, f + 25, 33);
}

void test_v3_frame_carries_the_region() {
  for (int len = 0; len <= 184; len++) {   // every length joins back to the same packet, and no frame is over 176 bytes
    Rec r = rec((uint8_t)len, "YOW");
    uint8_t f[FRAME_MAX + 8], got[200]; size_t n = 0;
    for (uint8_t p = 0; p < parts(r, true); p++) {
      size_t k = frame(f, 0xEE, r, p, true);
      TEST_ASSERT_TRUE(k <= FRAME_MAX);
      TEST_ASSERT_EQUAL_HEX8(0xEE, f[0]);
      TEST_ASSERT_EQUAL_HEX8(KIND_REGION, f[21]);
      TEST_ASSERT_EQUAL(p, f[22]); TEST_ASSERT_EQUAL(parts(r, true), f[23]); TEST_ASSERT_EQUAL(len, f[24]);
      TEST_ASSERT_EQUAL_MEMORY("YOW", f + 25, 3);
      memcpy(got + n, f + 28, k - 28); n += k - 28;
    }
    TEST_ASSERT_EQUAL(len, n);
    if (len) TEST_ASSERT_EQUAL_MEMORY(r.raw, got, len);
  }
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_versions);
  RUN_TEST(test_who_is_offered_what);
  RUN_TEST(test_v2_frame_is_unchanged);
  RUN_TEST(test_v3_frame_carries_the_region);
  return UNITY_END();
}
