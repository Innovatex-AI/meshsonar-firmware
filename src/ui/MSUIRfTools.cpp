// MeshSonar Firmware (GPL-3.0). Phase 6 tools screens: one page (P_RFTOOLS) with four views opened from Tools tiles,
// plus the visual trace drawn on the contact page.
//  - Noise floor: MeshCore's noise floor once a minute, last hour per minute and 24 h per hour (passive).
//  - Channel scan: RSSI and LoRa activity across the band; pauses the mesh in short steps, loud banner, 60 s auto-stop,
//    stops when the page is left, never transmits (MSRfTools.cpp).
//  - Hear me: one zero-hop discovery (UITask::startDiscovery, the Discover machinery); every repeater that answered with
//    both directions' SNR, best link first by its weaker direction, and a one-line verdict.
//  - Link budget: TX power at the antenna, gains, losses, SF / bandwidth -> sensitivity, path loss, free-space range.
// Ideas: Saitama (868meshbot, GPL-3.0) spectrum and CAD channel scan; Faro link budget; Meck (pelgraine, MIT) visual
// trace; CAIRN band scan with loud state and auto-stop (ideas only). No code copied.
#include "MSUnits.h"
#include "MSUIPriv.h"
#include "MSIcons.h"
#include "MSBoard.h"
#include "MSMapNet.h"
#include "MSRfMath.h"
#include "MSRfTools.h"
#include <esp_heap_caps.h>
#ifndef MS_RADIO_CHIP
  #define MS_RADIO_CHIP "SX1262"   // the ThinkNode M9 has an LR1110
#endif

#ifdef MS_TDECK_UI
#include "MSKit.h"
#include "MSUIAnalyze.h"
#include "MSHeard.h"
#endif

