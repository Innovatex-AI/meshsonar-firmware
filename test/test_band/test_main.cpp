// Native tests: radio settings check before Save (src/ui/MSBand.h, used by the Radio page and "radio try").
#include <unity.h>
#include <string.h>
#include "MSBand.h"

using namespace MSBand;

void setUp() {}
void tearDown() {}

void test_us_preset_ok() {
  TEST_ASSERT_EQUAL(OK, check(910.525f, 62.5f, 7, 5, 22, 22));
  TEST_ASSERT_EQUAL(OK, check(906.875f, 250.0f, 11, 5, 20, 22));
}

void test_channel_edges_inside_band() {
  TEST_ASSERT_EQUAL(OK, check(902.250f, 500.0f, 7, 5, 10, 22));        // 902.000-902.500: touches the edge
  TEST_ASSERT_EQUAL(FREQ_OUT, check(902.200f, 500.0f, 7, 5, 10, 22));  // starts at 901.950
  TEST_ASSERT_EQUAL(OK, check(927.9375f, 125.0f, 7, 5, 10, 22));       // ends at 928.000
  TEST_ASSERT_EQUAL(FREQ_OUT, check(927.950f, 125.0f, 7, 5, 10, 22));  // ends at 928.0125
  TEST_ASSERT_EQUAL(FREQ_OUT, check(869.525f, 250.0f, 11, 5, 10, 22)); // EU 868
  TEST_ASSERT_EQUAL(FREQ_OUT, check(433.0f, 125.0f, 7, 5, 10, 22));
}

void test_tx_limits() {
  TEST_ASSERT_EQUAL(TX_HIGH, check(910.525f, 62.5f, 7, 5, 23, 22));
  TEST_ASSERT_EQUAL(OK, check(910.525f, 62.5f, 7, 5, -9, 22));
  TEST_ASSERT_EQUAL(TX_LOW, check(910.525f, 62.5f, 7, 5, -10, 22));
}

void test_lora_params() {
  TEST_ASSERT_EQUAL(BW_BAD, check(910.525f, 100.0f, 7, 5, 10, 22));
  TEST_ASSERT_EQUAL(SF_BAD, check(910.525f, 62.5f, 13, 5, 10, 22));
  TEST_ASSERT_EQUAL(SF_BAD, check(910.525f, 62.5f, 4, 5, 10, 22));
  TEST_ASSERT_EQUAL(CR_BAD, check(910.525f, 62.5f, 7, 9, 10, 22));
}

void test_messages() {
  char b[160];
  message(FREQ_OUT, 927.95f, 125.0f, 10, 22, b, sizeof(b));
  TEST_ASSERT_NOT_NULL(strstr(b, "outside the US band (902-928 MHz)"));
  TEST_ASSERT_NOT_NULL(strstr(b, "927.8875-928.0125"));
  message(TX_HIGH, 910.525f, 62.5f, 30, 22, b, sizeof(b));
  TEST_ASSERT_NOT_NULL(strstr(b, "30 dBm is above this radio's limit of 22 dBm"));
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_us_preset_ok);
  RUN_TEST(test_channel_edges_inside_band);
  RUN_TEST(test_tx_limits);
  RUN_TEST(test_lora_params);
  RUN_TEST(test_messages);
  return UNITY_END();
}
