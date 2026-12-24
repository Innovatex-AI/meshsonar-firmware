// Native tests: Phase 6 radio maths (src/ui/MSRfMath.*): SX1262 sensitivity, link budget, free-space range, the Hear me
// verdict and sort, trace colours and the channel scan band plan.
#include <unity.h>
#include "MSRfMath.h"

using namespace MSRf;

void setUp() {}
void tearDown() {}

void test_snr_limits() {
  TEST_ASSERT_EQUAL_FLOAT(-7.5f, snrLimit(7));
  TEST_ASSERT_EQUAL_FLOAT(-20.0f, snrLimit(12));
  TEST_ASSERT_EQUAL_FLOAT(-2.5f, snrLimit(5));
  TEST_ASSERT_EQUAL_FLOAT(-20.0f, snrLimit(14));   // clamped
  TEST_ASSERT_EQUAL_FLOAT(-2.5f, snrLimit(3));
}

void test_sensitivity_matches_datasheet() {
  // SX1261/2 datasheet: SF7/125 kHz about -124 dBm, SF12/125 kHz -137 dBm
  TEST_ASSERT_FLOAT_WITHIN(0.1f, -124.5f, sensitivityDbm(7, 125.0f));
  TEST_ASSERT_FLOAT_WITHIN(0.1f, -137.0f, sensitivityDbm(12, 125.0f));
  // halving the bandwidth gains 3 dB: the MeshCore US preset SF7 / 62.5 kHz
  TEST_ASSERT_FLOAT_WITHIN(0.1f, -127.5f, sensitivityDbm(7, 62.5f));
  TEST_ASSERT_FLOAT_WITHIN(0.1f, -130.0f, sensitivityDbm(8, 62.5f));
  TEST_ASSERT_FLOAT_WITHIN(0.1f, -118.5f, sensitivityDbm(7, 500.0f));
  // every SF step is 2.5 dB better at the same bandwidth
  for (int sf = 6; sf <= 12; sf++) TEST_ASSERT_FLOAT_WITHIN(0.01f, -2.5f, sensitivityDbm(sf, 250.0f) - sensitivityDbm(sf - 1, 250.0f));
}

void test_symbol_time_and_cad() {
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 2.048f, symbolMs(7, 62.5f));
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 32.768f, symbolMs(12, 125.0f));
  TEST_ASSERT_TRUE(cadPractical(7, 62.5f));
  TEST_ASSERT_TRUE(cadPractical(9, 125.0f));    // 4.1 ms symbols
  TEST_ASSERT_FALSE(cadPractical(12, 62.5f));   // 65 ms symbols: too slow for a scan step
}

void test_fspl_round_trip() {
  // 1 km at 915 MHz: 20 log10(915) + 32.44 = 91.67 dB
  TEST_ASSERT_FLOAT_WITHIN(0.02f, 91.67f, fsplDb(1.0f, 915.0f));
  TEST_ASSERT_FLOAT_WITHIN(0.02f, 111.67f, fsplDb(10.0f, 915.0f));
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 10.0f, fsplKm(fsplDb(10.0f, 915.0f), 915.0f));
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 0.0f, fsplDb(0, 915.0f));
}

void test_link_budget() {
  Budget b = { 21.0f, 3.0f, 2.0f, 1.0f, 10.0f, 7, 62.5f, 910.525f };
  BudgetOut o = linkBudget(b);
  TEST_ASSERT_FLOAT_WITHIN(0.1f, -127.5f, o.sens_dbm);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 23.0f, o.eirp_dbm);                 // 21 + 3 - 1
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 152.5f, o.max_loss_db);              // 23 + 2 + 127.5
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 142.5f, o.usable_loss_db);
  TEST_ASSERT_FLOAT_WITHIN(0.05f, o.max_loss_db, fsplDb(o.fs_km, 910.525f));
  TEST_ASSERT_TRUE(o.fs_margin_km < o.fs_km);
  // 10 dB of margin is about a third of the distance (10^(10/20) = 3.16)
  TEST_ASSERT_FLOAT_WITHIN(0.02f, 3.162f, o.fs_km / o.fs_margin_km);
  b.margin_db = -5; o = linkBudget(b);                                 // a negative margin counts as none
  TEST_ASSERT_FLOAT_WITHIN(0.01f, o.max_loss_db, o.usable_loss_db);
}