namespace MSUI {

#ifdef MS_TDECK_UI
// the T-Deck's page parts (MSKit.h) for the pages made here: one bar of 30 px with the live line at its right, buttons of one shape
#undef KEYSZ
#define KEYSZ(touch, keys) (keys)
static const int HDR = 48;
#define F_WIDE F_FULL   // 272 px is too little for two of the long ones
static lv_obj_t* tool_header(lv_obj_t* page, const char* title, lv_event_cb_t, void*, lv_obj_t** title_out, lv_obj_t** sub_out) {
  lv_obj_t* t; lv_obj_t* h = kit_bar(page, SW, title, true, &t); if (title_out) *title_out = t;
  if (sub_out) {   // the live line has its own strip: what it says has to be read whole
    lv_obj_t* s = *sub_out = label(page, &ms_font_11, C_MUTED, ""); lv_obj_set_size(s, SW - 12, lv_font_get_line_height(&ms_font_11)); lv_label_set_long_mode(s, LV_LABEL_LONG_DOT); lv_obj_set_pos(s, 8, 33);
  }
  return h;
}
static lv_obj_t* tool_button(lv_obj_t* parent, int w, int h, uint32_t bg, uint32_t fg, const char* txt, lv_event_cb_t cb, void* ud) {
  lv_obj_t* b = button(parent, w, h, bg, fg, txt, cb, ud); lv_obj_set_style_radius(b, KIT_R, 0);
  if (bg != C_ACCENT) { lv_obj_set_style_border_width(b, BORDER_W, 0); lv_obj_set_style_border_color(b, C(C_OUTLINE_V), 0); }
  return b;
}
#define header tool_header
#define button tool_button
#else
static const int HDR = 34;
#endif

enum RtMode { RT_NOISE = 0, RT_SCAN, RT_HEARME, RT_BUDGET, RT_COUNT };
static const char* RT_TITLE[RT_COUNT] = { "Noise floor", "Channel scan", "Hear me test", "Link budget" };
static const char* RT_TILE[RT_COUNT] = { "Noise floor", "Channel scan", "Hear me", "Link budget" };
static const char* RT_ICON[RT_COUNT] = { MSI_STATS, MSI_RADIO, MSI_FLOOD, MSI_INFO };
static int rt_mode = RT_NOISE;
static lv_obj_t *rt_title, *rt_sub, *rt_body;
#ifdef MS_TDECK_UI
#define C_BAR C_CHART_BAR
#define C_WARN_BG C_SURF_HI
#else
static const uint32_t C_BAR = 0x56606C, C_WARN_BG = 0x5A1A14;
#endif

static void rt_build_mode();
static void hm_start();

// ------------------------------------------------------------------ small helpers
static lv_obj_t* note(lv_obj_t* parent, const char* t) {
  lv_obj_t* l = label(parent, &ms_font_11, C_MUTED, t);
  lv_obj_set_width(l, SW - 12); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
  return l;
}
// a bar chart card: n bars along the bottom, heights set later with set_bar()
static const int CH_PAD = 6;
static lv_obj_t* bar_chart(lv_obj_t* parent, int n, int h, lv_obj_t** bars, uint32_t color) {
  lv_obj_t* c = card(parent, SW - 12, h);
  int bw = (SW - 12 - 2 * CH_PAD) / n; if (bw < 2) bw = 2;
  for (int i = 0; i < n; i++) {
    bars[i] = box(c, bw > 3 ? bw - 1 : bw, 2, color, 1);
    lv_obj_set_pos(bars[i], CH_PAD + i * bw, h - 6 - 2);
  }
  return c;
}
static void set_bar(lv_obj_t* b, int chart_h, int px) {   // px = bar height inside the card
  int maxh = chart_h - 12; if (px < 2) px = 2; if (px > maxh) px = maxh;
  if (lv_obj_get_height(b) != px) { lv_obj_set_height(b, px); lv_obj_set_y(b, chart_h - 6 - px); }
}
static void set_bg(lv_obj_t* o, uint32_t c) {
  lv_color_t want = C(c);
  if (!lv_color_eq(lv_obj_get_style_bg_color(o, LV_PART_MAIN), want)) lv_obj_set_style_bg_color(o, want, 0);
}
static int scale(int v, int lo, int hi, int px) { if (hi <= lo) return 2; if (v < lo) v = lo; if (v > hi) v = hi; return 2 + (v - lo) * (px - 2) / (hi - lo); }

// a name for a node key prefix: contacts first, then MeshSonar's repeater list
static void node_name(const uint8_t* k, int klen, char* out, size_t n) {
  ContactInfo* c = the_mesh.lookupContactByPubKey(k, klen);
  if (c && c->name[0]) { snprintf(out, n, "%s", c->name); return; }
  const MSMapNet::Rpt* rp = MSMapNet::rpts();
  for (int i = 0; rp && i < MSMapNet::rptCount(); i++) if (memcmp(rp[i].key, k, klen < 4 ? klen : 4) == 0 && rp[i].name[0]) { snprintf(out, n, "%s", rp[i].name); return; }
  snprintf(out, n, "%02X%02X%02X%02X (not a contact)", k[0], k[1], k[2], k[3]);
}
static void hash_name(uint8_t h, char* out, size_t n) { hop_name(&h, 1, out, n, ""); }   // trace hashes are 1 byte
static uint32_t q_color(MSRf::Quality q) { return q == MSRf::Q_GOOD ? C_GOOD : q == MSRf::Q_FAIR ? C_BEACON : C_DANGER; }

// ------------------------------------------------------------------ noise floor
static lv_obj_t *nz_now, *nz_lo, *nz_avg, *nz_hi, *nz_cap1, *nz_cap2;
static lv_obj_t* nz_min[60]; static lv_obj_t* nz_hr[24];
static const int NZ_H = 64;

static void nz_build() {
  lv_obj_t* g = fact_grid(rt_body, SW - 12);
  nz_now = fact(g, F_HALF, "Now"); nz_avg = fact(g, F_HALF, "24 h average");
  nz_lo = fact(g, F_HALF, "24 h lowest"); nz_hi = fact(g, F_HALF, "24 h highest");
  nz_cap1 = label(rt_body, &ms_font_11, C_MUTED, "Last hour");
  lv_obj_set_width(nz_cap1, SW - 12); lv_label_set_long_mode(nz_cap1, LV_LABEL_LONG_WRAP);   // portrait: two lines, not cut
  bar_chart(rt_body, 60, NZ_H, nz_min, C_BAR);
  nz_cap2 = label(rt_body, &ms_font_11, C_MUTED, "Last 24 hours, average per hour");
  lv_obj_set_width(nz_cap2, SW - 12); lv_label_set_long_mode(nz_cap2, LV_LABEL_LONG_WRAP);
  bar_chart(rt_body, 24, NZ_H, nz_hr, C_BAR);
  note(rt_body, "Background noise between packets. Lower is better: about -120 dBm is quiet. If it rises 10 dB or more, look for "
                "a power supply, LED light, USB hub or transmitter close by.");
}

static void nz_refresh() {
  char b[48];
  int now = MSRfTools::noiseNow();
  if (now) snprintf(b, sizeof(b), "%d dBm", now); else snprintf(b, sizeof(b), "Measuring...");
  lbl_set(nz_now, b);
  int lo, avg, hi;
  if (MSRfTools::noiseSummary(lo, avg, hi)) {
    snprintf(b, sizeof(b), "%d dBm", lo); lbl_set(nz_lo, b);
    snprintf(b, sizeof(b), "%d dBm", avg); lbl_set(nz_avg, b);
    snprintf(b, sizeof(b), "%d dBm", hi); lbl_set(nz_hi, b);
  } else { lbl_set(nz_lo, "-"); lbl_set(nz_avg, "-"); lbl_set(nz_hi, "-"); }
  // scale: -125 dBm (or lower) at the bottom, -85 (or higher) at the top
  int s_lo = -125, s_hi = -85;
  if (lo && lo < s_lo) s_lo = lo;
  if (hi > s_hi && hi < 0) s_hi = hi;
  static int8_t* m60 = nullptr;
  if (!m60) m60 = (int8_t*) heap_caps_malloc(60, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (m60) {
    MSRfTools::noiseMinutes(m60, 60);
    for (int i = 0; i < 60; i++) {
      bool have = m60[i] != MSRfTools::NO_SAMPLE;
      set_bar(nz_min[i], NZ_H, have ? scale(m60[i], s_lo, s_hi, NZ_H - 12) : 2);
      set_bg(nz_min[i], !have ? C_SURF_HI : i == 59 ? C_ACCENT : (avg && m60[i] >= avg + 10) ? C_BEACON : C_BAR);
    }
  }
  MSRfTools::Hour h[24]; MSRfTools::noiseHours(h);
  for (int i = 0; i < 24; i++) {
    set_bar(nz_hr[i], NZ_H, h[i].n ? scale(h[i].avg, s_lo, s_hi, NZ_H - 12) : 2);
    set_bg(nz_hr[i], !h[i].n ? C_SURF_HI : i == 23 ? C_ACCENT : (avg && h[i].avg >= avg + 10) ? C_BEACON : C_BAR);
  }
  snprintf(b, sizeof(b), "Last hour, %d to %d dBm", s_lo, s_hi); lbl_set(nz_cap1, b);
    lbl_set(rt_sub, "The mesh keeps running");
}

// ------------------------------------------------------------------ channel scan
static lv_obj_t *sc_banner, *sc_banner_lbl, *sc_btn, *sc_btn_lbl, *sc_axis_l, *sc_axis_m, *sc_axis_r, *sc_chart, *sc_info;
static lv_obj_t *sc_quiet, *sc_busy, *sc_mine, *sc_sweeps;
static lv_obj_t* sc_bar[MSRf::SCAN_MAX]; static lv_obj_t* sc_peak[MSRf::SCAN_MAX]; static lv_obj_t* sc_act[MSRf::SCAN_MAX];
static int sc_n = 0;
#ifdef MS_TDECK_UI
static const int SC_H = 84;
#else
static const int SC_H = 120;
#endif

static void sc_toggle(lv_event_t* e) {
  (void)e;
  if (MSRfTools::scanning()) MSRfTools::scanStop(MSRfTools::ST_USER);
  else { const char* why = nullptr; if (!MSRfTools::scanStart(&why)) toast("Channel scan", why ? why : "Could not start", -1); }
  refresh_page(P_RFTOOLS, false);
}

static void sc_make_bars() {
  lv_obj_clean(sc_chart);
  MSRf::Band b = MSRfTools::scanBand();
  if (!b.n) b = MSRf::scanBand(T->prefs()->freq);
  sc_n = b.n;
  int bw = (SW - 12 - 2 * CH_PAD) / sc_n;
  for (int i = 0; i < sc_n; i++) {
    sc_bar[i] = box(sc_chart, bw - 1, 2, C_SURF_HI, 1); lv_obj_set_pos(sc_bar[i], CH_PAD + i * bw, SC_H - 6 - 2);
    sc_peak[i] = box(sc_chart, bw - 1, 2, C_MUTED, 0); lv_obj_set_pos(sc_peak[i], CH_PAD + i * bw, SC_H - 6 - 2);
    lv_obj_add_flag(sc_peak[i], LV_OBJ_FLAG_HIDDEN);
    int d = bw - 1 < 6 ? bw - 1 : 6;
    sc_act[i] = box(sc_chart, d, d, C_BEACON, d / 2); lv_obj_set_pos(sc_act[i], CH_PAD + i * bw + (bw - 1 - d) / 2, 4);
    lv_obj_add_flag(sc_act[i], LV_OBJ_FLAG_HIDDEN);
  }
}

static void sc_build() {
  sc_banner = box(rt_body, SW - 12, LV_SIZE_CONTENT, C_WARN_BG, 8);
  lv_obj_set_style_border_color(sc_banner, C(C_DANGER), 0); lv_obj_set_style_border_width(sc_banner, 2, 0);
  lv_obj_set_style_pad_all(sc_banner, 6, 0);
  sc_banner_lbl = label(sc_banner, &ms_font_13, C_TEXT, "");
  lv_obj_set_width(sc_banner_lbl, SW - 28); lv_label_set_long_mode(sc_banner_lbl, LV_LABEL_LONG_WRAP);
  sc_btn = button(rt_body, SW - 12, KEYSZ(40, 28), C_ACCENT, C_ON_ACCENT, "", sc_toggle, nullptr);
  sc_btn_lbl = lv_obj_get_child(sc_btn, 0);
  sc_chart = card(rt_body, SW - 12, SC_H);
  lv_obj_t* ax = box(rt_body, SW - 12, lv_font_get_line_height(&ms_font_11), NONE);
  sc_axis_l = label(ax, &ms_font_11, C_MUTED, ""); lv_obj_align(sc_axis_l, LV_ALIGN_LEFT_MID, 2, 0);
  sc_axis_m = label(ax, &ms_font_11, C_ACCENT, ""); lv_obj_align(sc_axis_m, LV_ALIGN_CENTER, 0, 0);
  sc_axis_r = label(ax, &ms_font_11, C_MUTED, ""); lv_obj_align(sc_axis_r, LV_ALIGN_RIGHT_MID, -2, 0);
  sc_make_bars();
  lv_obj_t* g = fact_grid(rt_body, SW - 12);
  sc_mine = fact(g, F_WIDE, "Your mesh channel");
  sc_quiet = fact(g, F_WIDE, "Quietest");
  sc_busy = fact(g, F_WIDE, "Loudest");
  sc_sweeps = fact(g, F_WIDE, "Sweeps · activity check");
  sc_info = note(rt_body, "");
}

static void sc_refresh() {
  bool run = MSRfTools::scanning();
  char b[200];
  if (run) {
    lv_obj_remove_flag(sc_banner, LV_OBJ_FLAG_HIDDEN);
    snprintf(b, sizeof(b), LV_SYMBOL_WARNING " MESH PAUSED: scanning. Messages may be missed. Stops by itself in %lu s.",
             (unsigned long)((MSRfTools::scanLeftMs() + 999) / 1000));
    lbl_set(sc_banner_lbl, b);
    lbl_set(rt_sub, "Mesh paused while scanning");
  } else {
    lv_obj_add_flag(sc_banner, LV_OBJ_FLAG_HIDDEN);
    float f, bw; uint8_t sf, cr;
    bool restored = MSRfTools::scanRestored(f, bw, sf, cr);
    if (MSRfTools::lastStop() == MSRfTools::ST_NONE) lbl_set(rt_sub, "Not scanning: the mesh is running");
    else { snprintf(b, sizeof(b), "Scan %s · radio %s", MSRfTools::stopText(MSRfTools::lastStop()), restored ? "back on the mesh" : "NOT restored: restart the radio"); lbl_set(rt_sub, b); }
    lbl_color(rt_sub, restored || MSRfTools::lastStop() == MSRfTools::ST_NONE ? C_MUTED : C_DANGER);
  }
  if (run) lbl_color(rt_sub, C_DANGER);
#ifdef MS_KEY_NAV   // the long text is cut at both ends
  lbl_set(sc_btn_lbl, run ? LV_SYMBOL_STOP "  Stop scan" : LV_SYMBOL_PLAY "  Start scan (60 s, mesh waits)");
#else
  lbl_set(sc_btn_lbl, run ? LV_SYMBOL_STOP "  Stop scan" : LV_SYMBOL_PLAY "  Start scan (pauses the mesh up to 60 s)");
#endif
  set_bg(sc_btn, run ? C_DANGER : C_ACCENT);
  MSRf::Band band = MSRfTools::scanBand();
  if (!band.n) band = MSRf::scanBand(T->prefs()->freq);
  if (band.n != sc_n) sc_make_bars();
  int mesh = MSRfTools::scanChannels() ? MSRfTools::scanMeshIndex() : MSRf::bandIndex(band, T->prefs()->freq);
  snprintf(b, sizeof(b), "%.1f", MSRf::bandFreq(band, 0)); lbl_set(sc_axis_l, b);
  snprintf(b, sizeof(b), "%s", band.name); lbl_set(sc_axis_m, b);
  snprintf(b, sizeof(b), "%.1f MHz", MSRf::bandFreq(band, band.n - 1)); lbl_set(sc_axis_r, b);
  const MSRfTools::Chan* c = MSRfTools::scanChannels();
  // scale -130 .. -60 dBm (or the loudest peak)
  int lo10 = -1300, hi10 = -600;
  if (c) for (int i = 0; i < sc_n; i++) if (c[i].sweeps && c[i].peak10 > hi10) hi10 = c[i].peak10;
  int q = -1, l = -1;
  for (int i = 0; i < sc_n; i++) {
    bool have = c && c[i].sweeps;
    int px = have ? scale(c[i].avg10, lo10, hi10, SC_H - 22) : 2;
    set_bar(sc_bar[i], SC_H, px);
    set_bg(sc_bar[i], !have ? C_SURF_HI : i == mesh ? C_ACCENT : C_BAR);
    if (have) {
      int pp = scale(c[i].peak10, lo10, hi10, SC_H - 22);
      lv_obj_remove_flag(sc_peak[i], LV_OBJ_FLAG_HIDDEN); lv_obj_set_y(sc_peak[i], SC_H - 6 - pp);
      if (c[i].act) lv_obj_remove_flag(sc_act[i], LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(sc_act[i], LV_OBJ_FLAG_HIDDEN);
      if (q < 0 || c[i].avg10 < c[q].avg10) q = i;
      if (l < 0 || c[i].avg10 > c[l].avg10) l = i;
    } else { lv_obj_add_flag(sc_peak[i], LV_OBJ_FLAG_HIDDEN); lv_obj_add_flag(sc_act[i], LV_OBJ_FLAG_HIDDEN); }
    // the mesh channel stands out even before a scan
    if (i == mesh && !have) set_bg(sc_bar[i], C_ACCENT_CT);
  }
  if (mesh >= 0 && c && c[mesh].sweeps)
    snprintf(b, sizeof(b), "%.3f MHz: %.1f dBm, peak %.1f%s", T->prefs()->freq, c[mesh].avg10 / 10.0f, c[mesh].peak10 / 10.0f, c[mesh].act ? ", LoRa heard" : "");
  else if (mesh >= 0) snprintf(b, sizeof(b), "%.3f MHz (bar in color)", T->prefs()->freq);
  else snprintf(b, sizeof(b), "%.3f MHz, outside this band", T->prefs()->freq);
  lbl_set(sc_mine, b);
  if (q >= 0) { snprintf(b, sizeof(b), "%.2f MHz at %.1f dBm", MSRf::bandFreq(band, q), c[q].avg10 / 10.0f); lbl_set(sc_quiet, b); } else lbl_set(sc_quiet, "-");
  if (l >= 0) { snprintf(b, sizeof(b), "%.2f MHz at %.1f dBm (peak %.1f)", MSRf::bandFreq(band, l), c[l].avg10 / 10.0f, c[l].peak10 / 10.0f); lbl_set(sc_busy, b); } else lbl_set(sc_busy, "-");
  snprintf(b, sizeof(b), "%lu · %s", (unsigned long)MSRfTools::scanSweeps(),
           c ? (MSRfTools::scanCadOn() ? "LoRa check on" : "RSSI only (SF too slow)") : (MSRf::cadPractical(T->prefs()->sf, T->prefs()->bw) ? "LoRa check on" : "RSSI only (SF too slow)"));
#ifdef USE_LR1110   // no activity check on this radio chip (MSRfTools.cpp)
  snprintf(b, sizeof(b), "%lu", (unsigned long)MSRfTools::scanSweeps());
  lbl_set(sc_sweeps, b);
  lbl_set(sc_info, "Bars: average signal per channel (taller = louder). Grey tick: the loudest moment. Amber dot: the start of a "
                   "LoRa packet was heard at your spreading factor and bandwidth. The scan steps the radio off your mesh "
                   "frequency for a moment per channel and back, so it never sends anything, and it stops after 60 s or when "
                   "you leave this page.");
#else
  lbl_set(sc_sweeps, b);
  lbl_set(sc_info, "Bars: average signal per channel (taller = louder). Grey tick: the loudest moment. Amber dot: LoRa heard "
                   "at your spreading factor and bandwidth (a CAD check, or a preamble). The scan steps the radio off your mesh "
                   "frequency for a moment per channel and back, so it never sends anything, and it stops after 60 s or when "
                   "you leave this page. At SF11-12 the LoRa check is too slow for a scan step: RSSI only.");
#endif
}

// ------------------------------------------------------------------ Hear me
static const uint32_t HM_LISTEN_MS = 8000;   // the same window Discover listens
static uint32_t hm_started = 0;              // discoveryStartedMs() of our run, 0 = none
static bool hm_console = false;
static lv_obj_t *hm_btn, *hm_status, *hm_list;
static uint32_t hm_sig = 0;
static UITask::Discovered* hm_buf = nullptr;   // 24, PSRAM

static bool hm_running() { uint32_t s = T->discoveryStartedMs(); return s && millis() - s < HM_LISTEN_MS; }
static int hm_results(MSRf::Link* links, int* others) {   // repeaters only, sorted; others = non-repeaters that answered
  if (!hm_buf) hm_buf = (UITask::Discovered*) heap_caps_calloc(24, sizeof(UITask::Discovered), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!hm_buf) return 0;
  int n = T->discovered(hm_buf, 24), k = 0; *others = 0;
  for (int i = 0; i < n; i++) {
    if (hm_buf[i].type != ADV_TYPE_REPEATER) { (*others)++; continue; }
    links[k++] = { hm_buf[i].snr_out4, hm_buf[i].snr_in4, (uint8_t)i };
  }
  MSRf::sortByWeaker(links, k);
  return k;
}
static void hm_start() {
  if (hm_running()) return;
  if (!T->startDiscovery()) { toast("Hear me", "Not sent: radio busy, try again", -1); return; }
  hm_started = T->discoveryStartedMs(); hm_sig = 0;
}
static void hm_go(lv_event_t* e) { (void)e; hm_start(); refresh_page(P_RFTOOLS, true); }

static void hm_build() {
  hm_btn = button(rt_body, SW - 12, KEYSZ(40, 28), C_ACCENT, C_ON_ACCENT, LV_SYMBOL_REFRESH "  Test now", hm_go, nullptr);
  hm_status = label(rt_body, &ms_font_13, C_TEXT, "");
  lv_obj_set_width(hm_status, SW - 12); lv_label_set_long_mode(hm_status, LV_LABEL_LONG_WRAP);
  hm_list = box(rt_body, SW - 12, LV_SIZE_CONTENT, NONE);
  flex(hm_list, LV_FLEX_FLOW_COLUMN, 5, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  note(rt_body, "One zero-hop request: every repeater in direct range answers with how well it heard you, and this radio "
                "measures how well it hears the answer. A link is only as good as its weaker half, so the list is sorted by "
                "that. Margins count from what your spreading factor can still decode: 10 dB or more is good, under 5 dB "
                "loses packets. The answers also go into Discover's history.");
  hm_sig = 0;
}

static void hm_refresh() {
  char b[160];
  bool run = hm_running();
  MSRf::Link links[24]; int others = 0;
  int k = hm_results(links, &others);
  int sf = T->prefs()->sf;
  uint32_t ds = T->discoveryStartedMs();
  if (run) snprintf(b, sizeof(b), "Asking repeaters in direct range... %lu s", (unsigned long)((HM_LISTEN_MS - (millis() - ds) + 999) / 1000));
  else if (!ds) snprintf(b, sizeof(b), MS_TAP " Test now: it sends one short request (zero hop) and listens 8 s.");
  else if (k) {
    int o = snprintf(b, sizeof(b), "%d repeater%s answered", k, k == 1 ? "" : "s");
    if (others) snprintf(b + o, sizeof(b) - o, " · %d other node%s too", others, others == 1 ? "" : "s");
  } else snprintf(b, sizeof(b), "No repeater answered. Move to open ground or higher up and test again.");
  if (!run && ds && ds != hm_started) { int o = strlen(b); snprintf(b + o, sizeof(b) - o, " (answers to the newest discovery, started by Discover or a drive)"); }
  lbl_set(hm_status, b);
  lbl_set(rt_sub, run ? "Listening for answers" : "Zero hop, both directions");
  lv_obj_t* bl = lv_obj_get_child(hm_btn, 0);
  lbl_set(bl, run ? "Listening..." : LV_SYMBOL_REFRESH "  Test now");
  set_bg(hm_btn, run ? C_SURF_HI : C_ACCENT); lbl_color(bl, run ? C_MUTED : C_ON_ACCENT);
  // rows: rebuilt only when the answers change
  uint32_t sig = 2166136261u ^ (uint32_t)k ^ (ds << 3) ^ (uint32_t)portrait();
  for (int i = 0; i < k; i++) sig = (sig ^ (uint32_t)(uint8_t)links[i].out4 ^ ((uint32_t)(uint8_t)links[i].in4 << 8) ^ ((uint32_t)links[i].idx << 16)) * 16777619u;
  if (sig == hm_sig) return;
  hm_sig = sig;
  lv_obj_clean(hm_list);
  for (int i = 0; i < k; i++) {
    const UITask::Discovered& d = hm_buf[links[i].idx];
    float so = d.snr_out4 / 4.0f, si = d.snr_in4 / 4.0f;
    MSRf::Verdict v = MSRf::hearVerdict(so, si, sf);
    lv_obj_t* r = box(hm_list, SW - 12, LV_SIZE_CONTENT, C_SURF, 8);
    lv_obj_set_style_pad_all(r, 6, 0);
    flex(r, LV_FLEX_FLOW_COLUMN, 1, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    char nm[48]; node_name(d.prefix, 8, nm, sizeof(nm));
    lv_obj_t* t = label(r, &ms_font_13, C_TEXT, nm);
    lv_obj_set_width(t, SW - 24); lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    snprintf(b, sizeof(b), "They hear you %+.1f dB · you hear them %+.1f dB", so, si);
    lv_obj_t* s = label(r, &ms_font_11, C_MUTED, b);
    lv_obj_set_width(s, SW - 24); lv_label_set_long_mode(s, LV_LABEL_LONG_WRAP);
    uint32_t vc = v == MSRf::V_GOOD ? C_GOOD : v == MSRf::V_USABLE ? C_ACCENT : v == MSRf::V_WEAK_BOTH ? C_DANGER : C_BEACON;
    label(r, &ms_font_13, vc, MSRf::verdictText(v));
  }
}

// ------------------------------------------------------------------ link budget
static const float LB_BWS[] = { 7.8f, 10.4f, 15.6f, 20.8f, 31.25f, 41.7f, 62.5f, 125.0f, 250.0f, 500.0f };
static int lb_tx; static float lb_gtx, lb_grx, lb_loss, lb_margin, lb_bw; static int lb_sf; static bool lb_loaded = false;
static lv_obj_t *lb_v_tx, *lb_v_gtx, *lb_v_grx, *lb_v_loss, *lb_v_sf, *lb_v_bw;
static lv_obj_t *lb_sens, *lb_eirp, *lb_loss_out, *lb_fs, *lb_fsm;

static void lb_load() {
  NodePrefs* p = T->prefs();
  lb_tx = p->tx_power_dbm; lb_sf = p->sf; lb_bw = p->bw;
  lb_gtx = 2.0f; lb_grx = 2.0f; lb_loss = 1.0f; lb_margin = 10.0f;
  lb_loaded = true;
}
static float lb_ant_dbm(int chip) { int16_t a = MSBoard::antennaDbm10(chip); return a == INT16_MIN ? (float)chip : a / 10.0f; }
static MSRf::Budget lb_inputs() { return { lb_ant_dbm(lb_tx), lb_gtx, lb_grx, lb_loss, lb_margin, lb_sf, lb_bw, T->prefs()->freq }; }

static void lb_step(lv_event_t* e) {
  int id = (int)(intptr_t) lv_event_get_user_data(e);
  int bi = 0; for (int i = 0; i < 10; i++) if (fabsf(LB_BWS[i] - lb_bw) < 0.2f) bi = i;
  switch (id) {
    case 0: if (lb_tx > -9) lb_tx--; break;            case 1: if (lb_tx < MAX_LORA_TX_POWER) lb_tx++; break;
    case 2: if (lb_gtx > -10) lb_gtx -= 0.5f; break;    case 3: if (lb_gtx < 20) lb_gtx += 0.5f; break;
    case 4: if (lb_grx > -10) lb_grx -= 0.5f; break;    case 5: if (lb_grx < 20) lb_grx += 0.5f; break;
    case 6: if (lb_loss > 0) lb_loss -= 0.5f; break;    case 7: if (lb_loss < 30) lb_loss += 0.5f; break;
    case 10: if (lb_sf > 5) lb_sf--; break;             case 11: if (lb_sf < 12) lb_sf++; break;
    case 12: if (bi > 0) lb_bw = LB_BWS[bi - 1]; break; case 13: if (bi < 9) lb_bw = LB_BWS[bi + 1]; break;
    case 14: lb_load(); break;
  }
  refresh_page(P_RFTOOLS, false);
}
static lv_obj_t* lb_stepper(const char* cap, int minus_id) {
  bool narrow = SW < 300;
  lv_obj_t* r = box(rt_body, SW - 12, narrow ? KEYSZ(48, 40) : KEYSZ(36, 28), NONE);
  lv_obj_t* l = label(r, narrow ? &ms_font_11 : &ms_font_13, C_MUTED, cap);
  if (narrow) lv_obj_align(l, LV_ALIGN_TOP_LEFT, 4, 0); else lv_obj_align(l, LV_ALIGN_LEFT_MID, 4, 0);
  lv_obj_t* m = button(r, KEYSZ(40, 32), KEYSZ(32, 24), C_SURF_HI, C_TEXT, LV_SYMBOL_MINUS, lb_step, (void*)(intptr_t)minus_id);
  lv_obj_align(m, LV_ALIGN_RIGHT_MID, KEYSZ(-50, -42), 0);
  lv_obj_t* p = button(r, KEYSZ(40, 32), KEYSZ(32, 24), C_SURF_HI, C_TEXT, LV_SYMBOL_PLUS, lb_step, (void*)(intptr_t)(minus_id + 1));
  lv_obj_align(p, LV_ALIGN_RIGHT_MID, -4, 0);
  lv_obj_t* v = label(r, &ms_font_15b, C_TEXT, "");
  if (narrow) lv_obj_align(v, LV_ALIGN_BOTTOM_LEFT, 4, -2); else lv_obj_align(v, LV_ALIGN_RIGHT_MID, -98, 0);
  return v;
}

static void lb_build() {
  if (!lb_loaded) lb_load();
  fact_caption(rt_body, "RESULT");
  lv_obj_t* g = fact_grid(rt_body, SW - 12);
  lb_sens = fact(g, F_HALF, "Receiver sensitivity"); lb_eirp = fact(g, F_HALF, "Sent power (EIRP)");
  lb_loss_out = fact(g, F_WIDE, "Largest path loss it can bridge");
  lb_fsm = fact(g, F_WIDE, "Range to plan with (10 dB reserve)");
  lb_fs = fact(g, F_WIDE, "Best case, line of sight");
  fact_caption(rt_body, "YOUR SETUP (what-if: nothing is saved)");
  lb_v_tx = lb_stepper("TX power (radio)", 0);
  lb_v_gtx = lb_stepper("Your antenna gain", 2);
  lb_v_grx = lb_stepper("Their antenna gain", 4);
  lb_v_loss = lb_stepper("Cable and other losses", 6);
  lb_v_sf = lb_stepper("Spreading factor", 10);
  lb_v_bw = lb_stepper("Bandwidth", 12);
  button(rt_body, SW - 12, KEYSZ(34, 26), C_SURF_HI, C_ACCENT, LV_SYMBOL_REFRESH "  Back to this radio's settings", lb_step, (void*)14);
  note(rt_body, "Range: a repeater 15 m up and you at 1.5 m in a suburban area (Okumura-Hata), keeping 10 dB in reserve "
                "for fading. Line of sight cannot pass the radio horizon for those heights. Hills, buildings and trees cut "
                "range; height adds it. Sensitivity is the " MS_RADIO_CHIP "'s (-174 dBm/Hz + bandwidth + 6 dB noise figure + the SF's "
                "decode limit). Each 6 dB more roughly doubles the range.");
}

// the chosen unit first, the other in brackets (RF tools are read next to datasheets in either)
static void fmt_km(char* b, size_t n, float km) {
#ifdef MS_TDECK_UI
  MSUnits::trip(b, n, km * 1000.0); return;   // the chosen unit only: both do not fit
#endif
  if (MSUnits::metric()) {
    if (km >= 160) snprintf(b, n, "%.0f km (%.0f mi)", km, km * 0.621371f);
    else if (km >= 1) snprintf(b, n, "%.1f km (%.1f mi)", km, km * 0.621371f);
    else snprintf(b, n, "%.0f m", km * 1000.0f);
    return;
  }
  if (km >= 160) snprintf(b, n, "%.0f mi (%.0f km)", km * 0.621371f, km);
  else if (km >= 1.6) snprintf(b, n, "%.1f mi (%.1f km)", km * 0.621371f, km);
  else snprintf(b, n, "%.0f ft", km * 3280.84f);
}

static void lb_refresh() {
  if (!lb_loaded) lb_load();
  char b[64];
  int16_t a = MSBoard::antennaDbm10(lb_tx);
  if (a != INT16_MIN) snprintf(b, sizeof(b), "%d dBm (%.1f out)", lb_tx, a / 10.0f); else snprintf(b, sizeof(b), "%d dBm", lb_tx);
  lv_label_set_text(lb_v_tx, b);
  lv_label_set_text_fmt(lb_v_gtx, "%.1f dBi", lb_gtx);
  lv_label_set_text_fmt(lb_v_grx, "%.1f dBi", lb_grx);
  lv_label_set_text_fmt(lb_v_loss, "%.1f dB", lb_loss);
  lv_label_set_text_fmt(lb_v_sf, "SF%d", lb_sf);
  lv_label_set_text_fmt(lb_v_bw, "%g kHz", lb_bw);
  MSRf::BudgetOut o = MSRf::linkBudget(lb_inputs());
  snprintf(b, sizeof(b), "%.1f dBm", o.sens_dbm); lbl_set(lb_sens, b);
  snprintf(b, sizeof(b), "%.1f dBm", o.eirp_dbm); lbl_set(lb_eirp, b);
  snprintf(b, sizeof(b), "%.1f dB (%.1f with margin)", o.max_loss_db, o.usable_loss_db); lbl_set(lb_loss_out, b);
  { char k1[32], k2[32]; fmt_km(k1, sizeof(k1), o.ground_margin_km); fmt_km(k2, sizeof(k2), o.ground_km);
    snprintf(b, sizeof(b), "%s (%s at the limit)", k1, k2); lbl_set(lb_fsm, b); }
  { float los = o.fs_km < o.horizon_km ? o.fs_km : o.horizon_km; char k[32]; fmt_km(k, sizeof(k), los);
    snprintf(b, sizeof(b), o.fs_km > o.horizon_km ? "%s (radio horizon)" : "%s", k); lbl_set(lb_fs, b); }
  snprintf(b, sizeof(b), "%.3f MHz · SF%d · %g kHz", T->prefs()->freq, lb_sf, lb_bw); lbl_set(rt_sub, b);
}

// ------------------------------------------------------------------ the page
static void rt_back(lv_event_t* e) { (void)e; nav_back(); }

static void rt_build_mode() {
  if (!rt_body) return;
  lv_obj_clean(rt_body);
  lv_obj_scroll_to_y(rt_body, 0, LV_ANIM_OFF);
  lv_label_set_text(rt_title, RT_TITLE[rt_mode]);
  lbl_color(rt_sub, C_MUTED);
  switch (rt_mode) {
    case RT_NOISE: nz_build(); break;
    case RT_SCAN: sc_build(); break;
    case RT_HEARME: hm_build(); break;
    case RT_BUDGET: lb_build(); break;
  }
}

void build_rftools() {
  lv_obj_t* p = pages[P_RFTOOLS] = make_page(true);
  header(p, RT_TITLE[rt_mode], rt_back, nullptr, &rt_title, &rt_sub);
  rt_body = scroll_list(p, SW, FH() - HDR);
  lv_obj_set_pos(rt_body, 0, HDR);
  lv_obj_set_style_pad_all(rt_body, 6, 0);
  lv_obj_set_style_pad_row(rt_body, 6, 0);
  rt_build_mode();
}

void refresh_rftools() {
  if (!rt_body) return;
  switch (rt_mode) {
    case RT_NOISE: nz_refresh(); break;
    case RT_SCAN: sc_refresh(); break;
    case RT_HEARME: hm_refresh(); break;
    case RT_BUDGET: lb_refresh(); break;
  }
}

void rftools_open(int mode) {
  if (mode < 0 || mode >= RT_COUNT) return;
  if (MSRfTools::scanning() && mode != RT_SCAN) MSRfTools::scanStop(MSRfTools::ST_LEFT_PAGE);
  rt_mode = mode;
  if (mode == RT_BUDGET) lb_loaded = false;   // start from this radio's settings
  rt_build_mode();
  showPage(P_RFTOOLS);
}
static void rt_tile_cb(lv_event_t* e) { rftools_open((int)(intptr_t) lv_event_get_user_data(e)); }

static void hm_print() {
  MSRf::Link links[24]; int others = 0;
  int k = hm_results(links, &others);
  Serial.printf("HEARME %d repeater(s), %d other node(s) answered (SF%d)\n", k, others, T->prefs()->sf);
  for (int i = 0; i < k; i++) {
    const UITask::Discovered& d = hm_buf[links[i].idx];
    char nm[48]; node_name(d.prefix, 8, nm, sizeof(nm));
    Serial.printf("  %02X%02X%02X%02X  they hear you %+.1f dB, you hear them %+.1f dB: %s  (%s)\n", d.prefix[0], d.prefix[1], d.prefix[2], d.prefix[3],
                  d.snr_out4 / 4.0f, d.snr_in4 / 4.0f, MSRf::verdictText(MSRf::hearVerdict(d.snr_out4 / 4.0f, d.snr_in4 / 4.0f, T->prefs()->sf)), nm);
  }
}

void rftools_loop(uint32_t now) {
#ifdef MS_TDECK_UI
  MSHeard::loop(now); tool2_loop(now);
#endif
  // leaving the scan page stops the scan before its next step
  if (MSRfTools::scanning() && (cur_page != P_RFTOOLS || rt_mode != RT_SCAN)) MSRfTools::scanStop(MSRfTools::ST_LEFT_PAGE);
  static bool was_scanning = false;
  bool scanning_before = MSRfTools::scanning();
  MSRfTools::loop(now);
  // live views: the scan chart and the Hear me countdown move faster than the 2 s label refresh
  static uint32_t last = 0; static bool hm_was = false;
  bool hm_now = hm_running();
  if (cur_page == P_RFTOOLS && now - last > 400 &&
      ((rt_mode == RT_SCAN && (MSRfTools::scanning() || was_scanning)) || (rt_mode == RT_HEARME && (hm_now || hm_was)))) {
    last = now; refresh_rftools();
  }
  if (hm_console && hm_was && !hm_now) { hm_console = false; hm_print(); }
  hm_was = hm_now;
  was_scanning = scanning_before && MSRfTools::scanning();
  if (scanning_before && !MSRfTools::scanning() && cur_page == P_RFTOOLS) refresh_rftools();   // final state at once
}

// ------------------------------------------------------------------ Tools tiles
static lv_obj_t* rt_tile_st[RT_COUNT];
void rftools_tiles(lv_obj_t* grid, int w) {
  // tiles for the tools that are not elsewhere: Noise floor opens from Radio stats; Hear me is the Discover page's
  // two-way verdict (console "hearme" keeps the test)
  // v2: only Noise floor (Channel scan and Link budget were dropped from the UI; console "scan" / "budget" remain)
  for (int i = 0; i < RT_COUNT; i++) rt_tile_st[i] = nullptr;
  tile(grid, w, RT_ICON[RT_NOISE], RT_TILE[RT_NOISE], rt_tile_cb, (void*)(intptr_t)RT_NOISE, &rt_tile_st[RT_NOISE], &ms_icons_22, C_ACCENT);
}
void rftools_tiles_refresh() {
  char b[32];
  int nf = MSRfTools::noiseNow();
  if (nf) snprintf(b, sizeof(b), "%d dBm", nf); else snprintf(b, sizeof(b), "Measuring");
  tile_set_status(rt_tile_st[RT_NOISE], b, false);
  if (MSRfTools::scanning()) { snprintf(b, sizeof(b), "Scanning %lu s", (unsigned long)(MSRfTools::scanLeftMs() / 1000)); tile_set_status(rt_tile_st[RT_SCAN], b, true); }
  else tile_set_status(rt_tile_st[RT_SCAN], "Pauses mesh", false);
  if (hm_running()) tile_set_status(rt_tile_st[RT_HEARME], "Listening", true);
  else if (hm_started && hm_started == T->discoveryStartedMs()) {
    MSRf::Link links[24]; int others; int k = hm_results(links, &others);
    snprintf(b, sizeof(b), "%d answered", k); tile_set_status(rt_tile_st[RT_HEARME], b, false);
  } else tile_set_status(rt_tile_st[RT_HEARME], "Two-way test", false);
  MSRf::BudgetOut o = MSRf::linkBudget({ lb_ant_dbm(T->prefs()->tx_power_dbm), 2.0f, 2.0f, 1.0f, 10.0f, T->prefs()->sf, T->prefs()->bw, T->prefs()->freq });
  snprintf(b, sizeof(b), "%.0f dB path", o.max_loss_db);
  tile_set_status(rt_tile_st[RT_BUDGET], b, false);
}

// ------------------------------------------------------------------ visual trace (contact page)
// The hop chain as bars: one row per hop (You -> first repeater -> ... -> You), the bar length and colour from the SNR
// the receiving end measured (green good, amber fair, red weak for this radio's spreading factor).
static uint32_t tv_sig = 0;
lv_obj_t* trace_vis_create(lv_obj_t* parent, int w) {
  lv_obj_t* o = box(parent, w, LV_SIZE_CONTENT, NONE);
  flex(o, LV_FLEX_FLOW_COLUMN, 2, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
  tv_sig = 0;
  return o;
}
void trace_vis_update(lv_obj_t* host, const uint8_t* key6) {
  if (!host) return;
  const UITask::TraceResult& tr = T->lastTrace();
  if (!key6 || !tr.started_ms || !tr.at_ms || !tr.len || memcmp(tr.key, key6, 6) != 0) { lv_obj_add_flag(host, LV_OBJ_FLAG_HIDDEN); return; }
  lv_obj_remove_flag(host, LV_OBJ_FLAG_HIDDEN);
  uint32_t sig = tr.tag ^ tr.at_ms ^ ((uint32_t)portrait() << 31);
  if (sig == tv_sig) return;
  tv_sig = sig;
  lv_obj_clean(host);
  int w = SW - 28;   // inside the contact page's answer card (8 px padding)
  int sf = T->prefs()->sf;
  lv_obj_t* cap = label(host, &ms_font_11, C_MUTED, "Signal at each hop (green good, amber fair, red weak)");
  lv_obj_set_width(cap, w); lv_label_set_long_mode(cap, LV_LABEL_LONG_WRAP);
  int lw = w * 58 / 100, vw = lv_text_get_width("+00.0", 5, &ms_font_11, 0) + 4, bmax = w - lw - vw - 6;
  int lh = lv_font_get_line_height(&ms_font_11) + 4;
  for (int i = 0; i <= tr.len; i++) {
    char to[56], t[64];   // each row is the link to this one, from the row above (the first from you)
    if (i == tr.len) snprintf(to, sizeof(to), "You"); else hash_name(tr.hashes[i], to, sizeof(to));
    float snr = tr.snrs[i] / 4.0f;
    MSRf::Quality q = MSRf::snrQuality(snr, sf);
    lv_obj_t* r = box(host, w, lh, NONE);
    snprintf(t, sizeof(t), "> %s", to);
    lv_obj_t* l = label(r, &ms_font_11, C_TEXT, t);
    lv_obj_set_size(l, lw, lh - 4); lv_label_set_long_mode(l, LV_LABEL_LONG_DOT); lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
    // -20 dB .. +15 dB across the bar room
    int bl = scale((int)lroundf(snr * 10), -200, 150, bmax);
    lv_obj_t* bar = box(r, bl, lh - 6, q_color(q), 2);
    lv_obj_align(bar, LV_ALIGN_LEFT_MID, lw + 3, 0);
    snprintf(t, sizeof(t), "%+.1f", snr);
    lv_obj_t* v = label(r, &ms_font_11, q_color(q), t);
    lv_obj_align(v, LV_ALIGN_RIGHT_MID, 0, 0);
  }
}

// ------------------------------------------------------------------ console
static const char* RT_CMD[RT_COUNT] = { "noise", "scan", "hearme", "budget" };
bool rftools_console(const char* cmd, const char* arg) {
  if (strcmp(cmd, "rftools") == 0) {   // rftools <noise|scan|hearme|budget>: opens the view
    for (int i = 0; i < RT_COUNT; i++) if (arg && strcmp(arg, RT_CMD[i]) == 0) { ui_wake(); rftools_open(i); Serial.printf("OK rftools %s\n", arg); return true; }
    Serial.println("ERR rftools <noise|scan|hearme|budget>");
    return true;
  }
  if (strcmp(cmd, "noise") == 0) {   // noise [sample|show]: the trend; sample takes this minute's sample now; show opens the view
    if (arg && strcmp(arg, "sample") == 0) Serial.printf("OK noise sample %s\n", MSRfTools::noiseSampleNow() ? "taken" : "not taken (no value yet)");
    if (arg && strcmp(arg, "save") == 0) { MSRfTools::noiseSaveNow(); Serial.println("OK noise history saved (needs the clock set)"); }
    if (arg && strcmp(arg, "show") == 0) { ui_wake(); rftools_open(RT_NOISE); }
    int lo, avg, hi; bool any = MSRfTools::noiseSummary(lo, avg, hi);
    Serial.printf("NOISE now=%d dBm samples=%lu", MSRfTools::noiseNow(), (unsigned long)MSRfTools::noiseSamples());
    if (any) Serial.printf(" 24h lo=%d avg=%d hi=%d", lo, avg, hi);
    Serial.print("\nNOISE hourly (oldest first, avg/n):");
    MSRfTools::Hour h[24]; MSRfTools::noiseHours(h);
    for (int i = 0; i < 24; i++) { if (h[i].n) Serial.printf(" %d/%u", h[i].avg, h[i].n); else Serial.print(" -"); }
    int8_t m[10]; MSRfTools::noiseMinutes(m, 10);
    Serial.print("\nNOISE last 10 min:");
    for (int i = 0; i < 10; i++) { if (m[i] != MSRfTools::NO_SAMPLE) Serial.printf(" %d", m[i]); else Serial.print(" -"); }
    Serial.println();
    return true;
  }
  if (strcmp(cmd, "scan") == 0) {   // scan start|stop|status: start opens the scan view (it only runs there)
    if (arg && strcmp(arg, "start") == 0) {
      ui_wake(); rftools_open(RT_SCAN);
      const char* why = nullptr;
      if (MSRfTools::scanStart(&why)) Serial.println("OK scan started (stops after 60 s, on 'scan stop' or when the page is left)");
      else Serial.printf("ERR scan: %s\n", why ? why : "?");
      refresh_page(P_RFTOOLS, false);
      return true;
    }
    if (arg && strcmp(arg, "stop") == 0) { MSRfTools::scanStop(MSRfTools::ST_USER); Serial.println("OK scan stop"); return true; }
    MSRf::Band b = MSRfTools::scanBand();
    const MSRfTools::Chan* c = MSRfTools::scanChannels();
    float f, bw; uint8_t sf, cr; bool rest = MSRfTools::scanRestored(f, bw, sf, cr);
    Serial.printf("SCAN %s left=%lus sweeps=%lu cad=%d max_step=%lums skips=%lu last_stop=%s restored=%d saved=%.3f/%.1f/SF%u/CR%u radio_rx=%d\n",
                  MSRfTools::scanning() ? "running" : "idle", (unsigned long)(MSRfTools::scanLeftMs() / 1000), (unsigned long)MSRfTools::scanSweeps(),
                  MSRfTools::scanCadOn(), (unsigned long)MSRfTools::scanMaxStepMs(), (unsigned long)MSRfTools::scanSkips(),
                  MSRfTools::stopText(MSRfTools::lastStop()), rest, f, bw, sf, cr, radio_driver.isInRecvMode());
    for (int i = 0; c && i < b.n; i++)
      Serial.printf("  %c %8.3f MHz avg %6.1f peak %6.1f dBm sweeps %u activity %u\n", i == MSRfTools::scanMeshIndex() ? '*' : ' ', MSRf::bandFreq(b, i),
                    c[i].avg10 / 10.0f, c[i].peak10 / 10.0f, c[i].sweeps, c[i].act);
    return true;
  }
  if (strcmp(cmd, "hearme") == 0) {   // hearme [show]: starts a test (prints the answers after 8 s); show prints the last one
    if (arg && strcmp(arg, "show") == 0) { hm_print(); return true; }
    ui_wake(); rftools_open(RT_HEARME);
    hm_start();
    if (hm_running()) { hm_console = true; Serial.println("OK hearme sent, answers in 8 s"); }
    else Serial.println("ERR hearme: radio busy");
    return true;
  }
  if (strcmp(cmd, "budget") == 0) {   // budget [chip_dbm gain_tx gain_rx loss margin sf bw]: the link budget
    MSRf::Budget in = { lb_ant_dbm(T->prefs()->tx_power_dbm), 2.0f, 2.0f, 1.0f, 10.0f, T->prefs()->sf, T->prefs()->bw, T->prefs()->freq };
    if (arg && *arg) {
      int tx = T->prefs()->tx_power_dbm, sf = in.sf; float g1 = in.gain_tx_dbi, g2 = in.gain_rx_dbi, lo = in.loss_db, mg = in.margin_db, bw = in.bw_khz;
      sscanf(arg, "%d %f %f %f %f %d %f", &tx, &g1, &g2, &lo, &mg, &sf, &bw);
      in = { lb_ant_dbm(tx), g1, g2, lo, mg, sf, bw, T->prefs()->freq };
    }
    MSRf::BudgetOut o = MSRf::linkBudget(in);
    Serial.printf("BUDGET in: %.1f dBm at antenna, gains %.1f/%.1f dBi, loss %.1f dB, margin %.1f dB, SF%d BW %g kHz, %.3f MHz\n",
                  in.tx_dbm, in.gain_tx_dbi, in.gain_rx_dbi, in.loss_db, in.margin_db, in.sf, in.bw_khz, in.freq_mhz);
    Serial.printf("BUDGET out: sensitivity %.1f dBm, EIRP %.1f dBm, max path loss %.1f dB (%.1f with margin), ground %.1f km (%.1f km with margin), horizon %.1f km\n",
                  o.sens_dbm, o.eirp_dbm, o.max_loss_db, o.usable_loss_db, o.ground_km, o.ground_margin_km, o.horizon_km);
    return true;
  }
  if (strcmp(cmd, "tracevis") == 0) {   // the last trace's hop chain with the colour each bar gets
    const UITask::TraceResult& tr = T->lastTrace();
    if (!tr.at_ms || !tr.len) { Serial.println("TRACEVIS no answered trace yet (contact page > Trace)"); return true; }
    Serial.printf("TRACEVIS %d hops, key %02X%02X%02X, SF%d\n", tr.len, tr.key[0], tr.key[1], tr.key[2], T->prefs()->sf);
    static const char* QN[3] = { "good", "fair", "poor" };
    for (int i = 0; i <= tr.len; i++) {
      char a[40], b[40];
      if (i == 0) snprintf(a, sizeof(a), "You"); else hash_name(tr.hashes[i - 1], a, sizeof(a));
      if (i == tr.len) snprintf(b, sizeof(b), "You"); else hash_name(tr.hashes[i], b, sizeof(b));
      float s = tr.snrs[i] / 4.0f;
      Serial.printf("  %s > %s  %+.1f dB  %s\n", a, b, s, QN[MSRf::snrQuality(s, T->prefs()->sf)]);
    }
    return true;
  }
  return false;
}

}  // namespace MSUI
