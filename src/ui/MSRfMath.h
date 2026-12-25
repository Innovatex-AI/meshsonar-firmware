// MeshSonar Firmware (GPL-3.0). Pure radio maths for the Phase 6 tools (no Arduino, unit-tested natively in
// test/test_rfmath): SX1262 receiver sensitivity by SF and bandwidth, link budget and free-space range, the "Hear me"
// verdict for a two-way link, signal quality colours for the visual trace, and the band plan for the channel scan.
#pragma once
#include <stdint.h>

namespace MSRf {

// --- receiver sensitivity -------------------------------------------------------------------------------------------
// LoRa demodulator SNR floor per spreading factor (Semtech SX1261/2 datasheet, AN1200.22): SF5 -2.5 dB ... SF12 -20 dB.
// Out of range SFs are clamped to 5..12.
float snrLimit(int sf);
// Sensitivity = -174 dBm/Hz + 10 log10(BW Hz) + noise figure + SNR floor. With the SX1262's 6 dB noise figure (boosted
// RX gain, which MeshCore turns on for the Heltec V4) this gives the datasheet's figures: SF7/125 kHz -124.5 dBm,
// SF12/125 kHz -137 dBm.
static const float SX1262_NF_DB = 6.0f;
float sensitivityDbm(int sf, float bw_khz, float nf_db = SX1262_NF_DB);
// Time of one LoRa symbol in ms (2^SF / BW).
float symbolMs(int sf, float bw_khz);
// A hardware channel activity check (CAD, about 4 symbols with set-up) is quick enough to run on every scan step.
bool cadPractical(int sf, float bw_khz);

// --- link budget ----------------------------------------------------------------------------------------------------
struct Budget {
  float tx_dbm;        // conducted power at the antenna connector
  float gain_tx_dbi;   // sending antenna gain
  float gain_rx_dbi;   // receiving antenna gain
  float loss_db;       // cables, connectors, body, car roof...
  float margin_db;     // fade margin kept in reserve
  int sf;
  float bw_khz;
  float freq_mhz;
};
struct BudgetOut {
  float sens_dbm;        // receiver sensitivity
  float eirp_dbm;        // tx + tx gain - losses
  float max_loss_db;     // largest path loss that still decodes
  float usable_loss_db;  // max_loss minus the fade margin
  float fs_km;           // free-space (line of sight, nothing in the way) range at max_loss
  float fs_margin_km;    // free-space range at usable_loss
  float ground_km;       // on the ground: Okumura-Hata suburban, repeater RANGE_HB_M up, handheld RANGE_HM_M, at max_loss
  float ground_margin_km;// the same at usable_loss (the figure to plan with)
  float horizon_km;      // radio horizon for those two heights: line of sight can never reach further
};
static const float RANGE_HB_M = 15.0f, RANGE_HM_M = 1.5f;
BudgetOut linkBudget(const Budget& b);
float fsplDb(float km, float mhz);      // free-space path loss: 20 log10(km) + 20 log10(MHz) + 32.44
float fsplKm(float loss_db, float mhz);  // the inverse
// Okumura-Hata, suburban, small/medium city mobile correction (valid 150-1500 MHz). hb: repeater, hm: handheld height.
float hataDb(float km, float mhz, float hb_m, float hm_m);
float hataKm(float loss_db, float mhz, float hb_m, float hm_m);   // inverse, clamped to 0.05..200 km
float horizonKm(float h1_m, float h2_m);                           // 4.12 (sqrt h1 + sqrt h2), 4/3 earth

// --- Hear me --------------------------------------------------------------------------------------------------------
// out = SNR the repeater measured on our request (how well they hear you); in = SNR we measured on its answer.
// Margins are taken above the SF's demodulator floor: 10 dB or more is good, under 5 dB is poor (packets get lost).
enum Verdict : uint8_t { V_GOOD = 0, V_USABLE, V_THEY_POOR, V_YOU_POOR, V_WEAK_BOTH };
static const float GOOD_MARGIN_DB = 10.0f, POOR_MARGIN_DB = 5.0f;
Verdict hearVerdict(float snr_out_db, float snr_in_db, int sf);
const char* verdictText(Verdict v);
const char* verdictShort(Verdict v);
// one row of the Hear me list: SNR x4 both ways as MeshCore reports them, and where it came from
struct Link { int8_t out4; int8_t in4; uint8_t idx; };
inline int weaker4(const Link& l) { return l.out4 < l.in4 ? l.out4 : l.in4; }
// best first by the weaker direction (a link is only as good as its weaker half); ties: the stronger other half first
void sortByWeaker(Link* a, int n);

// --- trace colours --------------------------------------------------------------------------------------------------
enum Quality : uint8_t { Q_GOOD = 0, Q_FAIR, Q_POOR };
Quality snrQuality(float snr_db, int sf);   // same margins as the verdict

// The coverage band of a map square, the same rule as the site and the apps: 0 = nothing heard, 6 = heard without a
// signal reading, else by margin over the LoRa floor: under 0 dB 1 (Edge), 5 = 2 (Weak), 10 = 3 (Fair), 15 = 4 (Good),
// more = 5 (Excellent).
int coverageBand(bool heard, bool has_snr, float snr_db, int sf);

// Battery percent from the voltage: the apps' Li-ion curve, stretched between the radio's own empty and full points.
int batteryPercent(int mv, int empty_mv, int full_mv);

// --- channel scan band plan -----------------------------------------------------------------------------------------
struct Band { float start_mhz; float step_mhz; int n; const char* name; };   // channel k is centred at start + k*step
static const int SCAN_MAX = 32;
// US 902-928 MHz: 26 x 1 MHz (902.5 ... 927.5); EU 863-870 MHz: 28 x 0.25 MHz; 433 MHz ISM: 7 x 0.25 MHz; anything
// else: 26 x 1 MHz centred on the mesh frequency.
Band scanBand(float mesh_mhz);
float bandFreq(const Band& b, int k);
int bandIndex(const Band& b, float mhz);    // the channel the frequency falls in, -1 outside the band

}  // namespace MSRf