void test_verdicts() {
  // SF7: floor -7.5 dB; good from +2.5, poor below -2.5
  TEST_ASSERT_EQUAL(V_GOOD, hearVerdict(6.0f, 4.0f, 7));
  TEST_ASSERT_EQUAL(V_USABLE, hearVerdict(1.0f, 8.0f, 7));
  TEST_ASSERT_EQUAL(V_THEY_POOR, hearVerdict(-4.0f, 8.0f, 7));
  TEST_ASSERT_EQUAL(V_YOU_POOR, hearVerdict(8.0f, -6.0f, 7));
  TEST_ASSERT_EQUAL(V_WEAK_BOTH, hearVerdict(-5.0f, -3.0f, 7));
  // the same SNR is fine at SF12 (floor -20 dB)
  TEST_ASSERT_EQUAL(V_GOOD, hearVerdict(-5.0f, -3.0f, 12));
  // exactly on the edges
  TEST_ASSERT_EQUAL(V_GOOD, hearVerdict(2.5f, 2.5f, 7));
  TEST_ASSERT_EQUAL(V_USABLE, hearVerdict(-2.5f, 2.5f, 7));
  TEST_ASSERT_EQUAL_STRING("Good two-way link", verdictText(V_GOOD));
  TEST_ASSERT_EQUAL_STRING("They hear you poorly", verdictText(V_THEY_POOR));
}

void test_sort_by_weaker_direction() {
  Link a[5] = { { 40, -20, 0 }, { 8, 12, 1 }, { -30, -30, 2 }, { 12, 8, 3 }, { 20, 20, 4 } };
  sortByWeaker(a, 5);
  // weaker halves: 0:-20 1:8 2:-30 3:8 4:20 -> 4, then 1 and 3 (tie on 8, other halves 12 and 12: input order kept), 0, 2
  TEST_ASSERT_EQUAL_UINT8(4, a[0].idx);
  TEST_ASSERT_EQUAL_UINT8(1, a[1].idx);
  TEST_ASSERT_EQUAL_UINT8(3, a[2].idx);
  TEST_ASSERT_EQUAL_UINT8(0, a[3].idx);
  TEST_ASSERT_EQUAL_UINT8(2, a[4].idx);
  Link b[2] = { { 0, 4, 0 }, { 0, 30, 1 } };   // same weaker half: the stronger other half first
  sortByWeaker(b, 2);
  TEST_ASSERT_EQUAL_UINT8(1, b[0].idx);
  sortByWeaker(b, 0);   // empty is fine
}

void test_trace_quality() {
  TEST_ASSERT_EQUAL(Q_GOOD, snrQuality(5.0f, 7));
  TEST_ASSERT_EQUAL(Q_FAIR, snrQuality(0.0f, 7));
  TEST_ASSERT_EQUAL(Q_POOR, snrQuality(-6.0f, 7));
  TEST_ASSERT_EQUAL(Q_GOOD, snrQuality(-6.0f, 11));   // floor -17.5
}

void test_band_plan() {
  Band us = scanBand(910.525f);
  TEST_ASSERT_EQUAL_INT(26, us.n);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 902.5f, bandFreq(us, 0));
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 927.5f, bandFreq(us, 25));
  TEST_ASSERT_EQUAL_INT(8, bandIndex(us, 910.525f));
  TEST_ASSERT_EQUAL_INT(0, bandIndex(us, 902.0f));
  TEST_ASSERT_EQUAL_INT(25, bandIndex(us, 928.0f));
  TEST_ASSERT_EQUAL_INT(-1, bandIndex(us, 901.9f));
  TEST_ASSERT_EQUAL_INT(-1, bandIndex(us, 928.5f));
  Band eu = scanBand(869.525f);
  TEST_ASSERT_EQUAL_INT(28, eu.n);
  TEST_ASSERT_EQUAL_INT(26, bandIndex(eu, 869.525f));
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 869.625f, bandFreq(eu, 26));
  Band b433 = scanBand(433.875f);
  TEST_ASSERT_EQUAL_INT(7, b433.n);
  TEST_ASSERT_EQUAL_INT(3, bandIndex(b433, 433.875f));
  Band other = scanBand(950.0f);   // outside the known bands: centred, inside the chip's 150-960 MHz range
  TEST_ASSERT_EQUAL_INT(26, other.n);
  TEST_ASSERT_TRUE(bandFreq(other, 25) <= 959.5f);
  TEST_ASSERT_TRUE(bandIndex(other, 950.0f) >= 0);
  for (int i = 0; i < 4; i++) { Band x = scanBand(i == 0 ? 910.0f : i == 1 ? 868.0f : i == 2 ? 434.0f : 800.0f); TEST_ASSERT_TRUE(x.n <= SCAN_MAX); }
}

