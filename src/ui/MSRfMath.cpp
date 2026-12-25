// MeshSonar Firmware (GPL-3.0). Pure radio maths for the Phase 6 tools: see MSRfMath.h.
#include "MSRfMath.h"
#include <math.h>

namespace MSRf {

static const float SNR_FLOOR[8] = { -2.5f, -5.0f, -7.5f, -10.0f, -12.5f, -15.0f, -17.5f, -20.0f };   // SF5..SF12

static int clamp_sf(int sf) { return sf < 5 ? 5 : sf > 12 ? 12 : sf; }

float snrLimit(int sf) { return SNR_FLOOR[clamp_sf(sf) - 5]; }

float sensitivityDbm(int sf, float bw_khz, float nf_db) {
  if (bw_khz <= 0) bw_khz = 125.0f;
  return -174.0f + 10.0f * log10f(bw_khz * 1000.0f) + nf_db + snrLimit(sf);
}

float symbolMs(int sf, float bw_khz) {
  if (bw_khz <= 0) bw_khz = 125.0f;
  return (float)(1UL << clamp_sf(sf)) / bw_khz;
}

bool cadPractical(int sf, float bw_khz) { return symbolMs(sf, bw_khz) * 4.0f <= 40.0f; }

float fsplDb(float km, float mhz) {
  if (km <= 0 || mhz <= 0) return 0;
  return 20.0f * log10f(km) + 20.0f * log10f(mhz) + 32.44f;
}

float fsplKm(float loss_db, float mhz) {
  if (mhz <= 0) return 0;
  return powf(10.0f, (loss_db - 32.44f - 20.0f * log10f(mhz)) / 20.0f);
}

float hataDb(float km, float mhz, float hb, float hm) {
  if (km <= 0 || mhz <= 0 || hb <= 0) return 0;
  float lf = log10f(mhz);
  float a = (1.1f * lf - 0.7f) * hm - (1.56f * lf - 0.8f);
  float urban = 69.55f + 26.16f * lf - 13.82f * log10f(hb) - a + (44.9f - 6.55f * log10f(hb)) * log10f(km);
  float l28 = log10f(mhz / 28.0f);
  return urban - 2.0f * l28 * l28 - 5.4f;
}
float hataKm(float loss_db, float mhz, float hb, float hm) {
  if (mhz <= 0 || hb <= 0) return 0;
  float at1 = hataDb(1.0f, mhz, hb, hm), slope = 44.9f - 6.55f * log10f(hb);
  float km = powf(10.0f, (loss_db - at1) / slope);
  return km < 0.05f ? 0.05f : km > 200.0f ? 200.0f : km;
}
float horizonKm(float h1, float h2) { return 4.12f * (sqrtf(h1 > 0 ? h1 : 0) + sqrtf(h2 > 0 ? h2 : 0)); }

BudgetOut linkBudget(const Budget& b) {
  BudgetOut o;
  o.sens_dbm = sensitivityDbm(b.sf, b.bw_khz);
  o.eirp_dbm = b.tx_dbm + b.gain_tx_dbi - b.loss_db;
  o.max_loss_db = o.eirp_dbm + b.gain_rx_dbi - o.sens_dbm;
  o.usable_loss_db = o.max_loss_db - (b.margin_db > 0 ? b.margin_db : 0);
  o.fs_km = fsplKm(o.max_loss_db, b.freq_mhz);
  o.fs_margin_km = fsplKm(o.usable_loss_db, b.freq_mhz);
  o.ground_km = hataKm(o.max_loss_db, b.freq_mhz, RANGE_HB_M, RANGE_HM_M);
  o.ground_margin_km = hataKm(o.usable_loss_db, b.freq_mhz, RANGE_HB_M, RANGE_HM_M);
  o.horizon_km = horizonKm(RANGE_HB_M, RANGE_HM_M);
  return o;
}

Verdict hearVerdict(float snr_out_db, float snr_in_db, int sf) {
  float lim = snrLimit(sf);
  float mo = snr_out_db - lim, mi = snr_in_db - lim;
  bool po = mo < POOR_MARGIN_DB, pi = mi < POOR_MARGIN_DB;
  if (po && pi) return V_WEAK_BOTH;
  if (po) return V_THEY_POOR;
  if (pi) return V_YOU_POOR;
  if (mo >= GOOD_MARGIN_DB && mi >= GOOD_MARGIN_DB) return V_GOOD;
  return V_USABLE;
}

const char* verdictShort(Verdict v) {   // beside the buttons on Discover: 90 px
  switch (v) {
    case V_GOOD: return "Good link";
    case V_USABLE: return "Usable link";
    case V_THEY_POOR: return "Hears us weak";
    case V_YOU_POOR: return "Heard weak";
    case V_WEAK_BOTH: return "Weak both";
  }
  return "?";
}
const char* verdictText(Verdict v) {
  switch (v) {
    case V_GOOD: return "Good two-way link";
    case V_USABLE: return "Usable two-way link, little to spare";
    case V_THEY_POOR: return "They hear you poorly";
    case V_YOU_POOR: return "You hear them poorly";
    case V_WEAK_BOTH: return "Weak both ways";
  }
  return "?";
}

void sortByWeaker(Link* a, int n) {   // insertion sort: at most 24 rows, stable
  for (int i = 1; i < n; i++) {
    Link x = a[i]; int j = i - 1;
    auto better = [](const Link& p, const Link& q) {   // p before q
      int wp = weaker4(p), wq = weaker4(q);
      if (wp != wq) return wp > wq;
      int sp = p.out4 + p.in4 - wp, sq = q.out4 + q.in4 - wq;   // the stronger half
      return sp > sq;
    };
    while (j >= 0 && better(x, a[j])) { a[j + 1] = a[j]; j--; }
    a[j + 1] = x;
  }
}

Quality snrQuality(float snr_db, int sf) {
  float m = snr_db - snrLimit(sf);
  if (m >= GOOD_MARGIN_DB) return Q_GOOD;
  if (m >= POOR_MARGIN_DB) return Q_FAIR;
  return Q_POOR;
}

int coverageBand(bool heard, bool has_snr, float snr_db, int sf) {
  if (!heard) return 0;
  if (!has_snr) return 6;
  float m = snr_db - snrLimit(sf);
  return m < 0 ? 1 : m < 5 ? 2 : m < 10 ? 3 : m < 15 ? 4 : 5;
}

int batteryPercent(int mv, int empty_mv, int full_mv) {
  static const int V[] = { 3300, 3500, 3600, 3700, 3800, 3900, 4000, 4100, 4200 };
  static const int P[] = { 0, 5, 15, 30, 50, 70, 82, 92, 100 };
  static const int N = sizeof(V) / sizeof(V[0]);
  if (full_mv <= empty_mv + 100) { empty_mv = 3300; full_mv = 4150; }
  if (mv <= empty_mv) return 0;
  if (mv >= full_mv) return 100;
  float v = V[0] + (float)(mv - empty_mv) * (V[N - 1] - V[0]) / (full_mv - empty_mv);
  int i = 1;
  while (i < N - 1 && v > V[i]) i++;
  return (int)lroundf(P[i - 1] + (P[i] - P[i - 1]) * (v - V[i - 1]) / (V[i] - V[i - 1]));
}

Band scanBand(float f) {
  if (f >= 902.0f && f <= 928.0f) return { 902.5f, 1.0f, 26, "US 902-928 MHz" };
  if (f >= 863.0f && f <= 870.0f) return { 863.125f, 0.25f, 28, "EU 863-870 MHz" };
  if (f >= 433.05f && f <= 434.79f) return { 433.175f, 0.25f, 7, "433 MHz ISM" };
  float s = floorf(f) - 12.5f;
  if (s < 150.5f) s = 150.5f;
  if (s + 25.0f > 959.5f) s = 959.5f - 25.0f;
  return { s, 1.0f, 26, "26 MHz around your frequency" };
}

float bandFreq(const Band& b, int k) { return b.start_mhz + k * b.step_mhz; }

int bandIndex(const Band& b, float mhz) {
  float lo = b.start_mhz - b.step_mhz / 2;
  if (mhz < lo) return -1;
  int k = (int)floorf((mhz - lo) / b.step_mhz);
  if (k == b.n && mhz <= lo + b.n * b.step_mhz + 0.0005f) k = b.n - 1;   // the top edge belongs to the last channel
  return k < b.n ? k : -1;
}

}  // namespace MSRf