void test_hata_ground_range() {
  // reference values from a Python implementation of the same formula (910.525 MHz, 15 m / 1.5 m)
  TEST_ASSERT_FLOAT_WITHIN(0.05f, 120.72f, MSRf::hataDb(1.0f, 910.525f, 15.0f, 1.5f));
  TEST_ASSERT_FLOAT_WITHIN(0.05f, 157.92f, MSRf::hataDb(10.0f, 910.525f, 15.0f, 1.5f));
  TEST_ASSERT_FLOAT_WITHIN(0.05f, 11.73f, MSRf::hataKm(160.5f, 910.525f, 15.0f, 1.5f));
  TEST_ASSERT_FLOAT_WITHIN(0.05f, 6.32f, MSRf::hataKm(150.5f, 910.525f, 15.0f, 1.5f));
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 5.0f, MSRf::hataKm(MSRf::hataDb(5.0f, 910.525f, 15.0f, 1.5f), 910.525f, 15.0f, 1.5f));
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 21.0f, MSRf::horizonKm(15.0f, 1.5f));
  TEST_ASSERT_EQUAL_FLOAT(200.0f, MSRf::hataKm(400.0f, 910.525f, 15.0f, 1.5f));   // clamped
}

void test_coverage_band() {   // the site's bandOf / the app's coverageBandOf at SF7 (floor -7.5 dB)
  TEST_ASSERT_EQUAL(0, coverageBand(false, true, 9, 7));
  TEST_ASSERT_EQUAL(6, coverageBand(true, false, 0, 7));
  TEST_ASSERT_EQUAL(1, coverageBand(true, true, -8, 7));
  TEST_ASSERT_EQUAL(2, coverageBand(true, true, -7.5f, 7));
  TEST_ASSERT_EQUAL(2, coverageBand(true, true, -3, 7));
  TEST_ASSERT_EQUAL(3, coverageBand(true, true, -2.5f, 7));
  TEST_ASSERT_EQUAL(4, coverageBand(true, true, 3, 7));
  TEST_ASSERT_EQUAL(5, coverageBand(true, true, 7.5f, 7));
}

void test_battery_percent() {
  // at the curve's own end points it is the app's curve
  const int v[] = { 3200, 3300, 3500, 3650, 3700, 3800, 3900, 4000, 4100, 4200, 4300 }, p[] = { 0, 0, 5, 23, 30, 50, 70, 82, 92, 100, 100 };
  for (int i = 0; i < 11; i++) TEST_ASSERT_INT_WITHIN(1, p[i], batteryPercent(v[i], 3300, 4200));
  TEST_ASSERT_EQUAL(100, batteryPercent(4150, 3300, 4150));   // the radio's default full point
  TEST_ASSERT_EQUAL(0, batteryPercent(3400, 3400, 4100));
  for (int mv = 3000; mv < 4400; mv++) TEST_ASSERT_TRUE(batteryPercent(mv + 1, 3300, 4150) >= batteryPercent(mv, 3300, 4150));
  TEST_ASSERT_EQUAL(batteryPercent(3800, 3300, 4150), batteryPercent(3800, 4000, 4000));   // a broken scale falls back
}

int main(int argc, char** argv) {
  (void)argc; (void)argv;
  UNITY_BEGIN();
  RUN_TEST(test_snr_limits);
  RUN_TEST(test_sensitivity_matches_datasheet);
  RUN_TEST(test_symbol_time_and_cad);
  RUN_TEST(test_fspl_round_trip);
  RUN_TEST(test_link_budget);
  RUN_TEST(test_verdicts);
  RUN_TEST(test_sort_by_weaker_direction);
  RUN_TEST(test_trace_quality);
  RUN_TEST(test_band_plan);
  RUN_TEST(test_hata_ground_range);
  RUN_TEST(test_coverage_band);
  RUN_TEST(test_battery_percent);
  return UNITY_END();
}
