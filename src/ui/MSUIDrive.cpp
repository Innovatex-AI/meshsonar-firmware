// Drive tab: the map with drive controls on it (Andy, 2026-11-28: "a distinct Drive tab with a start stop", and
// "maps and drive could be semi or fully integrated into one tab"). The map is the view a driver wants (where pings
// were heard, where the gaps are), so the Drive tab is the Map page plus:
//   - a control strip along the bottom: Start / Stop, the live state ("Listening 6 s", "Move 12 m more"), and the
//     drive so far (pings, heard %, distance, time). Tap the strip text to ping now while driving.
//   - a Drive sheet (list button on the strip): "Coverage now" (the best signal heard in the last minute and a
//     10-minute chart), current drive in numbers, repeaters that repeated you, settings, upload and key state, past drives.
// The engine is src/drive/MSDrive.* (pings on #wardriving, echoes, SPIFFS log, upload to MeshSonar with the radio's
// own driver key); this file only shows it.
#include "MSBig.h"
#include "MSUIPriv.h"
#include "MSUnits.h"
#include "MSDrive.h"
#include "MSWifi.h"
#include "MSUplink.h"
#include "MSMapNet.h"
#include "MSDriveExport.h"
#include "MSIcons.h"
#include "MSHomeData.h"
#include <math.h>
#include <helpers/AdvertDataHelpers.h>
#include <esp_heap_caps.h>
#ifdef MS_TDECK_UI
#include "MSKit.h"
#include "MSUIFocus.h"
#endif

#ifdef MS_TDECK_UI
#define TD_TXT(a, b) a
#else
#define TD_TXT(a, b) b
#endif

namespace MSUI {

static lv_obj_t *d_sheet = nullptr, *d_list;
static uint32_t d_sheet_at = 0;

// ------------------------------------------------------------------ Coverage now
// The best SNR and the best RSSI of the packets this radio heard in the last minute, worked out every 5 s, and a
// 10-minute chart with one bar per 30 s (the best SNR heard in it). Walk or drive with the Drive sheet open to see where
// the mesh reaches you; it never transmits. Packets come from MSUplink's raw listeners. While the Drive tab is open the
// capture tap is forced on (who 1, next to the drive engine's own), so this works with "Log packets heard" off.
// Samples are kept in PSRAM and gathered while packets reach the hooks (Drive tab open, logging on, or a drive running).
static const uint32_t CV_STEP_MS = 5000, CV_BAR_MS = 30000;
static const int CV_WIN = 12, CV_BARS = 20;                  // 12 x 5 s = the last minute; 20 x 30 s = 10 minutes
static const int8_t CV_NONE = -128;
static const int CV_LO_DB = -20, CV_HI_DB = 15;              // chart scale (SNR, dB)
struct CvSlot { int8_t snr4, rssi; uint16_t n; bool heard_on; };   // one 5 s slot; heard_on: packets could reach us
struct CvBar { int8_t snr4; bool heard_on; };                 // one 30 s bar
struct Cv { CvSlot slot[CV_WIN]; CvBar bar[CV_BARS]; int si, bi; uint32_t slot_ms, bar_ms, seq; };
static Cv* cv = nullptr;
static bool cv_forced = false;
static uint32_t cv_shown_seq = 0;
static lv_obj_t *cv_panel = nullptr, *cv_snr, *cv_rssi, *cv_line, *cv_chart, *cv_bars[CV_BARS];
static const int CV_CHART_H = 48;

static void cv_raw(const uint8_t* raw, size_t len, int8_t snr4) {   // MeshCore's loop (same task as the UI loop)
  (void)raw; (void)len;
  if (!cv) return;
  int8_t rssi = MSUplink::lastRawRssi();
  CvSlot& s = cv->slot[cv->si];
  if (s.n == 0 || snr4 > s.snr4) s.snr4 = snr4;
  if (s.n == 0 || rssi > s.rssi) s.rssi = rssi;
  if (s.n < 0xFFFF) s.n++;
  CvBar& b = cv->bar[cv->bi];
  if (b.snr4 == CV_NONE || snr4 > b.snr4) b.snr4 = snr4;
}

static void cv_clear_slots() { for (int i = 0; i < CV_WIN; i++) cv->slot[i] = { CV_NONE, CV_NONE, 0, false }; }
static void cv_clear_bars() { for (int i = 0; i < CV_BARS; i++) cv->bar[i] = { CV_NONE, false }; }

// every UI loop (from map_loop): steps the 5 s slots and 30 s bars; drive_tab = the Drive tab is the page shown
void drive_coverage_loop(uint32_t now, bool drive_tab) {
  if (drive_tab != cv_forced) { cv_forced = drive_tab; MSUplink::setTapForced(drive_tab, 1); }
  if (!cv) {
    cv = (Cv*) heap_caps_calloc(1, sizeof(Cv), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!cv) return;
    cv_clear_slots(); cv_clear_bars();
    cv->slot_ms = cv->bar_ms = now;
    MSUplink::addRawListener(cv_raw);
  }
  bool on = MSUplink::tapOn();
  if (on) { cv->slot[cv->si].heard_on = true; cv->bar[cv->bi].heard_on = true; }
  if (now - cv->slot_ms >= CV_STEP_MS) {
    if (now - cv->slot_ms >= CV_STEP_MS * CV_WIN) { cv_clear_slots(); cv->slot_ms = now; }   // a long gap: start over
    else while (now - cv->slot_ms >= CV_STEP_MS) {
      cv->slot_ms += CV_STEP_MS;
      cv->si = (cv->si + 1) % CV_WIN;
      cv->slot[cv->si] = { CV_NONE, CV_NONE, 0, on };
    }
    cv->seq++;
  }
  if (now - cv->bar_ms >= CV_BAR_MS) {
    if (now - cv->bar_ms >= CV_BAR_MS * CV_BARS) { cv_clear_bars(); cv->bar_ms = now; }
    else while (now - cv->bar_ms >= CV_BAR_MS) {
      cv->bar_ms += CV_BAR_MS;
      cv->bi = (cv->bi + 1) % CV_BARS;
      cv->bar[cv->bi] = { CV_NONE, on };
    }
  }
}

static uint32_t cv_grade_color(int snr4) { return snr4 >= 20 ? C_GOOD : snr4 >= -20 ? C_ACCENT : snr4 >= -48 ? C_BEACON : C_DANGER; }
static const char* cv_grade(int snr4) {
  return snr4 >= 20 ? "Good" : snr4 >= -20 ? "Fair" : snr4 >= -48 ? "Weak" : "Edge";
}

static void cv_build(lv_obj_t* parent) {
  int w = SW - 12;
  int l11 = lv_font_get_line_height(&ms_font_11), l13 = lv_font_get_line_height(&ms_font_13), l22 = lv_font_get_line_height(&ms_font_22c);
  int h = 4 + l13 + 2 + l22 + 2 + l11 + 4 + CV_CHART_H + 2 + l11 + 6;
  cv_panel = card(parent, w, h);
  lv_obj_set_style_pad_all(cv_panel, 0, 0);
  lv_obj_set_style_margin_left(cv_panel, 6, 0); lv_obj_set_style_margin_top(cv_panel, 6, 0);
  lv_obj_t* t = label(cv_panel, &ms_font_13, C_ACCENT, "Coverage now");
  lv_obj_set_pos(t, 8, 4);
  int y = 4 + l13 + 2;
  cv_snr = label(cv_panel, &ms_font_22c, C_TEXT, "--");
  lv_obj_set_pos(cv_snr, 8, y);
  cv_rssi = label(cv_panel, &ms_font_13, C_MUTED, "");
  lv_obj_align_to(cv_rssi, cv_snr, LV_ALIGN_OUT_RIGHT_BOTTOM, 10, -2);
  y += l22 + 2;
  cv_line = label(cv_panel, &ms_font_11, C_MUTED, "");
  lv_obj_set_size(cv_line, w - 16, l11); lv_label_set_long_mode(cv_line, LV_LABEL_LONG_DOT);
  lv_obj_set_pos(cv_line, 8, y);
  y += l11 + 4;
  int cw = w - 16;
  cv_chart = box(cv_panel, cw, CV_CHART_H, C_SURF_HI, 4);
  lv_obj_set_pos(cv_chart, 8, y);
  int bw = (cw - 4) / CV_BARS;
  for (int i = 0; i < CV_BARS; i++) {
    cv_bars[i] = box(cv_chart, bw > 3 ? bw - 2 : 1, 0, C_ACCENT, 1);
    lv_obj_set_pos(cv_bars[i], 2 + i * bw + 1, CV_CHART_H);
    lv_obj_add_flag(cv_bars[i], LV_OBJ_FLAG_HIDDEN);
  }
  y += CV_CHART_H + 2;
  char cap[80]; snprintf(cap, sizeof(cap), "Last 10 min, %d to +%d dB", CV_LO_DB, CV_HI_DB);
  lv_obj_t* c = label(cv_panel, &ms_font_11, C_MUTED, cap);
  lv_obj_set_size(c, w - 16, l11); lv_label_set_long_mode(c, LV_LABEL_LONG_DOT);
  lv_obj_set_pos(c, 8, y);
  cv_shown_seq = 0xFFFFFFFF;
}

// shows the newest figures (only when a 5 s step went by, or force)
static void cv_show(bool force) {
  if (!cv_panel || !cv) return;
  if (!force && cv->seq == cv_shown_seq) return;
  cv_shown_seq = cv->seq;
  int best = CV_NONE, rssi = CV_NONE, n = 0, listened = 0;
  for (int i = 0; i < CV_WIN; i++) {
    const CvSlot& s = cv->slot[i];
    if (s.heard_on) listened++;
    if (!s.n) continue;
    n += s.n;
    if (best == CV_NONE || s.snr4 > best) best = s.snr4;
    if (rssi == CV_NONE || s.rssi > rssi) rssi = s.rssi;
  }
  char b[96];
  if (n) {
    snprintf(b, sizeof(b), "SNR %+.1f dB", best / 4.0f); lbl_set(cv_snr, b); lbl_color(cv_snr, cv_grade_color(best));
    snprintf(b, sizeof(b), "%d dBm", rssi); lbl_set(cv_rssi, b);
    snprintf(b, sizeof(b), "%s · %d in 1 min", cv_grade(best), n); lbl_set(cv_line, b);
  } else {
    lbl_set(cv_snr, "--"); lbl_color(cv_snr, C_MUTED); lbl_set(cv_rssi, "");
    if (!MSUplink::tapOn()) lbl_set(cv_line, TD_TXT("Listens while Drive is open", "Listens on the Map tab"));
    else if (listened < CV_WIN) { snprintf(b, sizeof(b), "Nothing heard yet (%d s)", listened * 5); lbl_set(cv_line, b); }
    else lbl_set(cv_line, "Nothing heard in the last minute");
  }
  lv_obj_align_to(cv_rssi, cv_snr, LV_ALIGN_OUT_RIGHT_BOTTOM, 10, -2);
  // bars, oldest on the left; the newest (still filling) is the right-most
  for (int i = 0; i < CV_BARS; i++) {
    const CvBar& br = cv->bar[(cv->bi + 1 + i) % CV_BARS];
    lv_obj_t* o = cv_bars[i];
    if (!br.heard_on) { lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN); continue; }   // not listening then: no bar
    int hgt = 2; uint32_t col = C_DIM;                                           // listening, nothing heard: a stub
    if (br.snr4 != CV_NONE) {
      float db = br.snr4 / 4.0f;
      if (db < CV_LO_DB) db = CV_LO_DB; if (db > CV_HI_DB) db = CV_HI_DB;
      hgt = 3 + (int)((db - CV_LO_DB) * (CV_CHART_H - 5) / (CV_HI_DB - CV_LO_DB));
      col = cv_grade_color(br.snr4);
    }
    lv_obj_set_height(o, hgt);
    lv_obj_set_y(o, CV_CHART_H - 1 - hgt);
    lv_obj_set_style_bg_color(o, C(col), 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
  }
}


static void fmt_dur(char* o, size_t n, uint32_t s) {
  if (s < 3600) snprintf(o, n, "%u:%02u", (unsigned)(s / 60), (unsigned)(s % 60));
  else snprintf(o, n, "%uh %02um", (unsigned)(s / 3600), (unsigned)(s % 3600 / 60));
}
static void fmt_km(char* o, size_t n, uint32_t m) {
  fmt_dist_m(o, n, (double)m);
}

// a repeater named from your contacts when its path hash matches one (1-3 bytes of its key)
static const char* rpt_name(const char* hex) {
  uint8_t b[3]; int n = 0;
  for (const char* p = hex; p[0] && p[1] && n < 3; p += 2) { char t[3] = { p[0], p[1], 0 }; b[n++] = (uint8_t) strtoul(t, nullptr, 16); }
  if (!n) return nullptr;
  ContactsIterator it = the_mesh.startContactsIterator();
  ContactInfo c;
  static char name[32];
  while (it.hasNext(&the_mesh, c))
    if (c.type == ADV_TYPE_REPEATER && memcmp(c.id.pub_key, b, n) == 0) { strncpy(name, c.name, sizeof(name) - 1); name[sizeof(name) - 1] = 0; return name; }
  return nullptr;
}

// "two-way: Hilltop in +3.5 / out -2.0 dB" (strip) or "Hilltop: in +3.5 / out -2.0 dB" (sheet)
static void two_way_text(char* o, size_t n, const MSDrive::Live& lv, bool strip) {
  if (lv.tw_state == 2) { snprintf(o, n, "%s", strip ? "two-way: no repeater answered" : "No repeater answered the last check"); return; }
  const char* nm = rpt_name(lv.tw_hex);
  char hx[9]; snprintf(hx, sizeof(hx), "%.8s", lv.tw_hex);
  snprintf(o, n, "%s%s in %+.1f / out %+.1f dB", strip ? "two-way: " : "", nm ? nm : hx, lv.tw_in4 / 4.0f, lv.tw_out4 / 4.0f);
  if (!strip && nm) { size_t l = strlen(o); snprintf(o + l, n - l, " · %s", hx); }
}

static void drive_sheet_fill();
static bool d_adv = false;   // the "Advanced" rows are open
// ------------------------------------------------------------------ sheet
static void set_cb(lv_event_t* e) {
  int id = (int)(intptr_t) lv_event_get_user_data(e);
  MSDrive::Settings s = MSDrive::settings();
  static const uint16_t IV[] = { 10, 15, 20, 30, 45, 60, 90, 120 };
  static const uint16_t DS[] = { 15, 25, 50, 100, 200, 500 };
  static const uint8_t LS[] = { 4, 6, 8, 10, 12, 15, 20 };
  static const uint8_t UE[] = { 1, 2, 5, 10, 15, 30, 60 };
  auto next16 = [](const uint16_t* a, int n, uint16_t v) { for (int i = 0; i < n; i++) if (a[i] > v) return a[i]; return a[0]; };
  auto next8 = [](const uint8_t* a, int n, uint8_t v) { for (int i = 0; i < n; i++) if (a[i] > v) return a[i]; return a[0]; };
  switch (id) {
    case 0: s.interval_s = next16(IV, 8, s.interval_s); break;
    case 1: s.min_distance_m = next16(DS, 6, s.min_distance_m); break;
    case 2: s.listen_s = next8(LS, 7, s.listen_s); break;
    case 3: s.upload_live = !s.upload_live; break;
    case 4: s.upload_every_min = next8(UE, 7, s.upload_every_min); break;
    case 5: MSDrive::uploadNow(); toast("Drive", "Uploading when Wi-Fi allows", -1); drive_sheet_fill(); return;
    case 6: MSDrive::pingNow(); drive_sheet_fill(); return;
    case 7: s.two_way = !s.two_way; break;
    case 9: s.smart = !s.smart; break;
    case 10: MSWeb::open(10); drive_sheet_fill(); return;   // the radio's web page (exports at /drives) for 10 min idle
    case 8: {   // home zone: Off -> 200 m -> 500 m -> 1 km -> Off, centred on where the radio is now
      static const uint16_t HR[] = { 200, 500, 1000 };
      uint16_t r = s.home_radius_m == 0 ? HR[0] : s.home_radius_m < 500 ? HR[1] : s.home_radius_m < 1000 ? HR[2] : 0;
      if (!MSDrive::setHomeHere(r)) toast("Home zone", "Needs a GPS fix to set where home is", -1);
      drive_sheet_fill(); return;
    }
    case 11: d_adv = !d_adv; drive_sheet_fill(); return;
    default: return;
  }
  MSDrive::setSettings(s);
  drive_sheet_fill();
}

static void cap(const char* t) {
  lv_obj_t* c = label(d_list, &ms_font_11, C_MUTED, t);
  lv_obj_set_style_pad_hor(c, 8, 0); lv_obj_set_style_pad_top(c, 6, 0);
}

// repeaters that repeated you, most pings first: last on the sheet, the settings stay in reach above it
static void drive_sheet_fill() {
  if (!d_list) return;
  d_sheet_at = millis();
  int keep_y = lv_obj_get_scroll_y(d_list);   // the 2 s refresh rebuilds the list: stay where the user scrolled to
  while (lv_obj_get_child_count(d_list) > 1) lv_obj_delete(lv_obj_get_child(d_list, 1));   // all but "Coverage now"
  cv_show(true);
  char a[64], b[96], c2[24], d2[24];
  MSDrive::Stats st; MSDrive::stats(st);
  MSDrive::Live lv; MSDrive::live(lv);
  bool on = MSDrive::state() != MSDrive::IDLE;

  // current drive in numbers: the four a driver asks for first, then signal
  cap(on ? "This drive" : (MSDrive::driveId() ? "Last drive" : "No drive yet"));
  lv_obj_t* grid = box(d_list, SW - 12, LV_SIZE_CONTENT, NONE);
  flex(grid, LV_FLEX_FLOW_ROW_WRAP, 6, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  lv_obj_set_style_pad_hor(grid, 6, 0);
  fmt_km(c2, sizeof(c2), st.distance_m); fmt_dur(d2, sizeof(d2), st.duration_s);
  char v[4][24]; const char* k[4] = { "pings", "heard", "driven", "time" };
  snprintf(v[0], 24, "%u", (unsigned)st.pings); snprintf(v[1], 24, "%u%%", st.heard_pct);
  snprintf(v[2], 24, "%s", c2); snprintf(v[3], 24, "%s", d2);
  // the grid is SW - 12 wide with 6 px padding each side and 6 px gaps: four across in landscape, two in portrait
  bool two = portrait();
  int tw = two ? (SW - 12 - 12 - 6) / 2 : (SW - 12 - 12 - 18) / 4;
  lv_obj_remove_flag(grid, LV_OBJ_FLAG_CLICKABLE);
  const lv_font_t* vf = &ms_font_15b;   // one size for all four, small enough for the longest ("1,234 km", "12h 45m", large text)
  for (const lv_font_t* f : { (const lv_font_t*)&ms_font_13, (const lv_font_t*)&ms_font_11 }) {
    bool cut = false; for (int i = 0; i < 4; i++) cut |= lv_text_get_width(v[i], strlen(v[i]), vf, 0) > tw - 12 - 2 * BORDER_W;
    if (cut) vf = f;
  }
  if (!two) for (int i = 0; i < 4; i++) if (lv_text_get_width(v[i], strlen(v[i]), vf, 0) > tw - 12 - 2 * BORDER_W) {   // large text sideways: two rows of two
    tw = (SW - 12 - 12 - 6) / 2; vf = &ms_font_15b; break;
  }
  for (int i = 0; i < 4; i++) {
    lv_obj_t* t = card(grid, tw, 48);
    lv_obj_remove_flag(t, LV_OBJ_FLAG_CLICKABLE);   // a drag that starts on a tile still scrolls the sheet
    lv_obj_add_flag(t, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_set_style_pad_all(t, 4, 0);
    lv_obj_t* vl = label(t, vf, i == 1 ? (st.heard_pct >= 50 ? C_HEARD : C_BEACON) : C_TEXT, v[i]);
    lv_obj_align(vl, LV_ALIGN_TOP_LEFT, 2, 0);
    lv_obj_t* kl = label(t, &ms_font_11, C_MUTED, k[i]);
    lv_obj_align(kl, LV_ALIGN_BOTTOM_LEFT, 2, 0);
  }
  if (st.has_snr) snprintf(b, sizeof(b), "Best SNR %.1f dB · median %.1f dB · %d repeater%s", st.best_snr4 / 4.0f, st.median_snr4 / 4.0f, st.repeaters, st.repeaters == 1 ? "" : "s");
  else snprintf(b, sizeof(b), "%s", on ? "Nothing repeated yet" : TD_TXT("No drive yet", "Start a drive on the Live tab"));
  lv_obj_t* sl = label(d_list, &ms_font_11, C_TEXT, b);
  lv_obj_set_style_pad_hor(sl, 8, 0);
  lv_obj_set_width(sl, SW - 16); lv_label_set_long_mode(sl, LV_LABEL_LONG_WRAP);
  if (st.skipped) {
    snprintf(b, sizeof(b), "Smart pinging: %u flood%s saved", (unsigned)st.skipped, st.skipped == 1 ? "" : "s");
    lv_obj_t* kl2 = label(d_list, &ms_font_11, C_MUTED, b);
    lv_obj_set_style_pad_hor(kl2, 8, 0); lv_obj_set_width(kl2, SW - 16); lv_label_set_long_mode(kl2, LV_LABEL_LONG_WRAP);
  }
  // the states a driver needs to see plainly: inside the home zone, GPS fix too old to ping, the last two-way check
  if (lv.in_home) list_row(d_list, LV_SYMBOL_HOME, C_SURF_HI, C_BEACON, "Home zone", "No pings or uploads here", nullptr);
  if (on && lv.fix_old) list_row(d_list, LV_SYMBOL_GPS, C_SURF_HI, C_BEACON, "GPS fix is old", "Pings wait for a fix less than 5 s old", nullptr);
  if (lv.tw_state) {
    char tw[80], age[16] = "";
    two_way_text(tw, sizeof(tw), lv, false);
    if (lv.tw_age_s >= 60) snprintf(age, sizeof(age), "%u min ago", (unsigned)(lv.tw_age_s / 60)); else snprintf(age, sizeof(age), "last ping");
    list_row(d_list, LV_SYMBOL_SHUFFLE, C_SURF_HI, lv.tw_state == 1 ? C_HEARD : C_MUTED, "Two-way check", tw, age);
  }
  if (on) {
    lv_obj_t* r = list_row(d_list, LV_SYMBOL_UPLOAD, C_ACCENT_CT, C_ON_ACCENT_CT, "Ping now", lv.text ? lv.text : "", nullptr);
    lv_obj_add_event_cb(r, set_cb, LV_EVENT_CLICKED, (void*)6);
  }

  // upload and the radio's own MeshSonar driver key
  MSDrive::Settings s = MSDrive::settings();
  auto row = [](int id, const char* tag, const char* t, const char* sub, const char* val) {
    lv_obj_t* r = list_row(d_list, tag, C_SURF_HI, C_TEXT, t, sub, val);
    lv_obj_add_event_cb(r, set_cb, LV_EVENT_CLICKED, (void*)(intptr_t)id);
  };
  MSDrive::UploadStatus us; MSDrive::uploadStatus(us);
  static const char* KS[] = { "No key yet: made on the first upload", "Getting a driver key...", "Driver key ", "Key refused: " MS_TAP_L " to get a new one" };
  snprintf(b, sizeof(b), "%s%s · %s", KS[us.key], us.key == MSDrive::KEY_OK ? us.key_prefix : "", MSWifi::connected() ? "Wi-Fi on" : "no Wi-Fi");
  snprintf(a, sizeof(a), "%u waiting · %u uploaded", (unsigned)us.pending, (unsigned)us.synced);
  lv_obj_t* ur = list_row(d_list, LV_SYMBOL_UPLOAD, C_ACCENT_CT, C_ON_ACCENT_CT, us.busy ? "Uploading..." : "Upload now", a, nullptr);
  lv_obj_add_event_cb(ur, set_cb, LV_EVENT_CLICKED, (void*)5);
  if (us.last && *us.last && strcmp(us.last, "Nothing to upload") != 0) { lv_obj_t* ll = label(d_list, &ms_font_11, C_MUTED, us.last); lv_obj_set_style_pad_hor(ll, 8, 0); }
  row(9, LV_SYMBOL_EYE_CLOSE, "Smart pinging", "Full pings only where the map has gaps", s.smart ? "On" : "Off");
  if (s.home_radius_m) fmt_dist_m(a, sizeof(a), s.home_radius_m); else snprintf(a, sizeof(a), "Off");
  row(8, LV_SYMBOL_HOME, "Home zone", "No pings or uploads around where you are now", a);
  if (us.key == MSDrive::KEY_BAD) {
    lv_obj_t* r = list_row(d_list, LV_SYMBOL_REFRESH, C_SURF_HI, C_BEACON, "Get a new driver key", "The old one was refused", nullptr);
    lv_obj_add_event_cb(r, [](lv_event_t* e) { (void)e; MSDrive::newKey(); drive_sheet_fill(); }, LV_EVENT_CLICKED, nullptr);
  }
  // what almost nobody changes, and the exports
  lv_obj_t* ad = list_row(d_list, d_adv ? LV_SYMBOL_DOWN : LV_SYMBOL_RIGHT, C_SURF_HI, C_TEXT, "Advanced", d_adv ? MS_TAP " to close" : "Timing, uploads, exports, layers", nullptr);
  lv_obj_add_event_cb(ad, set_cb, LV_EVENT_CLICKED, (void*)11);
  if (!d_adv) { lv_obj_update_layout(d_list); lv_obj_scroll_to_y(d_list, keep_y, LV_ANIM_OFF); return; }
  snprintf(a, sizeof(a), "%u s", s.interval_s); row(0, LV_SYMBOL_REFRESH, "Ping every", "At most this often", a);
  fmt_dist_m(a, sizeof(a), s.min_distance_m); row(1, LV_SYMBOL_GPS, "Move at least", "Between two pings", a);
  snprintf(a, sizeof(a), "%u s", s.listen_s); row(2, LV_SYMBOL_AUDIO, "Listen for repeats", "After each ping", a);
  row(7, LV_SYMBOL_SHUFFLE, "Two-way check", "How well a repeater hears you", s.two_way ? "On" : "Off");
  row(3, LV_SYMBOL_WIFI, "Live upload", "While driving, on Wi-Fi", s.upload_live ? "On" : "Off");
  snprintf(a, sizeof(a), "%u min", s.upload_every_min); row(4, LV_SYMBOL_UPLOAD, "Upload every", "While driving", a);
  {
    lv_obj_t* r = list_row(d_list, LV_SYMBOL_IMAGE, C_SURF_HI, C_TEXT, "Map layers", "What the map shows", nullptr);
    lv_obj_add_event_cb(r, [](lv_event_t* e) { (void)e; if (d_sheet) lv_obj_add_flag(d_sheet, LV_OBJ_FLAG_HIDDEN); map_opts_open(); }, LV_EVENT_CLICKED, nullptr);
  }
  lv_obj_t* kl = label(d_list, &ms_font_11, C_MUTED, b);
  lv_obj_set_style_pad_hor(kl, 8, 0); lv_obj_set_width(kl, SW - 16); lv_label_set_long_mode(kl, LV_LABEL_LONG_WRAP);
  // drive exports (CSV, GPX, KML) on the radio's web page: MSWebDrives.cpp
  if (MSWeb::isOpen() && MSWeb::running() && MSWifi::connected()) {
    snprintf(b, sizeof(b), "Open http://%s/drives on this Wi-Fi. Code %s", MSWifi::ip().c_str(), MSWeb::code());
    list_row(d_list, LV_SYMBOL_DOWNLOAD, C_ACCENT_CT, C_ON_ACCENT_CT, "Export drives", b, nullptr);
  } else if (MSWifi::connected()) {
    lv_obj_t* r = list_row(d_list, LV_SYMBOL_DOWNLOAD, C_SURF_HI, C_TEXT, "Export drives", "CSV, GPX or KML, from the radio's web page", nullptr);
    lv_obj_add_event_cb(r, set_cb, LV_EVENT_CLICKED, (void*)10);
  } else {
    lv_obj_t* el = label(d_list, &ms_font_11, C_MUTED, "Exports (CSV, GPX, KML): join Wi-Fi, then " MS_TAP_L " Export drives here");
    lv_obj_set_style_pad_hor(el, 8, 0); lv_obj_set_width(el, SW - 16); lv_label_set_long_mode(el, LV_LABEL_LONG_WRAP);
  }

  lv_obj_update_layout(d_list);
  lv_obj_scroll_to_y(d_list, keep_y, LV_ANIM_OFF);
}

// ------------------------------------------------------------------ Drive page (0.4): header, tabs Live | Stats | Repeaters | History
// Andy approved this layout on 2026-12-04 ("a simple chart dont cut it, i need stats, maps, everything"). The map is the
// Map page's own view, shrunk to the left of Live (landscape) or its top (portrait) through map_set_viewport(). Every
// figure comes from MSDrive (the engine), MSMapNet (the coverage overlay) or the contacts; nothing is made up: a figure
// that is not known shows "—" with the reason under it.
enum { TAB_LIVE = 0, TAB_STATS, TAB_RPT, TAB_HIST, TAB_N };
static lv_obj_t* d_page = nullptr;
static lv_obj_t *d_title, *d_right, *d_tabs[TAB_N], *d_panel[TAB_N];
static int d_tab = TAB_LIVE;
static int d_y0 = 0, d_ch = 0;              // content top and height (below the tab row)
// Live
static lv_obj_t *l_place = nullptr;
// Stats
static lv_obj_t *sc_val[4], *sc_sub[4];
// Repeaters / History
static lv_obj_t *r_list, *h_list;
static uint32_t r_ver = 0xFFFFFFFF, h_sig = 0xFFFFFFFF, s_ver = 0xFFFFFFFF;

static int lh(const lv_font_t* f) { return lv_font_get_line_height(f); }

// weak: heard, but within 5 dB of what LoRa can still decode at this spreading factor (SF7 -7.5 dB ... SF12 -20 dB)
bool drive_snr_weak(int8_t snr4) {
  int sf = MSDrive::radioSf();
  if (sf < 7 || sf > 12) sf = 8;
  float floor_db = -7.5f - 2.5f * (sf - 7);
  return snr4 / 4.0f < floor_db + 5.0f;
}
static uint32_t snr_color(int8_t snr4) { return drive_snr_weak(snr4) ? C_BEACON : C_GOOD; }

static void fmt_mi(char* o, size_t n, uint32_t m) { MSUnits::trip(o, n, (double)m); }   // miles or km (Distances)
// speed from the last two track points (GPS positions the engine logged), when they are under 30 s apart
static bool speed_mps(float& out) {
  int n = MSDrive::pointCount();
  if (MSDrive::state() == MSDrive::IDLE || n < 2) return false;
  MSDrive::Point a, b;
  if (!MSDrive::point(n - 2, a) || !MSDrive::point(n - 1, b) || b.ts <= a.ts || b.ts - a.ts > 30) return false;
  double d = MSDriveExport::distME6(a.lat_e6, a.lon_e6, b.lat_e6, b.lon_e6);
  out = (float)(d / (b.ts - a.ts));
  return true;
}
// contact (repeater) whose key starts with these 1-3 hash bytes
static bool rpt_contact(const char* hex, ContactInfo& out) {
  uint8_t b[3]; int n = 0;
  for (const char* p = hex; p[0] && p[1] && n < 3; p += 2) { char t[3] = { p[0], p[1], 0 }; b[n++] = (uint8_t) strtoul(t, nullptr, 16); }
  if (!n) return false;
  ContactsIterator it = the_mesh.startContactsIterator();
  while (it.hasNext(&the_mesh, out)) if (out.type == ADV_TYPE_REPEATER && memcmp(out.id.pub_key, b, n) == 0) return true;
  return false;
}

// a small figure card: TITLE (small caps), a value, a line under it
static lv_obj_t* fig_card(lv_obj_t* parent, int w, int h, const char* title, uint32_t color, lv_obj_t** val, lv_obj_t** sub, const lv_font_t* vf = &ms_font_15b) {
  lv_obj_t* k = card(parent, w, h);
  lv_obj_set_style_pad_all(k, 0, 0);
  lv_obj_remove_flag(k, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_remove_flag(k, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_flag(k, LV_OBJ_FLAG_EVENT_BUBBLE);
  int y = 3;
  lv_obj_t* t = label(k, &ms_font_11, color, title);
  lv_obj_set_width(t, w - 10); lv_label_set_long_mode(t, LV_LABEL_LONG_CLIP); lv_obj_set_pos(t, 5, y);
  y += lh(&ms_font_11);
  *val = label(k, vf, C_TEXT, "—");
  lv_obj_set_size(*val, w - 10, lh(vf)); lv_label_set_long_mode(*val, LV_LABEL_LONG_DOT); lv_obj_set_pos(*val, 5, y);
  y += lh(vf);
  *sub = label(k, &ms_font_11, C_MUTED, "");
  lv_obj_set_size(*sub, w - 10, lh(&ms_font_11)); lv_label_set_long_mode(*sub, LV_LABEL_LONG_DOT); lv_obj_set_pos(*sub, 5, y);
  return k;
}
static int fig_h(const lv_font_t* vf = &ms_font_15b) { return 3 + lh(&ms_font_11) + lh(vf) + lh(&ms_font_11) + 4; }
// the value in the card's bold font, or one size smaller when it would not fit whole ("paused", "+3/-12")
static void set_fig(lv_obj_t* v, lv_obj_t* sb, const char* val, uint32_t col, const char* sub) {
  if (lbl_set(v, val)) {
    lv_point_t sz; lv_text_get_size(&sz, val, &ms_font_15b, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    lv_obj_set_style_text_font(v, sz.x <= lv_obj_get_style_width(v, 0) ? &ms_font_15b : &ms_font_13, 0);
  }
  lbl_color(v, col); lbl_set(sb, sub);
}

// ---- controls
#ifndef MS_TDECK_UI
static void start_cb(lv_event_t* e) {
  (void)e;
  if (!drive_confirm(false)) { toast("Start a drive?", MS_TOUCH " Start drive again", -1); return; }
  if (!MSDrive::start()) toast("Drive", MSDrive::statusText(), -1); else map_follow_me();   // a drive follows you on the map (2.1.0)
  drive_ui_tick(true);
}
static void stop_cb(lv_event_t* e) { (void)e; MSDrive::stop(); drive_ui_tick(true); }
#endif
static void ping_cb(lv_event_t* e) {
  (void)e;
  if (MSDrive::state() != MSDrive::RUNNING) { toast("Drive", MSDrive::state() == MSDrive::PAUSED ? "Paused while a phone app is connected" : "Not driving", -1); return; }
  if (MSDrive::paused()) { toast("Drive", "Paused: resume to ping", -1); return; }
  if (!MSDrive::pingNow()) toast("Drive", MSDrive::statusText(), -1);
  drive_ui_tick(true);
}
static void sheet_close(lv_event_t* e) { (void)e; if (d_sheet) lv_obj_add_flag(d_sheet, LV_OBJ_FLAG_HIDDEN); release_pages(); }
static void sheet_open_cb(lv_event_t* e) {
  (void)e;
  if (!d_sheet) return;
  drive_sheet_fill();
  lv_obj_remove_flag(d_sheet, LV_OBJ_FLAG_HIDDEN);
  lv_obj_move_foreground(d_sheet);
}

static void tab_show(int t);
#ifndef MS_TDECK_UI
static void tab_cb(lv_event_t* e) { tab_show((int)(intptr_t) lv_event_get_user_data(e)); }
#endif

// ---- Live (Drive v2, Andy 2026-12-04: "the panel needs to be collapsible so I can see the map. I prefer the drive live
// to not be so cluttered"). The map fills the content area; a translucent dock at its bottom has a drag handle and two
// states: collapsed (one row: heard %, last SNR, next, and Pause / Ping / Stop icons) and expanded (four big figures,
// the two-way line, Pause | Ping | Stop). Tap the handle or the strip, or drag up / down, to switch; the state is kept
// in RAM. The map's attribution, scale bar and node card sit above the dock (drive_bar_height()).
#ifdef MS_TDECK_UI
static lv_obj_t* small_label(lv_obj_t* p, const lv_font_t* f, uint32_t c, const char* t, int w);
static uint32_t pct_color(int p) { return p >= 50 ? C_GOOD : p > 0 ? C_BEACON : C_DANGER; }
#else
static bool dk_open = false;                    // remembered while the radio runs
static lv_obj_t *dk = nullptr, *dk_row, *dk_big;
static lv_obj_t *dk_v[3], *dk_k[3];             // collapsed: value + key pairs
static lv_obj_t *dk_ib[3], *dk_ibl[3];          // collapsed icon buttons (pause, ping, stop) and their labels
static lv_obj_t *dk_last, *dk_start_c;          // collapsed, not driving
static lv_obj_t *dk_bv[4], *dk_bk[4], *dk_tw, *dk_b[3], *dk_bl[3], *dk_start_e;
static int dk_hc = 36, dk_he = 92, dk_press_y = 0;
static const int DK_HANDLE = 10;

int drive_bar_height() { return paths_on() ? paths_panel_h() : dk_open ? dk_he : dk_hc; }   // plain numbers: the map asks while it is being rebuilt

static void dk_apply() {
  if (!dk) return;
  lv_obj_set_height(dk, dk_open ? dk_he : dk_hc);
  lv_obj_align(dk, LV_ALIGN_BOTTOM_LEFT, 0, 0);
  if (dk_open) { lv_obj_add_flag(dk_row, LV_OBJ_FLAG_HIDDEN); lv_obj_remove_flag(dk_big, LV_OBJ_FLAG_HIDDEN); }
  else { lv_obj_remove_flag(dk_row, LV_OBJ_FLAG_HIDDEN); lv_obj_add_flag(dk_big, LV_OBJ_FLAG_HIDDEN); }
  map_bottom_changed();
}
static void dk_evt(lv_event_t* e) {
  lv_event_code_t c = lv_event_get_code(e);
  lv_indev_t* in = lv_indev_active();
  if (!in) return;
  lv_point_t p; lv_indev_get_point(in, &p);
  if (c == LV_EVENT_PRESSED) { dk_press_y = p.y; return; }
  if (c != LV_EVENT_RELEASED && c != LV_EVENT_PRESS_LOST) return;
  int dy = p.y - dk_press_y;
  bool was = dk_open;
  if (dy < -12) dk_open = true;           // swipe up opens
  else if (dy > 12) dk_open = false;      // swipe down collapses
  else dk_open = !dk_open;                // a tap on the handle or the strip
  if (was != dk_open) { dk_apply(); drive_ui_tick(true); }
}
static void pause_cb(lv_event_t* e) {
  (void)e;
  if (MSDrive::state() == MSDrive::IDLE) { toast("Drive", "Not driving", -1); return; }
  if (!MSDrive::setPaused(!MSDrive::paused())) toast("Drive", MSDrive::statusText(), -1);
  drive_ui_tick(true);
}
static lv_obj_t* small_label(lv_obj_t* p, const lv_font_t* f, uint32_t c, const char* t, int w) {
  lv_obj_t* l = label(p, f, c, t);
  lv_obj_set_size(l, w, lh(f)); lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
  return l;
}
static void tint_stop(lv_obj_t* b) {
  lv_obj_set_style_bg_color(b, C(C_DANGER), 0); lv_obj_set_style_bg_opa(b, LV_OPA_20, 0);
  lv_obj_set_style_border_color(b, C(C_DANGER), 0); lv_obj_set_style_border_width(b, 1, 0);
}

static void live_build(lv_obj_t* pn) {
  int W = SW, H = d_ch;
  map_set_viewport(0, d_y0, W, H);   // the whole content area, both orientations
  dk_hc = DK_HANDLE + 30;   // 40 px: the collapsed dock is a tap target (uiaudit, 2.1.0)
  dk_he = DK_HANDLE + lh(&ms_font_22c) + lh(&ms_font_11) + 2 + lh(&ms_font_11) + 4 + 26 + 6;
  lv_obj_t* host = map_host();
  lv_obj_t* par = host ? host : pn;
  dk = box(par, W, dk_hc, C_BG, 8);
  lv_obj_set_style_bg_opa(dk, LV_OPA_COVER, 0);   // solid: map labels must not show through the figures
  lv_obj_set_style_radius(dk, 0, 0);
  lv_obj_set_style_border_side(dk, LV_BORDER_SIDE_TOP, 0);
  lv_obj_set_style_border_color(dk, C(C_OUTLINE_V), 0); lv_obj_set_style_border_width(dk, 1, 0);
  lv_obj_remove_flag(dk, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(dk, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_remove_flag(dk, LV_OBJ_FLAG_GESTURE_BUBBLE);
  lv_obj_add_event_cb(dk, dk_evt, LV_EVENT_PRESSED, nullptr);
  lv_obj_add_event_cb(dk, dk_evt, LV_EVENT_RELEASED, nullptr);
  lv_obj_add_event_cb(dk, dk_evt, LV_EVENT_PRESS_LOST, nullptr);
  lv_obj_remove_flag(dk, LV_OBJ_FLAG_SCROLL_CHAIN);
  lv_obj_t* hb = box(dk, 34, 4, C_MUTED, 2);
  lv_obj_remove_flag(hb, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_align(hb, LV_ALIGN_TOP_MID, 0, 3);

  // collapsed row
  dk_row = box(dk, W, 28, NONE);
  lv_obj_set_pos(dk_row, 0, DK_HANDLE - 1);
  lv_obj_remove_flag(dk_row, LV_OBJ_FLAG_CLICKABLE); lv_obj_remove_flag(dk_row, LV_OBJ_FLAG_SCROLLABLE);
  int ibw = 30, ibh = 24, ig = 4, right = W - 4 - 3 * ibw - 2 * ig;
  static const char* IC[3] = { MSI_PAUSE, MSI_ANTENNA, LV_SYMBOL_STOP };
  static lv_event_cb_t ICB[3] = { pause_cb, ping_cb, stop_cb };
  for (int i = 0; i < 3; i++) {
    dk_ib[i] = button(dk_row, ibw, ibh, C_SURF_HI, i == 2 ? C_DANGER : C_TEXT, IC[i], ICB[i], nullptr);
    dk_ibl[i] = lv_obj_get_child(dk_ib[i], 0);
    if (i < 2) lv_obj_set_style_text_font(dk_ibl[i], &ms_icons_14, 0);
    if (i == 2) tint_stop(dk_ib[i]);
    lv_obj_set_pos(dk_ib[i], right + i * (ibw + ig), 2);
  }
  for (int i = 0; i < 3; i++) {
    dk_v[i] = label(dk_row, &ms_font_15b, C_TEXT, "—");
    dk_k[i] = label(dk_row, &ms_font_11, C_MUTED, "");
  }
  dk_start_c = button(dk_row, 112, ibh, C_GOOD, C_BG, LV_SYMBOL_PLAY " Start drive", start_cb, nullptr);
  lv_obj_set_pos(dk_start_c, W - 4 - 112, 2);
  dk_last = small_label(dk_row, &ms_font_11, C_MUTED, "", W - 112 - 16);
  lv_obj_set_pos(dk_last, 8, (28 - lh(&ms_font_11)) / 2);

  // expanded
  dk_big = box(dk, W, dk_he - DK_HANDLE, NONE);
  lv_obj_set_pos(dk_big, 0, DK_HANDLE);
  lv_obj_remove_flag(dk_big, LV_OBJ_FLAG_CLICKABLE); lv_obj_remove_flag(dk_big, LV_OBJ_FLAG_SCROLLABLE);
  // four columns; the last one is as wide as "repeaters" needs (upright, Large text), the others share the rest
  lv_point_t rw; lv_text_get_size(&rw, "repeaters", &ms_font_11, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
  int cw = (W - 8) / 4, lw = cw;
  if (rw.x + 5 > cw) { lw = rw.x + 5; cw = (W - 8 - lw) / 3; }
  lv_text_get_size(&rw, "last SNR", &ms_font_11, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
  const char* BK[4] = { "heard", rw.x > cw - 4 ? "SNR" : "last SNR", "next", "repeaters" };
  for (int i = 0; i < 4; i++) {
    int iw = (i == 3 ? lw : cw) - 4;
    dk_bv[i] = small_label(dk_big, &ms_font_22c, C_TEXT, "—", iw);
    lv_label_set_long_mode(dk_bv[i], LV_LABEL_LONG_CLIP);   // not DOT: that writes its dots into the text, which is measured below
    lv_obj_set_style_text_align(dk_bv[i], LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(dk_bv[i], 4 + i * cw + 2, 0);
    dk_bk[i] = small_label(dk_big, &ms_font_11, C_MUTED, BK[i], iw);
    lv_obj_set_style_text_align(dk_bk[i], LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(dk_bk[i], 4 + i * cw + 2, lh(&ms_font_22c));
  }
  int y = lh(&ms_font_22c) + lh(&ms_font_11) + 2;
  dk_tw = small_label(dk_big, &ms_font_11, C_TEXT, "", W - 16);
  lv_obj_set_style_text_align(dk_tw, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_pos(dk_tw, 8, y);
  y += lh(&ms_font_11) + 4;
  int bw = (W - 8 - 2 * 6) / 3;
  static const char* BT[3] = { LV_SYMBOL_PAUSE " Pause", LV_SYMBOL_UPLOAD " Ping", LV_SYMBOL_STOP " Stop" };
  for (int i = 0; i < 3; i++) {
    dk_b[i] = button(dk_big, bw, 26, C_SURF_HI, i == 2 ? C_DANGER : C_TEXT, BT[i], ICB[i], nullptr);
    dk_bl[i] = lv_obj_get_child(dk_b[i], 0);
    if (i == 2) tint_stop(dk_b[i]);
    lv_obj_set_pos(dk_b[i], 4 + i * (bw + 6), y);
  }
  dk_start_e = button(dk_big, W - 8, 26, C_GOOD, C_BG, LV_SYMBOL_PLAY " Start drive", start_cb, nullptr);
  lv_obj_set_style_text_font(lv_obj_get_child(dk_start_e, 0), &ms_font_15b, 0);
  lv_obj_set_pos(dk_start_e, 4, y);

  // the place nearest the map centre: the only chip on the map (top left)
  l_place = nullptr;
  if (host) {
    l_place = label(host, &ms_font_11, C_TEXT, "");
    lv_obj_set_style_bg_color(l_place, C(C_SURF), 0); lv_obj_set_style_bg_opa(l_place, LV_OPA_80, 0);
    lv_obj_set_style_pad_hor(l_place, 6, 0); lv_obj_set_style_pad_ver(l_place, 2, 0); lv_obj_set_style_radius(l_place, 9, 0);
    lv_label_set_long_mode(l_place, LV_LABEL_LONG_DOT);
    lv_obj_set_pos(l_place, 6, 6);
    lv_obj_add_flag(l_place, LV_OBJ_FLAG_HIDDEN);
  }
  lv_obj_move_foreground(dk);
  dk_apply();
}

// the collapsed row: value + key pairs from the left, keys dropped (last first) when they do not all fit
static void dk_row_layout(int avail) {
  int wv[3], wk[3];
  const lv_font_t* vf = &ms_font_15b;
  auto measure = [&]() { for (int i = 0; i < 3; i++) { lv_point_t s; lv_text_get_size(&s, lv_label_get_text(dk_v[i]), vf, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE); wv[i] = s.x; } };
  measure();
  for (int i = 0; i < 3; i++) {
    lv_point_t s;
    lv_text_get_size(&s, lv_label_get_text(dk_k[i]), &ms_font_11, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE); wk[i] = s.x;
  }
  bool key[3] = { true, true, true };
  auto total = [&]() { int t = 0; for (int i = 0; i < 3; i++) t += wv[i] + (key[i] && wk[i] ? 3 + wk[i] : 0) + (i ? 10 : 0); return t; };
  for (int d = 2; d >= 0 && total() > avail; d--) key[d] = false;
  if (total() > avail) { vf = &ms_font_13; measure(); }   // large letters, upright: three wide values
  int x = 8, by = (28 - lh(vf)) / 2;
  for (int i = 0; i < 3; i++) {
    int w = wv[i]; if (x + w > avail + 8) w = avail + 8 - x; if (w < 8) w = 8;
    lv_obj_set_style_text_font(dk_v[i], vf, 0); lv_obj_set_size(dk_v[i], w, lh(vf)); lv_label_set_long_mode(dk_v[i], LV_LABEL_LONG_CLIP);   // not DOT: it writes "..." into the text, and the next, wider value is measured from that
    lv_obj_set_pos(dk_v[i], x, by);
    x += w + 3;
    if (key[i] && wk[i]) { lv_obj_remove_flag(dk_k[i], LV_OBJ_FLAG_HIDDEN); lv_obj_set_pos(dk_k[i], x, by + lh(vf) - lh(&ms_font_11) - 1); x += wk[i]; }
    else lv_obj_add_flag(dk_k[i], LV_OBJ_FLAG_HIDDEN);
    x += 7;
  }
}

static uint32_t pct_color(int p) { return p >= 50 ? C_GOOD : p > 0 ? C_BEACON : C_DANGER; }

static void live_tick() {
  if (!dk) return;
  MSDrive::State stt = MSDrive::state();
  bool on = stt != MSDrive::IDLE, pz = MSDrive::paused();
  MSDrive::Live lv; MSDrive::live(lv);
  MSDrive::Stats st; MSDrive::stats(st);
  char hv[16], sv[16], nv[16], nk[16], rv[8];
  // heard %
  uint32_t hc = C_MUTED;
  if (st.pings) { snprintf(hv, sizeof(hv), "%u%%", st.heard_pct); hc = pct_color(st.heard_pct); } else snprintf(hv, sizeof(hv), "—");
  // last ping: the best SNR of its repeats, how many repeaters
  MSDrive::LastEcho le[12]; bool listening = false;
  int ne = MSDrive::lastPing(le, 12, &listening);
  int best = -1;
  for (int i = 0; i < ne; i++) if (best < 0 || le[i].snr4 > le[best].snr4) best = i;
  uint32_t sc = C_MUTED;
  if (ne < 0) snprintf(sv, sizeof(sv), "—");
  else if (ne == 0) { snprintf(sv, sizeof(sv), "%s", listening ? "..." : "none"); sc = listening ? C_ACCENT : C_DANGER; }
  else { snprintf(sv, sizeof(sv), "%+.1f", le[best].snr4 / 4.0f); sc = C_ACCENT; }
  if (ne > 0 || ne == 0) snprintf(rv, sizeof(rv), "%d", ne > 0 ? ne : 0); else snprintf(rv, sizeof(rv), "—");
  // next
  uint32_t nc = C_TEXT;
  nk[0] = 0;
  if (!on) { snprintf(nv, sizeof(nv), "—"); nc = C_MUTED; }
  else if (pz) { snprintf(nv, sizeof(nv), "paused"); nc = C_BEACON; }
  else if (stt == MSDrive::PAUSED) { snprintf(nv, sizeof(nv), "app"); nc = C_BEACON; }
  else if (lv.in_home) { snprintf(nv, sizeof(nv), "home"); nc = C_BEACON; }
  else if (!lv.gps_fix || lv.fix_old) { snprintf(nv, sizeof(nv), "GPS"); nc = C_BEACON; }
  else if (lv.listening) { snprintf(nv, sizeof(nv), "now"); nc = C_ACCENT; }
  else if (lv.next_in_s >= 0) { snprintf(nv, sizeof(nv), "%d s", lv.next_in_s); snprintf(nk, sizeof(nk), "next"); }
  else if (lv.metres_to_go > 0) { fmt_dist_m(nv, sizeof(nv), lv.metres_to_go); snprintf(nk, sizeof(nk), "to go"); }
  else snprintf(nv, sizeof(nv), "—");
  if (!on) { hc = sc = C_MUTED; }   // not driving: the last drive's figures greyed

  // pause / play icon
  lbl_set(dk_ibl[0], pz ? MSI_PLAY : MSI_PAUSE);
  lbl_set(dk_bl[0], pz ? LV_SYMBOL_PLAY " Resume" : LV_SYMBOL_PAUSE " Pause");
  lbl_color(dk_ibl[0], pz ? C_GOOD : C_TEXT); lbl_color(dk_bl[0], pz ? C_GOOD : C_TEXT);

  // collapsed
  if (on) {
    lv_obj_add_flag(dk_start_c, LV_OBJ_FLAG_HIDDEN); lv_obj_add_flag(dk_last, LV_OBJ_FLAG_HIDDEN);
    for (int i = 0; i < 3; i++) { lv_obj_remove_flag(dk_ib[i], LV_OBJ_FLAG_HIDDEN); lv_obj_remove_flag(dk_v[i], LV_OBJ_FLAG_HIDDEN); }
    bool ch = lbl_set(dk_v[0], hv) | lbl_set(dk_k[0], "heard") | lbl_set(dk_v[1], sv) | lbl_set(dk_k[1], "last") | lbl_set(dk_v[2], nv) | lbl_set(dk_k[2], nk);
    lbl_color(dk_v[0], hc); lbl_color(dk_v[1], sc); lbl_color(dk_v[2], nc);
    static int laid_w = -1;
    int avail = lv_obj_get_x(dk_ib[0]) - 8 - 6;
    if (ch || laid_w != avail) { laid_w = avail; dk_row_layout(avail); }
  } else {
    lv_obj_remove_flag(dk_start_c, LV_OBJ_FLAG_HIDDEN); lv_obj_remove_flag(dk_last, LV_OBJ_FLAG_HIDDEN);
    for (int i = 0; i < 3; i++) { lv_obj_add_flag(dk_ib[i], LV_OBJ_FLAG_HIDDEN); lv_obj_add_flag(dk_v[i], LV_OBJ_FLAG_HIDDEN); lv_obj_add_flag(dk_k[i], LV_OBJ_FLAG_HIDDEN); }
    char t[48];
    if (MSDrive::driveId() && st.pings) snprintf(t, sizeof(t), "Last: %u%% heard", st.heard_pct);
    else if (!lv.gps_fix) snprintf(t, sizeof(t), "Needs a GPS fix to drive");
    else snprintf(t, sizeof(t), "No drive yet");
    lbl_set(dk_last, t);
  }

  // expanded
  lbl_set(dk_bv[0], hv); lbl_color(dk_bv[0], hc);
  lbl_set(dk_bv[1], sv); lbl_color(dk_bv[1], sc);
  lbl_set(dk_bv[2], nv); lbl_color(dk_bv[2], nc);
  lbl_set(dk_bk[2], nk[0] ? nk : "next");
  lbl_set(dk_bv[3], rv); lbl_color(dk_bv[3], on && ne > 0 ? C_AREA_RADIO : C_MUTED);
  lbl_set(dk_bk[3], listening ? "hearing" : "repeaters");
  for (int i = 0; i < 4; i++) {   // one size down when a value would not fit ("paused")
    lv_point_t s; lv_text_get_size(&s, lv_label_get_text(dk_bv[i]), &ms_font_22c, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    const lv_font_t* f = &ms_font_22c;
    if (s.x > lv_obj_get_width(dk_bv[i])) {   // two sizes down in Large text upright ("100%")
      lv_text_get_size(&s, lv_label_get_text(dk_bv[i]), &ms_font_15b, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
      f = s.x <= lv_obj_get_width(dk_bv[i]) ? &ms_font_15b : &ms_font_13;
    }
    if (lv_obj_get_style_text_font(dk_bv[i], 0) != f) {
      lv_obj_set_style_text_font(dk_bv[i], f, 0);
      lv_obj_set_y(dk_bv[i], f == &ms_font_22c ? 0 : (lh(&ms_font_22c) - lh(f)) / 2);
    }
  }
  char tw[96] = "";
  if (lv.tw_state == 1) {
    const char* nm = rpt_name(lv.tw_hex);
    char hx[9]; snprintf(hx, sizeof(hx), "%.8s", lv.tw_hex);
    snprintf(tw, sizeof(tw), "%s hears you · two-way %.1f / %.1f", nm ? nm : hx, lv.tw_in4 / 4.0f, lv.tw_out4 / 4.0f);
  }
  lbl_set(dk_tw, tw); lbl_color(dk_tw, on ? C_TEXT : C_MUTED);
  for (int i = 0; i < 3; i++) { if (on) lv_obj_remove_flag(dk_b[i], LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(dk_b[i], LV_OBJ_FLAG_HIDDEN); }
  if (on) lv_obj_add_flag(dk_start_e, LV_OBJ_FLAG_HIDDEN); else lv_obj_remove_flag(dk_start_e, LV_OBJ_FLAG_HIDDEN);

  // place chip
  if (l_place && !paths_on()) {
    char pl[48]; map_center_place(pl, sizeof(pl));
    if (pl[0]) {
      if (lbl_set(l_place, pl)) {
        lv_point_t sz; lv_text_get_size(&sz, pl, &ms_font_11, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        int maxw = lv_obj_get_width(map_host()) - 12 - 34, w = sz.x + 13;   // clear of the map buttons
        lv_obj_set_size(l_place, w < maxw ? w : maxw, lh(&ms_font_11) + 4);
      }
      // the open dock in Large text leaves a map so low that the chip would lie on the scale: no chip then
      int room = lv_obj_get_height(map_host()) - map_scale_top();
      if (room >= 6 + lh(&ms_font_11) + 4) lv_obj_remove_flag(l_place, LV_OBJ_FLAG_HIDDEN);
      else lv_obj_add_flag(l_place, LV_OBJ_FLAG_HIDDEN);
    } else lv_obj_add_flag(l_place, LV_OBJ_FLAG_HIDDEN);
  }
}

#endif

// ---- drive analysis (Drive v2 Stats and Repeaters): worked out from MSDrive's points, echo log and two-way log when the
// drive version changes (a pass over at most 4000 points and 8000 echoes: a few ms), never per frame.
enum { CK_HEARD = 0, CK_WEAK, CK_NONE, CK_PENDING };
static const int SNR_LO = -20, SNR_HI = 15;
static const int AN_MAX = 4000;
struct AnPing { float cum_m, seg_m; int32_t lat, lon; uint8_t kind; };
struct AnRun { bool ok; float m; int pings; int32_t lat, lon; };
struct Analysis {
  uint32_t ver;
  int n; float total_m;
  bool spread; int8_t worst4, q1_4, med4, q3_4, best4;
  AnRun best_run, dead_run;
  int tw_n; float tw_med_db;   // median of (our SNR of them - their SNR of us) over answered checks
  float reach_m[64]; bool reach_known[64];   // by repeater id
};
static AnPing* an_p = nullptr;
static Analysis an = { 0xFFFFFFFF };

static float dist_m(int32_t la1, int32_t lo1, int32_t la2, int32_t lo2) {   // equirectangular: fine over a ping gap or a repeater's reach
  float dy = (la2 - la1) * 0.1113195f, dx = (lo2 - lo1) * 0.1113195f * cosf((la1 + la2) * 0.5e-6f * 0.0174533f);
  return sqrtf(dx * dx + dy * dy);
}
// a repeater's position: from your contacts (key starts with its hash), else MeshSonar's repeater list of the region
static bool rpt_pos(const char* hex, int32_t& la, int32_t& lo) {
  ContactInfo c;
  if (rpt_contact(hex, c) && (c.gps_lat || c.gps_lon)) { la = c.gps_lat; lo = c.gps_lon; return true; }
  uint8_t b[3]; int n = 0;
  for (const char* p = hex; p[0] && p[1] && n < 3; p += 2) { char t[3] = { p[0], p[1], 0 }; b[n++] = (uint8_t) strtoul(t, nullptr, 16); }
  const MSMapNet::Rpt* r = MSMapNet::rpts(); int nr = MSMapNet::rptCount();
  if (!n || !r || MSMapNet::overlayBusy()) return false;
  for (int i = 0; i < nr; i++) if (memcmp(r[i].key, b, n) == 0 && (r[i].lat_e6 || r[i].lon_e6)) { la = r[i].lat_e6; lo = r[i].lon_e6; return true; }
  return false;
}
static void find_run(bool heard, AnRun& out) {
  out = { false, 0, 0, 0, 0 };
  int i = 0;
  while (i < an.n) {
    bool hit = heard ? (an_p[i].kind == CK_HEARD || an_p[i].kind == CK_WEAK) : an_p[i].kind == CK_NONE;
    if (!hit) { i++; continue; }
    int j = i; while (j + 1 < an.n && (heard ? (an_p[j + 1].kind == CK_HEARD || an_p[j + 1].kind == CK_WEAK) : an_p[j + 1].kind == CK_NONE)) j++;
    float m = an_p[j].cum_m - an_p[i].cum_m;
    if (j > i && m > 0 && m > out.m) {
      out.ok = true; out.m = m; out.pings = j - i + 1;
      float mid = an_p[i].cum_m + m / 2; int k = i; while (k < j && an_p[k].cum_m < mid) k++;
      out.lat = an_p[k].lat; out.lon = an_p[k].lon;
    }
    i = j + 1;
  }
}
static void analyse() {
  uint32_t v = MSDrive::version() ^ (MSMapNet::overlayVersion() << 20);
  if (v == an.ver) return;
  if (!an_p) { an_p = (AnPing*) heap_caps_calloc(AN_MAX, sizeof(AnPing), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); if (!an_p) return; }
  an.ver = v; an.n = 0; an.total_m = 0;
  int np = MSDrive::pointCount();
  MSDrive::Point pt, prev; bool have = false; float cum = 0, last_ping_cum = 0;
  for (int i = 0; i < np && an.n < AN_MAX; i++) {
    if (!MSDrive::point(i, pt)) continue;
    if (have && !pt.brk && (pt.lat_e6 || pt.lon_e6) && (prev.lat_e6 || prev.lon_e6)) cum += dist_m(prev.lat_e6, prev.lon_e6, pt.lat_e6, pt.lon_e6);
    if (pt.lat_e6 || pt.lon_e6) { prev = pt; have = true; }
    if (!pt.ping) continue;
    int k = pt.heard == 2 ? CK_PENDING : pt.heard == 1 ? (drive_snr_weak(pt.best_snr4) ? CK_WEAK : CK_HEARD) : CK_NONE;
    an_p[an.n++] = { cum, an.n ? cum - last_ping_cum : 0, pt.lat_e6, pt.lon_e6, (uint8_t)k };
    last_ping_cum = cum;
  }
  an.total_m = an.n ? an_p[an.n - 1].cum_m - an_p[0].cum_m : 0;
  // signal spread: every echo SNR of the drive
  MS_BIG(uint16_t, cnt, [256]); memset(cnt, 0, sizeof(cnt));
  int ne = MSDrive::echoCount(), tot = 0;
  for (int i = 0; i < 64; i++) { an.reach_m[i] = 0; an.reach_known[i] = false; }
  int32_t rla[64], rlo[64]; int8_t rpos[64];   // -1 unknown, 0 not looked up, 1 known
  memset(rpos, 0, sizeof(rpos));
  for (int i = 0; i < ne; i++) {
    MSDrive::EchoEntry e; if (!MSDrive::echoAt(i, e)) break;
    cnt[(uint8_t)(e.snr4 + 128)]++; tot++;
    if (e.rep >= 64 || e.point < 0) continue;
    if (rpos[e.rep] == 0) { MSDrive::Repeater r; rpos[e.rep] = MSDrive::repeaterById(e.rep, r) && rpt_pos(r.hex, rla[e.rep], rlo[e.rep]) ? 1 : -1; }
    if (rpos[e.rep] < 0 || !MSDrive::point(e.point, pt) || (!pt.lat_e6 && !pt.lon_e6)) continue;
    float d = dist_m(pt.lat_e6, pt.lon_e6, rla[e.rep], rlo[e.rep]);
    an.reach_known[e.rep] = true;
    if (d > an.reach_m[e.rep]) an.reach_m[e.rep] = d;
  }
  an.spread = tot > 0;
  if (tot) {
    int want[5] = { 0, tot / 4, tot / 2, (3 * tot) / 4, tot - 1 }; int8_t* out[5] = { &an.worst4, &an.q1_4, &an.med4, &an.q3_4, &an.best4 };
    int acc = 0, w = 0;
    for (int v2 = 0; v2 < 256 && w < 5; v2++) { acc += cnt[v2]; while (w < 5 && acc > want[w]) { *out[w] = (int8_t)(v2 - 128); w++; } }
  }
  find_run(true, an.best_run); find_run(false, an.dead_run);
  // two-way: median of in - out
  an.tw_n = MSDrive::twoWayCount();
  if (an.tw_n) {
    MS_BIG(uint16_t, dc, [512]); memset(dc, 0, sizeof(dc));
    for (int i = 0; i < an.tw_n; i++) { MSDrive::TwoWay t; if (MSDrive::twoWayAt(i, t)) dc[t.in4 - t.out4 + 256]++; }
    int acc = 0;
    for (int d = 0; d < 512; d++) { acc += dc[d]; if (acc > an.tw_n / 2) { an.tw_med_db = (d - 256) / 4.0f; break; } }
  }
}
static int snr_x(int8_t snr4, int w) {   // x on the -20..+15 dB scale
  float db = snr4 / 4.0f; if (db < SNR_LO) db = SNR_LO; if (db > SNR_HI) db = SNR_HI;
  return (int)((db - SNR_LO) * (w - 1) / (SNR_HI - SNR_LO));
}
static uint32_t snr3_color(int8_t snr4) {   // green clear, amber weak (within 5 dB of the floor), red under the floor
  int sf = MSDrive::radioSf(); if (sf < 7 || sf > 12) sf = 8;
  float floor_db = -7.5f - 2.5f * (sf - 7);
  return snr4 / 4.0f < floor_db ? C_DANGER : drive_snr_weak(snr4) ? C_BEACON : C_GOOD;
}
static void near_town(char* o, size_t n, int32_t la, int32_t lo) {
  o[0] = 0;
  const char* nm; const char* stt; float km;
  if ((la || lo) && MSPlaces::nearest(la / 1e6, lo / 1e6, &nm, &stt, &km) && nm && km < 25) snprintf(o, n, " near %s", nm);
}

// ---- Stats
static lv_obj_t *sp_bar, *sp_cap, *rt_bar, *rt_cap, *in_box, *in_l[4];
static void spread_draw_cb(lv_event_t* e) {
  if (!an.spread) return;
  lv_layer_t* layer = lv_event_get_layer(e);
  lv_area_t oa; lv_obj_get_coords(sp_bar, &oa);
  int w = lv_area_get_width(&oa) - 8, x0 = oa.x1 + 4, ym = (oa.y1 + oa.y2) / 2;
  lv_draw_rect_dsc_t d; lv_draw_rect_dsc_init(&d); d.bg_opa = LV_OPA_COVER; d.radius = 3;
  lv_area_t a = { x0 + snr_x(an.worst4, w), ym - 3, x0 + snr_x(an.best4, w), ym + 3 };
  d.bg_color = C(C_MUTED); d.bg_opa = LV_OPA_60; lv_draw_rect(layer, &d, &a);
  a = { x0 + snr_x(an.q1_4, w), ym - 6, x0 + snr_x(an.q3_4, w), ym + 6 };
  if (a.x2 < a.x1 + 1) a.x2 = a.x1 + 1;
  d.bg_color = C(C_ACCENT); d.bg_opa = LV_OPA_COVER; lv_draw_rect(layer, &d, &a);
  int mx = x0 + snr_x(an.med4, w);
  a = { mx - 1, ym - 9, mx, ym + 9 }; d.radius = 0; d.bg_color = C(0xFFFFFF); lv_draw_rect(layer, &d, &a);
  // 0 dB mark under the bar
  int zx = x0 + (int)((0 - SNR_LO) * (w - 1) / (SNR_HI - SNR_LO));
  a = { zx, oa.y2 - 3, zx, oa.y2 - 1 }; d.bg_color = C(C_OUTLINE_V); lv_draw_rect(layer, &d, &a);
}
static void route_draw_cb(lv_event_t* e) {
  lv_layer_t* layer = lv_event_get_layer(e);
  lv_area_t oa; lv_obj_get_coords(rt_bar, &oa);
  int w = lv_area_get_width(&oa) - 4, x0 = oa.x1 + 2;
  if (!an.n || !an_p) return;
  lv_draw_rect_dsc_t d; lv_draw_rect_dsc_init(&d); d.bg_opa = LV_OPA_COVER;
  // segments by distance driven since the previous ping (equal widths when nothing was driven); runs of one colour
  // are merged and a pixel is never drawn twice, so at most w rectangles
  float total = 0; for (int i = 1; i < an.n; i++) total += an_p[i].seg_m;
  bool by_dist = total > 1;
  if (!by_dist) total = an.n;
  float acc = 0; int run_k = -1, run_x = 0;
  for (int i = 0; i <= an.n; i++) {
    int xs = w, k = -2;
    if (i < an.n) { xs = (int)(acc * w / total); acc += by_dist ? (i ? an_p[i].seg_m : 0) : 1; k = an_p[i].kind; }
    if (k == run_k) continue;
    if (run_k >= 0 && xs > run_x) {
      d.bg_color = C(run_k == CK_HEARD ? C_GOOD : run_k == CK_WEAK ? C_BEACON : run_k == CK_NONE ? C_DANGER : C_MUTED);
      lv_area_t a = { x0 + run_x, oa.y1 + 2, x0 + xs - 1, oa.y2 - 2 }; lv_draw_rect(layer, &d, &a);
    }
    run_k = k; run_x = xs;
  }
}

static void stats_build(lv_obj_t* pn) {
  bool por = portrait();
  lv_obj_t* l = scroll_list(pn, SW, d_ch);
  lv_obj_set_pos(l, 0, 0);
  lv_obj_set_style_pad_bottom(l, 6, 0);
  lv_obj_t* g = box(l, SW, LV_SIZE_CONTENT, NONE);
  lv_obj_set_style_pad_all(g, 4, 0);
  flex(g, LV_FLEX_FLOW_ROW_WRAP, 4, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  lv_obj_remove_flag(g, LV_OBJ_FLAG_CLICKABLE); lv_obj_add_flag(g, LV_OBJ_FLAG_EVENT_BUBBLE);
  int cols = 2;   // 2 across in both orientations: 4 beside the rail cut the titles
  int cw = (SW - 8 - (cols - 1) * 4) / cols;
  static const char* T4[4] = { "HEARD", "DISTANCE", "REPEATERS", "NEW CELLS" };
  static const uint32_t* C4[4] = { &C_AREA_DRIVE, &C_AREA_SONAR, &C_AREA_RADIO, &C_AREA_SONAR };
  for (int i = 0; i < 4; i++) fig_card(g, cw, fig_h(), T4[i], *C4[i], &sc_val[i], &sc_sub[i]);
  int w = SW - 8, l11 = lh(&ms_font_11);
  // signal spread
  lv_obj_t* k = dash_card(l, w, dash_top() + 22 + l11 + 6, MSI_CHART, "SNR RANGE (dB)", C_AREA_SONAR);
  lv_obj_set_style_margin_left(k, 4, 0); lv_obj_remove_flag(k, LV_OBJ_FLAG_CLICKABLE); lv_obj_add_flag(k, LV_OBJ_FLAG_EVENT_BUBBLE);
  sp_bar = box(k, w - 16, 22, NONE); lv_obj_set_pos(sp_bar, 6, dash_top());
  lv_obj_remove_flag(sp_bar, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(sp_bar, spread_draw_cb, LV_EVENT_DRAW_MAIN_END, nullptr);
  sp_cap = label(k, &ms_font_11, C_MUTED, ""); lv_obj_set_size(sp_cap, w - 16, l11); lv_label_set_long_mode(sp_cap, LV_LABEL_LONG_DOT);
  lv_obj_set_pos(sp_cap, 6, dash_top() + 22 + 2);
  // heard along the route
  k = dash_card(l, w, dash_top() + 14 + l11 + 6, MSI_TRACE, "HEARD ALONG THE ROUTE", C_AREA_DRIVE);
  lv_obj_set_style_margin_left(k, 4, 0); lv_obj_set_style_margin_top(k, 4, 0); lv_obj_remove_flag(k, LV_OBJ_FLAG_CLICKABLE); lv_obj_add_flag(k, LV_OBJ_FLAG_EVENT_BUBBLE);
  rt_bar = box(k, w - 16, 14, C_SURF_HI, 3); lv_obj_set_pos(rt_bar, 6, dash_top());
  lv_obj_remove_flag(rt_bar, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(rt_bar, route_draw_cb, LV_EVENT_DRAW_MAIN_END, nullptr);
  rt_cap = label(k, &ms_font_11, C_MUTED, ""); lv_obj_set_size(rt_cap, w - 16, l11); lv_label_set_long_mode(rt_cap, LV_LABEL_LONG_DOT);
  lv_obj_set_pos(rt_cap, 6, dash_top() + 14 + 3);
  // insights
  in_box = box(l, w, LV_SIZE_CONTENT, C_SURF, 6);
  lv_obj_set_style_margin_left(in_box, 4, 0); lv_obj_set_style_margin_top(in_box, 4, 0);
  lv_obj_set_style_border_side(in_box, LV_BORDER_SIDE_LEFT, 0); lv_obj_set_style_border_width(in_box, 3, 0);
  lv_obj_set_style_border_color(in_box, C(C_AREA_SONAR), 0);
  lv_obj_set_style_pad_all(in_box, 6, 0); lv_obj_set_style_pad_left(in_box, 9, 0);
  flex(in_box, LV_FLEX_FLOW_COLUMN, 3, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  lv_obj_remove_flag(in_box, LV_OBJ_FLAG_CLICKABLE); lv_obj_remove_flag(in_box, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_t* it = label(in_box, &ms_font_11, C_AREA_SONAR, "DETAILS");
  (void)it;
  for (int i = 0; i < 4; i++) {
    in_l[i] = label(in_box, &ms_font_11, C_TEXT, "");
    lv_obj_set_width(in_l[i], w - 18); lv_label_set_long_mode(in_l[i], LV_LABEL_LONG_WRAP);
  }
  s_ver = 0xFFFFFFFF;
}

// NEW CELLS: distinct coverage cells this drive pinged where MeshSonar's overlay shows no coverage (no cell, or a cell
// heard on under half its pings). Pings outside every overlay cell are grouped on an equal-area square grid (an H3 cell
// of that resolution has the area of a square 1.612 edges wide). Worked out incrementally; a ping still waiting for its
// repeats is not counted until it is settled. heard = the cell had at least one heard ping (coverage this drive added).
static uint32_t nc_drive = 0, nc_ovv = 0; static int nc_done = 0; static int nc_n = 0, nc_cov = 0, nc_heard = 0, nc_covered_cells = 0;
static uint32_t* nc_keys = nullptr; static uint8_t* nc_h = nullptr; static const int NC_MAX = 1024;
static bool new_cells(int& out_new) {
  int nc = MSMapNet::cellCount();
  if (nc <= 0 || !MSMapNet::cells() || MSMapNet::overlayBusy()) return false;
  if (!nc_keys) { nc_keys = (uint32_t*) heap_caps_calloc(NC_MAX, 4, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); nc_h = (uint8_t*) heap_caps_calloc(NC_MAX, 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); if (!nc_keys || !nc_h) return false; }
  const MSDriveExport::CovCell* cc = reinterpret_cast<const MSDriveExport::CovCell*>(MSMapNet::cells());
  if (nc_drive != MSDrive::driveId() || nc_ovv != MSMapNet::overlayVersion() || nc_done > MSDrive::pointCount()) {
    nc_drive = MSDrive::driveId(); nc_ovv = MSMapNet::overlayVersion(); nc_done = 0; nc_n = 0; nc_cov = 0; nc_heard = 0;
    nc_covered_cells = 0; for (int i = 0; i < nc; i++) if (MSDriveExport::cellCovered(cc[i])) nc_covered_cells++;
  }
  int res = MSMapNet::cellRes();
  double edge = MSDriveExport::h3EdgeKm(res) * 1.612 / 111.0;   // degrees of latitude per equal-area square
  if (edge <= 0) edge = 0.01;
  int n = MSDrive::pointCount();
  MSDrive::Point pt;
  for (; nc_done < n; nc_done++) {
    if (!MSDrive::point(nc_done, pt)) continue;
    if (!pt.ping) continue;
    if (pt.heard == 2) break;   // still listening: settle it next time
    double la = pt.lat_e6 / 1e6, lo = pt.lon_e6 / 1e6;
    int k = MSDriveExport::cellAt(cc, nc, res, la, lo);
    if (k >= 0 && MSDriveExport::cellCovered(cc[k])) { nc_cov++; continue; }
    double lon_edge = edge / cos(la * M_PI / 180.0);
    uint32_t key = k >= 0 ? (uint32_t)k : 0x80000000u | (((uint32_t)(int32_t)floor(la / edge) & 0x7FFF) << 16) | ((uint32_t)(int32_t)floor(lo / lon_edge) & 0xFFFF);
    int f = -1;
    for (int i = 0; i < nc_n; i++) if (nc_keys[i] == key) { f = i; break; }
    if (f < 0 && nc_n < NC_MAX) { f = nc_n++; nc_keys[f] = key; nc_h[f] = 0; }
    if (f >= 0 && pt.heard == 1 && !nc_h[f]) { nc_h[f] = 1; nc_heard++; }
  }
  out_new = nc_n;
  return true;
}

static void stats_tick() {
  MSDrive::Stats st; MSDrive::stats(st);
  bool on = MSDrive::state() != MSDrive::IDLE;
  char a[48], b[64];
  if (st.pings) { snprintf(a, sizeof(a), "%u%%", st.heard_pct); snprintf(b, sizeof(b), "%u of %u", (unsigned)st.heard, (unsigned)st.pings);
                  set_fig(sc_val[0], sc_sub[0], a, pct_color(st.heard_pct), b); }
  else set_fig(sc_val[0], sc_sub[0], "—", C_MUTED, on ? "no pings yet" : "no drive yet");
  fmt_mi(a, sizeof(a), st.distance_m);
  if (st.duration_s >= 60 && st.distance_m > 0) { char sp[16]; MSUnits::speed(sp, sizeof(sp), st.distance_m / (double)st.duration_s); snprintf(b, sizeof(b), "%s avg", sp); }
  else snprintf(b, sizeof(b), "%s", st.duration_s < 60 ? "just started" : "not moved");
  set_fig(sc_val[1], sc_sub[1], MSDrive::startedAt() ? a : "—", C_TEXT, MSDrive::startedAt() ? b : "no drive yet");
  int nr = MSDrive::repeaterCount(), nnew = 0;
  for (int i = 0; i < nr; i++) { MSDrive::Repeater rp; if (MSDrive::repeaterAt(i, rp) && !rpt_name(rp.hex)) nnew++; }
  snprintf(a, sizeof(a), "%d", st.repeaters); snprintf(b, sizeof(b), "%d new", nnew);
  set_fig(sc_val[2], sc_sub[2], nr ? a : "—", nr ? C_TEXT : C_MUTED, nr ? b : "none yet");
  int nc;
  if (new_cells(nc)) {
    snprintf(a, sizeof(a), "%d", nc);
    if (nc_covered_cells > 0 && nc_heard > 0) {
      float pct = nc_heard * 100.0f / nc_covered_cells;
      snprintf(b, sizeof(b), pct < 10 ? "+%.1f%% area" : "+%.0f%% area", pct);
    } else snprintf(b, sizeof(b), "%s", nc ? "not on the map" : "all covered");
    set_fig(sc_val[3], sc_sub[3], a, nc ? C_ACCENT : C_TEXT, b);
  } else set_fig(sc_val[3], sc_sub[3], "—", C_MUTED, MSMapNet::overlayBusy() ? "loading" : "no data");
  if (MSDrive::version() == s_ver) return;
  s_ver = MSDrive::version();
  analyse();
  if (an.spread) {
    char w[8], m[8], bs[8];
    snprintf(w, sizeof(w), "%.4g", an.worst4 / 4.0f); snprintf(m, sizeof(m), "%.4g", an.med4 / 4.0f); snprintf(bs, sizeof(bs), "%+.4g", an.best4 / 4.0f);
    char c[96]; snprintf(c, sizeof(c), "worst %s · median %s · best %s", w, m, bs);
    if (!lbl_fits(sp_cap, &ms_font_11, c)) snprintf(c, sizeof(c), "%s to %s · median %s", w, bs, m);   // Large text
    lbl_set(sp_cap, c);
  } else lbl_set(sp_cap, "— no repeats heard yet");
  lv_obj_invalidate(sp_bar);
  if (an.n) {
    char c[48]; snprintf(c, sizeof(c), "%d pings, start to end", an.n);
    lbl_set(rt_cap, c);
  } else lbl_set(rt_cap, "— no pings yet");
  lv_obj_invalidate(rt_bar);
  // insights: only the ones with data
  int k = 0; char t[128], tw[40], mi[16];
  if (an.best_run.ok && an.best_run.m >= 100) {
    fmt_mi(mi, sizeof(mi), (uint32_t)an.best_run.m); near_town(tw, sizeof(tw), an.best_run.lat, an.best_run.lon);
    snprintf(t, sizeof(t), "Longest stretch heard: %s, %d pings%s", mi, an.best_run.pings, tw); lbl_set(in_l[k++], t);
  }
  if (an.dead_run.ok && an.dead_run.m >= 100) {
    fmt_mi(mi, sizeof(mi), (uint32_t)an.dead_run.m); near_town(tw, sizeof(tw), an.dead_run.lat, an.dead_run.lon);
    snprintf(t, sizeof(t), "Longest stretch not heard: %s, %d pings%s", mi, an.dead_run.pings, tw); lbl_set(in_l[k++], t);
  }
  MSDrive::Repeater top;
  if (st.pings >= 3 && MSDrive::repeaterAt(0, top)) {
    const char* nm = rpt_name(top.hex);
    snprintf(t, sizeof(t), "Most used: %s, %u%% of your pings", nm ? nm : top.hex, (unsigned)((top.count * 100 + st.pings / 2) / st.pings)); lbl_set(in_l[k++], t);
  }
  if (st.tw_answered || (st.tw_asked_known && st.tw_asked)) {
    int o = st.tw_asked_known ? snprintf(t, sizeof(t), "Two-way: %u of %u answered", (unsigned)st.tw_answered, (unsigned)st.tw_asked)
                              : snprintf(t, sizeof(t), "Two-way: %u answered", (unsigned)st.tw_answered);
    if (an.tw_n) {
      float d = an.tw_med_db;
      if (d > 0.05f) snprintf(t + o, sizeof(t) - o, "; they hear you %.1f dB worse", d);
      else if (d < -0.05f) snprintf(t + o, sizeof(t) - o, "; they hear you %.1f dB better", -d);
      else snprintf(t + o, sizeof(t) - o, "; they hear you as well as you hear them");
    }
    lbl_set(in_l[k++], t);
  }
  for (int i = 0; i < 4; i++) { if (i < k) lv_obj_remove_flag(in_l[i], LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(in_l[i], LV_OBJ_FLAG_HIDDEN); }
  if (k) lv_obj_remove_flag(in_box, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(in_box, LV_OBJ_FLAG_HIDDEN);
}

// ---- Repeaters
static char rs_hex[7];
static lv_obj_t* rs_sheet = nullptr;
static void rs_close() { if (rs_sheet) { lv_obj_delete_async(rs_sheet); rs_sheet = nullptr; } }
static void rs_btn_cb(lv_event_t* e) {
  int id = (int)(intptr_t) lv_event_get_user_data(e);
  ContactInfo c; bool have = rpt_contact(rs_hex, c);
  rs_close();
  if (id == 0) return;
  if (!have) { toast("Repeater", "Not in your contacts: no key or position for it", -1); return; }
  if (id == 1) trace_contact(c.id.pub_key);
  else if (id == 2) open_contact(c.id.pub_key);
  else if (id == 3) {
    if (c.gps_lat == 0 && c.gps_lon == 0) { toast("Repeater", "It has not shared a position", -1); return; }
    tab_show(TAB_LIVE);
    map_show_node(c.id.pub_key);
  }
}
static void rpt_row_cb(lv_event_t* e) {
  const char* hex = (const char*) lv_event_get_user_data(e);
  snprintf(rs_hex, sizeof(rs_hex), "%s", hex);
  rs_close();
  ContactInfo c; bool have = rpt_contact(rs_hex, c);
  int w = DW - 24, h = 120;
  rs_sheet = card(lv_layer_top(), w, h);
  lv_obj_set_style_bg_color(rs_sheet, C(C_SURF_HI), 0);
  lv_obj_set_style_pad_all(rs_sheet, 0, 0);
  lv_obj_align(rs_sheet, LV_ALIGN_CENTER, 0, 0);
  lv_obj_add_flag(rs_sheet, LV_OBJ_FLAG_CLICKABLE);
  char t[48]; snprintf(t, sizeof(t), "%s", have ? c.name : hex);
  lv_obj_t* tl = label(rs_sheet, &ms_font_15b, C_TEXT, t);
  lv_obj_set_width(tl, w - 60); lv_label_set_long_mode(tl, LV_LABEL_LONG_DOT); lv_obj_set_pos(tl, 10, 8);
  lv_obj_t* sl = label(rs_sheet, &ms_font_11, C_MUTED, have ? "Repeater in your contacts" : "Not in your contacts: trace and node page need its key");
  lv_obj_set_width(sl, w - 20); lv_label_set_long_mode(sl, LV_LABEL_LONG_DOT); lv_obj_set_pos(sl, 10, 8 + lh(&ms_font_15b));
  lv_obj_t* x = button(rs_sheet, KEYSZ(34, 28), KEYSZ(30, 24), C_SURF, C_TEXT, LV_SYMBOL_CLOSE, rs_btn_cb, (void*)0);
  lv_obj_align(x, LV_ALIGN_TOP_RIGHT, -4, 4);
  int bw = (w - 20 - 12) / 3;
  static const char* L[3] = { "Trace", "Open node", "Show on map" };
  for (int i = 0; i < 3; i++) {
    lv_obj_t* b = button(rs_sheet, bw, KEYSZ(34, 25), i == 0 ? C_ACCENT : C_SURF, i == 0 ? C_ON_ACCENT : C_TEXT, L[i], rs_btn_cb, (void*)(intptr_t)(i + 1));
    lv_obj_align(b, LV_ALIGN_BOTTOM_LEFT, 10 + i * (bw + 6), -8);
    if (!have || (i == 2 && c.gps_lat == 0 && c.gps_lon == 0)) lv_obj_set_style_opa(b, LV_OPA_40, 0);
  }
}
static char r_hexes[40][7];
static lv_obj_t* range_bar(lv_obj_t* parent, int w, const MSDrive::Repeater& rp) {   // worst -> best on -20..+15 dB
  lv_obj_t* t = box(parent, w, 6, C_SURF_HI, 3);
  lv_obj_remove_flag(t, LV_OBJ_FLAG_CLICKABLE);
  int x1 = snr_x(rp.worst_snr4, w), x2 = snr_x(rp.best_snr4, w);
  lv_obj_t* f = box(t, x2 - x1 + 1 < 4 ? 4 : x2 - x1 + 1, 6, snr3_color(rp.best_snr4), 3);
  lv_obj_set_pos(f, x2 - x1 + 1 < 4 ? (x1 > w - 4 ? w - 4 : x1) : x1, 0);
  lv_obj_remove_flag(f, LV_OBJ_FLAG_CLICKABLE);
  return t;
}
static void new_tag(lv_obj_t* row, int x, int y) {
  lv_obj_t* tg = label(row, &ms_font_11, C_BG, "new");
  lv_obj_set_style_bg_color(tg, C(C_ACCENT), 0); lv_obj_set_style_bg_opa(tg, LV_OPA_COVER, 0);
  lv_obj_set_style_pad_hor(tg, 4, 0); lv_obj_set_style_radius(tg, 4, 0);
  lv_obj_set_pos(tg, x, y);
}
static void rpt_fill() {
  lv_obj_clean(r_list);
  int nr = MSDrive::repeaterCount();
  if (nr <= 0) {
    lv_obj_t* e = label(r_list, &ms_font_13, C_MUTED, MSDrive::state() != MSDrive::IDLE ? "No repeater has repeated a ping yet" : TD_TXT("No repeaters yet. Start a drive first", "No repeaters: start a drive on the Live tab"));
    lv_obj_set_width(e, SW - 20); lv_label_set_long_mode(e, LV_LABEL_LONG_WRAP); lv_obj_set_style_pad_all(e, 10, 0);
    return;
  }
  analyse();
  MSDrive::Stats st; MSDrive::stats(st);
  bool por = portrait();
  int w = SW - 8;
  // record cards
  int s_i = -1, f_i = -1, new_n = 0, new_first = -1;
  MSDrive::Repeater rr[40]; int n = nr < 40 ? nr : 40;
  for (int i = 0; i < n; i++) {
    if (!MSDrive::repeaterAt(i, rr[i])) { n = i; break; }
    if (s_i < 0 || rr[i].best_snr4 > rr[s_i].best_snr4) s_i = i;
    int id = rr[i].id;
    if (id < 64 && an.reach_known[id] && (f_i < 0 || an.reach_m[id] > an.reach_m[rr[f_i].id])) f_i = i;
    if (!rpt_name(rr[i].hex)) { new_n++; if (new_first < 0) new_first = i; }
  }
  lv_obj_t* g = box(r_list, SW, LV_SIZE_CONTENT, NONE);
  lv_obj_set_style_pad_hor(g, 4, 0);
  flex(g, LV_FLEX_FLOW_ROW_WRAP, 4, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  lv_obj_remove_flag(g, LV_OBJ_FLAG_CLICKABLE); lv_obj_add_flag(g, LV_OBJ_FLAG_EVENT_BUBBLE);
  int cols = 2, cw = (SW - 8 - (cols - 1) * 4) / cols;
  lv_obj_t *v, *sb; char a[48], b[48];
  auto nm_of = [](const MSDrive::Repeater& r, char* o, size_t n2) { const char* nm = rpt_name(r.hex); snprintf(o, n2, "%s", nm ? nm : r.hex); };
  fig_card(g, cw, fig_h(&ms_font_13), "STRONGEST", C_AREA_DRIVE, &v, &sb, &ms_font_13);
  nm_of(rr[s_i], a, sizeof(a)); snprintf(b, sizeof(b), "best %+.1f dB", rr[s_i].best_snr4 / 4.0f); lbl_set(v, a); lbl_set(sb, b);
  fig_card(g, cw, fig_h(&ms_font_13), "MOST USED", C_AREA_RADIO, &v, &sb, &ms_font_13);
  nm_of(rr[0], a, sizeof(a)); snprintf(b, sizeof(b), "%u ping%s · %u%%", rr[0].count, rr[0].count == 1 ? "" : "s", st.pings ? (unsigned)((rr[0].count * 100 + st.pings / 2) / st.pings) : 0u); lbl_set(v, a); lbl_set(sb, b);
  fig_card(g, cw, fig_h(&ms_font_13), "FARTHEST", C_AREA_SONAR, &v, &sb, &ms_font_13);
  if (f_i >= 0) { nm_of(rr[f_i], a, sizeof(a)); fmt_mi(b, sizeof(b), (uint32_t)an.reach_m[rr[f_i].id]); lbl_set(v, a); lbl_set(sb, b); }
  else { lbl_set(v, "—"); lbl_color(v, C_MUTED); lbl_set(sb, "no positions known"); }
  fig_card(g, cw, fig_h(&ms_font_13), "NEW TO YOU", C_AREA_NODES, &v, &sb, &ms_font_13);
  if (new_first >= 0) { lbl_set(v, rr[new_first].hex); if (new_n > 1) snprintf(b, sizeof(b), "+%d more", new_n - 1); else snprintf(b, sizeof(b), "not in contacts"); lbl_set(sb, b); }
  else { lbl_set(v, "—"); lbl_color(v, C_MUTED); lbl_set(sb, "all in contacts"); }

  // rows, most pings first
  int l13 = lh(&ms_font_13), l11 = lh(&ms_font_11);
  int rh = por ? 4 + l13 + 4 + l11 + 5 : 4 + l13 + 4;
  if (rh < 26) rh = 26;
  for (int i = 0; i < n; i++) {
    const MSDrive::Repeater& rp = rr[i];
    snprintf(r_hexes[i], 7, "%s", rp.hex);
    const char* nm = rpt_name(rp.hex);
    lv_obj_t* row = card(r_list, w, rh);
    lv_obj_set_style_pad_all(row, 0, 0); lv_obj_set_style_margin_left(row, 4, 0);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    pressable(row);
    lv_obj_add_event_cb(row, rpt_row_cb, LV_EVENT_CLICKED, r_hexes[i]);
    int top = por ? 4 : (rh - l13) / 2;
    lv_obj_t* ic = label(row, &ms_icons_14, C_AREA_RADIO, MSI_TOWER); lv_obj_set_pos(ic, 7, top);
    // numbers: pings · share · farthest reach ("?" when its position is unknown)
    char rt[40], rc[12];
    if (rp.id < 64 && an.reach_known[rp.id]) fmt_mi(rc, sizeof(rc), (uint32_t)an.reach_m[rp.id]); else snprintf(rc, sizeof(rc), "?");
    snprintf(rt, sizeof(rt), "%u · %u%% · %s", rp.count, st.pings ? (unsigned)((rp.count * 100 + st.pings / 2) / st.pings) : 0u, rc);
    lv_point_t rs; lv_text_get_size(&rs, rt, &ms_font_11, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    lv_obj_t* r = label(row, &ms_font_11, C_MUTED, rt);
    lv_obj_set_pos(r, w - 8 - rs.x, top + (l13 - l11) / 2);
    int tagw = nm ? 0 : 30;
    lv_point_t ns; lv_text_get_size(&ns, nm ? nm : rp.hex, &ms_font_13, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    int barw = por ? 0 : (w - 28 - rs.x - 16) * 40 / 100;
    int all = w - 26 - rs.x - 14 - tagw;
    if (!por && ns.x + 2 > all - barw - 8) { barw = all - 8 - (ns.x + 2); if (barw < 24) barw = 0; }   // a long name takes its room from the bar
    int nw = all - (barw ? barw + 8 : 0);
    if (nw < 30) nw = 30;
    lv_obj_t* nl = small_label(row, &ms_font_13, C_TEXT, nm ? nm : rp.hex, nw);
    lv_obj_set_pos(nl, 26, ns.x > nw ? top + (l13 - l11) / 2 : top);
    if (ns.x > nw) lv_obj_set_style_text_font(nl, &ms_font_11, 0);   // still too long: smaller letters
    if (!nm) new_tag(row, 26 + (ns.x < nw ? ns.x : nw) + 4, top + 1);
    if (!por) {
      if (barw) lv_obj_set_pos(range_bar(row, barw, rp), w - 8 - rs.x - 8 - barw, (rh - 6) / 2);
    } else {
      int y = 4 + l13 + 4;
      char wv[8], bv[8]; snprintf(wv, sizeof(wv), "%.4g", rp.worst_snr4 / 4.0f); snprintf(bv, sizeof(bv), "%+.4g", rp.best_snr4 / 4.0f);
      lv_point_t ws, bs; lv_text_get_size(&ws, wv, &ms_font_11, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE); lv_text_get_size(&bs, bv, &ms_font_11, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
      lv_obj_t* wl = label(row, &ms_font_11, C_MUTED, wv); lv_obj_set_pos(wl, 26, y);
      lv_obj_t* bl = label(row, &ms_font_11, snr3_color(rp.best_snr4), bv); lv_obj_set_pos(bl, w - 8 - bs.x, y);
      int bw2 = w - 8 - bs.x - 6 - (26 + ws.x + 6);
      lv_obj_t* bar = range_bar(row, bw2 > 20 ? bw2 : 20, rp);
      lv_obj_set_pos(bar, 26 + ws.x + 6, y + (l11 - 6) / 2);
    }
  }
}

// ---- History
static void export_cb(lv_event_t* e) {
  const char* f = (const char*) lv_event_get_user_data(e);
  char t[120];
  if (!MSWifi::connected()) { snprintf(t, sizeof(t), "%s export: join Wi-Fi first; the radio's page /drives then has CSV, KML and GPX", f); toast("Drive", t, -1); return; }
  MSWeb::open(10);
  snprintf(t, sizeof(t), "Open http://%s/drives on this Wi-Fi for %s (code %s)", MSWifi::ip().c_str(), f, MSWeb::code());
  toast("Drive", t, -1);
}
static void hist_fill() {
  lv_obj_clean(h_list);
  int nd = MSDrive::driveCount();
  if (nd <= 0) {
    lv_obj_t* e = label(h_list, &ms_font_13, C_MUTED, "No drives on this radio yet");
    lv_obj_set_style_pad_all(e, 10, 0);
  }
  int w = SW - 8, rh = lh(&ms_font_13) + lh(&ms_font_11) + 10;
  // the upload state stands beside the date when both fit (sideways), else on a line of its own, the same in every row
  auto tx = [](const char* t, const lv_font_t* f) { return (int)lv_text_get_width(t, strlen(t), f, 0); };
  bool beside = tx(clock_24 ? "Dec 28, 20:58" : "Dec 28, 12:58 PM", &ms_font_13) + tx("888 wait for Wi-Fi", &ms_font_11) + 74 <= w;
  if (!beside) rh += lh(&ms_font_11);
  int px = 8 + tx("100%", &ms_font_15b) + 8;   // where the text starts: clear of the widest percentage
  bool wifi = MSWifi::connected();
  for (int i = 0; i < nd && i < 30; i++) {
    MSDrive::DriveInfo di; if (!MSDrive::driveAt(i, di)) break;
    lv_obj_t* row = card(h_list, w, rh);
    lv_obj_set_style_pad_all(row, 0, 0); lv_obj_set_style_margin_left(row, 4, 0);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE); lv_obj_remove_flag(row, LV_OBJ_FLAG_CLICKABLE); lv_obj_add_flag(row, LV_OBJ_FLAG_EVENT_BUBBLE);
    char when[32] = "time not set";
    if (di.start > 1700000000UL) { time_t tt = di.start; struct tm lt; localtime_r(&tt, &lt); size_t wl = strftime(when, sizeof(when), "%b ", &lt); snprintf(when + wl, sizeof(when) - wl, "%d, ", lt.tm_mday); wl = strlen(when); fmt_clock_ampm(when + wl, sizeof(when) - wl, di.start); }
    char a[48]; snprintf(a, sizeof(a), "%s%s", di.label[0] ? di.label : when, di.running ? " (now)" : "");
    char pc[8]; snprintf(pc, sizeof(pc), "%u%%", di.heard_pct);
    lv_obj_t* p = label(row, &ms_font_15b, di.pings == 0 ? C_MUTED : di.heard_pct >= 50 ? C_GOOD : di.heard_pct > 0 ? C_BEACON : C_DANGER, di.pings ? pc : "—");
    lv_obj_set_pos(p, 8, (rh - lh(&ms_font_15b)) / 2);
    lv_obj_t* t = label(row, &ms_font_13, C_TEXT, a);
    lv_obj_set_height(t, lh(&ms_font_13)); lv_label_set_long_mode(t, LV_LABEL_LONG_DOT); lv_obj_set_pos(t, px, 4);   // one line
    char mi[16]; fmt_mi(mi, sizeof(mi), di.dist_m);
    char b[80];
    if (di.id == MSDrive::driveId()) snprintf(b, sizeof(b), "%s · %u pings · %d repeaters", mi, (unsigned)di.pings, MSDrive::repeaterCount());
    else snprintf(b, sizeof(b), "%s · %u pings", mi, (unsigned)di.pings);
    lv_obj_t* s = label(row, &ms_font_11, C_MUTED, b);
    if (tx(b, &ms_font_11) > w - px - 8) { snprintf(b, sizeof(b), "%s · %u pings", mi, (unsigned)di.pings); lv_label_set_text(s, b); }
    lv_obj_set_size(s, w - px - 8, lh(&ms_font_11)); lv_label_set_long_mode(s, LV_LABEL_LONG_DOT); lv_obj_set_pos(s, px, 4 + lh(&ms_font_13));
    char u[40]; uint32_t uc;
    if (di.synced) { snprintf(u, sizeof(u), "uploaded"); uc = C_GOOD; }
    else if (di.pings == 0) { snprintf(u, sizeof(u), "nothing to send"); uc = C_MUTED; }
    else { snprintf(u, sizeof(u), wifi ? "%u to upload" : "%u wait for Wi-Fi", (unsigned)di.waiting); uc = C_BEACON; }
    lv_obj_t* ul = label(row, &ms_font_11, uc, u);
    if (beside) {
      lv_obj_align(ul, LV_ALIGN_TOP_RIGHT, -8, 6);
      lv_obj_set_width(t, w - px - tx(u, &ms_font_11) - 12);   // up to the state on the right
    } else {
      lv_obj_set_pos(ul, px, 4 + lh(&ms_font_13) + lh(&ms_font_11));
      lv_obj_set_width(t, w - px - 8);
    }
  }
}
static void hist_build(lv_obj_t* pn) {
  int bh = KEYSZ(30, 24), gap = 4;
  h_list = scroll_list(pn, SW, d_ch - bh - 2 * gap);
  lv_obj_set_pos(h_list, 0, 0);
  int bw = (SW - 4 * gap) / 3;
  static const char* F[3] = { "CSV", "KML", "GPX" };
  for (int i = 0; i < 3; i++) {
    char t[24]; snprintf(t, sizeof(t), LV_SYMBOL_DOWNLOAD " %s", F[i]);
    lv_obj_t* b = button(pn, bw, bh, C_SURF_HI, C_TEXT, t, export_cb, (void*)F[i]);
    lv_obj_set_pos(b, gap + i * (bw + gap), d_ch - bh - gap);
  }
  h_sig = 0xFFFFFFFF;
}

#ifdef MS_TDECK_UI
// ------------------------------------------------------------------ T-Deck: the Drive cockpit (2.5.0)
// The map fills the page. Under it a strip: before a drive the region, the GPS and a big Start; on a drive its figures and Pause, Ping,
// Mark, Stop and More. The line above the strip says who answered last. V steps through the map, large figures and the answers.
// Stats, Repeaters, History and Drive settings open as pages over it.
static lv_obj_t* small_label(lv_obj_t* p, const lv_font_t* f, uint32_t c, const char* t, int w) {
  lv_obj_t* l = label(p, f, c, t);
  lv_obj_set_size(l, w, lh(f)); lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
  return l;
}
static const int CK_STRIP = 52, CK_LINE = 18;
enum { CV_MAP = 0, CV_NUM, CV_ANS, CV_N };
static int ck_view = CV_MAP, ck_sub = 0;              // ck_sub: TAB_STATS.. = that page is open, 0 = the cockpit
static lv_obj_t *ck_strip, *ck_line, *ck_last, *ck_next, *ck_idle, *ck_go, *ck_reg, *ck_gps, *ck_prev, *ck_f[3], *ck_b[5];
static lv_obj_t *ck_num, *ck_ans, *ck_v[9], *ck_page, *ck_title;
static uint32_t ck_ans_ver = 0xFFFFFFFF;

int drive_bar_height() { return paths_on() ? paths_panel_h() : cur_page == P_DRIVE ? CK_STRIP + CK_LINE : 0; }

static lv_obj_t* ck_btn(lv_obj_t* p, int x, int w, const char* icon, const char* text, KStyle st, lv_event_cb_t cb) {
  lv_obj_t* b = kit_btn(p, w, icon, nullptr, st, cb);
  lv_obj_set_size(b, w, CK_STRIP - 6); lv_obj_set_pos(b, x, 3);
  lv_obj_align(lv_obj_get_child(b, 0), LV_ALIGN_TOP_MID, 0, 8);
  lv_obj_t* l = label(b, &ms_font_11, C_TEXT, text); lv_obj_align(l, LV_ALIGN_BOTTOM_MID, 0, -4);
  kit_btn_style(b, st);
  return b;
}
static void pause_cb(lv_event_t* e) {
  (void)e;
  if (!MSDrive::setPaused(!MSDrive::paused())) toast("Drive", MSDrive::statusText(), -1);
  drive_ui_tick(true);
}
static void ck_mark() {
  if (MSDrive::state() == MSDrive::IDLE) { toast("Mark", "Start a drive first", -1); return; }
  int n = MSDrive::mark(); char t[24];
  if (!n) { toast("Mark", "Needs a GPS fix", -1); return; }
  snprintf(t, sizeof(t), "Mark %d", n); toast(t, "Saved with this drive", -1);
  map_redraw(); drive_ui_tick(true);
}
void drive_start_stop() {
  if (cur_page != P_DRIVE) showPage(P_DRIVE);
  if (MSDrive::state() == MSDrive::IDLE) {
    if (!MSDrive::start()) toast("Drive", MSDrive::statusText(), -1); else map_follow_me();
    drive_ui_tick(true); return;
  }
  askHold("Stop the drive?", "It is saved. Pings upload on Wi-Fi.", "Stop", [](void*) { MSDrive::stop(); drive_ui_tick(true); }, nullptr);
}
static void ck_show() {
  auto vis = [](lv_obj_t* o, bool on) { if (!o) return; if (on) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN); };
  if (cur_page == P_DRIVE) vis(map_host(), ck_view == CV_MAP && !ck_sub);
  vis(ck_num, ck_view == CV_NUM); vis(ck_ans, ck_view == CV_ANS); vis(ck_page, ck_sub > 0);
  for (int i = 1; i < TAB_N; i++) vis(d_panel[i], ck_sub == i);
}
static void ck_set_view(int v) { ck_view = (v + CV_N) % CV_N; ck_ans_ver = 0xFFFFFFFF; ck_show(); drive_ui_tick(true); }
static void tab_show(int t) {
  ck_sub = t; d_tab = t;
  static const char* const N[TAB_N] = { "", "Stats", "Repeaters", "History" };
  if (t) lbl_set(ck_title, N[t]);
  rs_close(); r_ver = h_sig = s_ver = 0xFFFFFFFF;
  ck_show(); release_pages(); drive_ui_tick(true);
}
static void ck_more(lv_event_t* e) {
  (void)e;
  static const KAct A[] = { { 1, MSI_MAP, "Map", K_NORMAL }, { 2, MSI_ACTIVITY, "Large numbers", K_NORMAL }, { 3, MSI_TOWER, "Answers", K_NORMAL }, { 4, MSI_CHART, "Stats", K_NORMAL },
                            { 5, MSI_ANTENNA, "Repeaters", K_NORMAL }, { 6, MSI_CLOCK, "History", K_NORMAL }, { 7, MSI_SETTINGS, "Drive settings", K_NORMAL }, { 8, LV_SYMBOL_LIST, "Map layers", K_NORMAL } };
  kit_sheet("Drive", "V changes the view", A, 8, [](int id) {
    if (id <= 3) ck_set_view(id - 1);
    else if (id <= 6) tab_show(id - 3);
    else if (id == 7) sheet_open_cb(nullptr);
    else { ck_set_view(CV_MAP); map_opts_open(); }
  });
}
static bool sheet_up() { return d_sheet && !lv_obj_has_flag(d_sheet, LV_OBJ_FLAG_HIDDEN); }
bool drive_key(uint8_t c) {
  if (cur_page != P_DRIVE || !d_page || rs_sheet) { if (rs_sheet && c == K_BACK) { rs_close(); return true; } return false; }
  if (sheet_up()) { if (c == K_BACK) { sheet_close(nullptr); return true; } return false; }
  if (ck_sub) { if (c == K_BACK) { tab_show(0); return true; } return false; }
  bool on = MSDrive::state() != MSDrive::IDLE;
  switch (c) {
    case 'v': case 'V': ck_set_view(ck_view + 1); return true;
    case 'p': case 'P': ping_cb(nullptr); return true;
    case 'm': case 'M': ck_mark(); return true;
    case 's': case 'S': drive_start_stop(); return true;
    case ' ': if (on) pause_cb(nullptr); return on;
    case K_BACK: if (ck_view != CV_MAP) { ck_set_view(CV_MAP); return true; } return false;
  }
  return false;
}

static const char* next_text(const MSDrive::Live& lv, MSDrive::State stt, uint32_t& col, char* o, size_t n) {
  col = C_BEACON;
  if (MSDrive::paused()) return "Paused";
  if (stt == MSDrive::PAUSED) return "Phone app connected";
  if (lv.in_home) return "Home zone";
  if (!lv.gps_fix || lv.fix_old) return "Waiting for GPS";
  col = C_MUTED;
  if (lv.listening) { col = C_ACCENT; return "Listening"; }
  if (lv.metres_to_go > 0) { char d[16]; fmt_dist_m(d, sizeof(d), lv.metres_to_go); snprintf(o, n, "Ping in %s", d); return o; }
  if (lv.next_in_s >= 0) { snprintf(o, n, "Ping in %d s", lv.next_in_s); return o; }
  return "";
}
static void dist_to_rpt(const char* hex, int32_t la, int32_t lo, char* o, size_t n) {   // ", 2.1 mi" or nothing
  int32_t ra, ro; o[0] = 0;
  if ((la || lo) && rpt_pos(hex, ra, ro)) { char d[16]; fmt_mi(d, sizeof(d), (uint32_t)dist_m(la, lo, ra, ro)); snprintf(o, n, ", %s", d); }
}
static void ck_answers() {
  int keep = lv_obj_get_scroll_y(ck_ans); lv_obj_clean(ck_ans);
  int n = MSDrive::echoCount(), k = 0;
  for (int i = n - 1; i >= 0 && k < 30; i--) {
    MSDrive::EchoEntry e; MSDrive::Repeater r; MSDrive::Point pt = {};
    if (!MSDrive::echoAt(i, e) || !MSDrive::repeaterById(e.rep, r)) continue;
    bool hp = e.point >= 0 && MSDrive::point(e.point, pt);
    char nm[32], sub[48] = "", d[20] = "", db[16]; const char* kn = rpt_name(r.hex); snprintf(nm, sizeof(nm), "%s", kn ? kn : r.hex);
    if (hp) { dist_to_rpt(r.hex, pt.lat_e6, pt.lon_e6, d, sizeof(d)); fmt_clock_ampm(sub, sizeof(sub), pt.ts); strlcat(sub, d, sizeof(sub)); }
    snprintf(db, sizeof(db), "%ld dB", lroundf(e.snr4 / 4.0f));
    lv_obj_t* row = kit_row(ck_ans, MSI_TOWER, snr3_color(e.snr4), nm, sub, db, nullptr); (void)row;
    k++;
  }
  if (!k) kit_empty(ck_ans, "No answers yet", MSDrive::state() == MSDrive::IDLE ? "Start a drive. Every repeater that answers is listed here." : "Repeaters that answer your pings are listed here.");
  lv_obj_update_layout(ck_ans); lv_obj_scroll_to_y(ck_ans, keep, LV_ANIM_OFF);
}
static void ck_tick(bool force, bool touching) {
  MSDrive::State stt = MSDrive::state(); bool on = stt != MSDrive::IDLE;
  MSDrive::Live lv; MSDrive::live(lv); MSDrive::Stats st; MSDrive::stats(st);
  char du[16], mi[16], t[80], u[32]; fmt_dur(du, sizeof(du), st.duration_s); fmt_mi(mi, sizeof(mi), st.distance_m);
  // who answered last, and what comes next
  MSDrive::LastEcho le[12]; bool listening = false; int ne = MSDrive::lastPing(le, 12, &listening), best = -1;
  for (int i = 0; i < ne; i++) if (best < 0 || le[i].snr4 > le[best].snr4) best = i;
  static char keep[80] = ""; static uint32_t kcol = 0;
  if (best >= 0) {
    double la, lo; char d[20] = ""; const char* nm = rpt_name(le[best].hex); char nb[24]; snprintf(nb, sizeof(nb), "%s", nm ? nm : le[best].hex);
    if (my_position(la, lo) && my_position_source() == POS_GPS) dist_to_rpt(le[best].hex, (int32_t)(la * 1e6), (int32_t)(lo * 1e6), d, sizeof(d));
    snprintf(keep, sizeof(keep), "%s answered, %ld dB%s", nb, lroundf(le[best].snr4 / 4.0f), d); kcol = snr_color(le[best].snr4);
  } else if (ne == 0 && !listening) { snprintf(keep, sizeof(keep), "No answer to the last ping"); kcol = C_DANGER; }
  else if (ne < 0 || !keep[0]) { snprintf(keep, sizeof(keep), "%s", on ? "No pings yet" : "Not driving"); kcol = C_MUTED; }
  uint32_t nc = C_MUTED; const char* nx = on ? next_text(lv, stt, nc, u, sizeof(u)) : "";
  lbl_set(ck_next, nx); lbl_color(ck_next, nc);
  int nw = lv_text_get_width(nx, strlen(nx), &ms_font_11, 0) + 2;
  lv_obj_set_width(ck_next, nw); lv_obj_align(ck_next, LV_ALIGN_RIGHT_MID, -6, 0); lv_obj_set_width(ck_last, SW - nw - 18);
  lbl_set(ck_last, keep); lbl_color(ck_last, kcol ? kcol : C_MUTED);

  if (on) {
    lv_obj_add_flag(ck_idle, LV_OBJ_FLAG_HIDDEN);
    for (int i = 0; i < 3; i++) lv_obj_remove_flag(ck_f[i], LV_OBJ_FLAG_HIDDEN);
    for (int i = 0; i < 4; i++) lv_obj_remove_flag(ck_b[i], LV_OBJ_FLAG_HIDDEN);
    snprintf(t, sizeof(t), "%s  %s", du, mi); lbl_set(ck_f[0], t); lbl_color(ck_f[0], MSDrive::paused() ? C_BEACON : C_TEXT);
    snprintf(t, sizeof(t), "%u of %u heard", (unsigned)st.heard, (unsigned)st.pings); lbl_set(ck_f[1], t);
    int nn; bool have = new_cells(nn);
    if (have) snprintf(t, sizeof(t), "%d new area%s", nn, nn == 1 ? "" : "s"); else snprintf(t, sizeof(t), "%d repeater%s", st.repeaters, st.repeaters == 1 ? "" : "s");
    if (best >= 0) { char w[80]; snprintf(w, sizeof(w), "%ld dB, %s", lroundf(le[best].snr4 / 4.0f), t); strlcpy(t, w, sizeof(t)); }
    lbl_set(ck_f[2], t);
    lbl_set(lv_obj_get_child(ck_b[0], 0), MSDrive::paused() ? MSI_PLAY : MSI_PAUSE); lbl_set(lv_obj_get_child(ck_b[0], 1), MSDrive::paused() ? "Go" : "Pause");
    lv_obj_align(lv_obj_get_child(ck_b[0], 1), LV_ALIGN_BOTTOM_MID, 0, -4);
  } else {
    lv_obj_remove_flag(ck_idle, LV_OBJ_FLAG_HIDDEN);
    for (int i = 0; i < 3; i++) lv_obj_add_flag(ck_f[i], LV_OBJ_FLAG_HIDDEN);
    for (int i = 0; i < 4; i++) lv_obj_add_flag(ck_b[i], LV_OBJ_FLAG_HIDDEN);
    char rn[48]; region_name(MSMapNet::region(), rn, sizeof(rn)); lbl_set(ck_reg, rn[0] ? rn : "No region yet");
    bool gps = T->prefs()->gps_enabled;
    lbl_set(ck_gps, !gps ? "GPS is off" : lv.gps_fix ? "GPS ready" : "Waiting for GPS"); lbl_color(ck_gps, gps && lv.gps_fix ? C_GOOD : C_BEACON);
    if (MSDrive::driveId() && st.pings) snprintf(t, sizeof(t), "Last: %s, %u%% heard", mi, st.heard_pct); else strcpy(t, "No drive yet");
    lbl_set(ck_prev, t);
  }
  if (ck_view == CV_NUM) {
    float mps; char sp[16] = "-";
    lbl_set(ck_v[0], MSDrive::startedAt() ? du : "-"); lbl_set(ck_v[1], MSDrive::startedAt() ? mi : "-");
    if (speed_mps(mps)) MSUnits::speed(sp, sizeof(sp), mps); lbl_set(ck_v[2], sp);
    if (st.pings) snprintf(t, sizeof(t), "%u%%", st.heard_pct); else strcpy(t, "-"); lbl_set(ck_v[3], t); lbl_color(ck_v[3], st.pings ? (st.heard_pct >= 50 ? C_GOOD : C_BEACON) : C_TEXT);
    snprintf(t, sizeof(t), "%u", (unsigned)st.pings); lbl_set(ck_v[4], t);
    if (best >= 0) snprintf(t, sizeof(t), "%ld dB", lroundf(le[best].snr4 / 4.0f)); else strcpy(t, "-"); lbl_set(ck_v[5], t); lbl_color(ck_v[5], best >= 0 ? snr_color(le[best].snr4) : C_TEXT);
    snprintf(t, sizeof(t), "%d", st.repeaters); lbl_set(ck_v[6], t);
    int nn; if (new_cells(nn)) snprintf(t, sizeof(t), "%d", nn); else strcpy(t, "-"); lbl_set(ck_v[7], t);
    snprintf(t, sizeof(t), "%d", MSDrive::markCount()); lbl_set(ck_v[8], t);
  }
  if (ck_view == CV_ANS && !touching && (force || ck_ans_ver != MSDrive::version())) { ck_ans_ver = MSDrive::version(); ck_answers(); }
}

void drive_dock_show(bool on) { if (on && cur_page == P_DRIVE) map_set_viewport(0, 0, SW, CH()); }   // Analyze uses the map: it takes it with map_attach
void drive_release() {   // rows of pages that are not shown; each is filled again when it is opened
  bool away = cur_page != P_DRIVE;
  if (!d_sheet || !d_list || !r_list || !h_list) return;
  if (away || !sheet_up()) { while (lv_obj_get_child_count(d_list) > 1) lv_obj_delete(lv_obj_get_child(d_list, 1)); d_sheet_at = 0; }
  if (away || ck_sub != TAB_RPT) { lv_obj_clean(r_list); r_ver = 0xFFFFFFFF; }
  if (away || ck_sub != TAB_HIST) { lv_obj_clean(h_list); h_sig = 0xFFFFFFFF; }
  if (away || ck_view != CV_ANS) { lv_obj_clean(ck_ans); ck_ans_ver = 0xFFFFFFFF; }
  if ((away || ck_sub != TAB_STATS) && an_p) { heap_caps_free(an_p); an_p = nullptr; an.n = 0; an.ver = 0xFFFFFFFF; s_ver = 0xFFFFFFFF; }
}

void drive_ui_build(lv_obj_t* page) {
  d_page = page; rs_sheet = nullptr; ck_sub = 0; d_tab = 0;
  const int H = CH(), top = H - CK_STRIP - CK_LINE;
  // the other two views, over the map
  ck_num = box(page, SW, top, C_BG); flex(ck_num, LV_FLEX_FLOW_ROW_WRAP, 4, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER); lv_obj_set_style_pad_all(ck_num, 8, 0);
  static const char* const NN[9] = { "time", "distance", "speed", "heard", "pings sent", "last signal", "repeaters", "new areas", "marks" };
  for (int i = 0; i < 9; i++) ck_v[i] = kit_stat(ck_num, (SW - 24) / 3, NN[i], &ms_font_22c);
  ck_ans = scroll_list(page, SW, top);
  lv_obj_set_style_bg_color(ck_ans, C(C_BG), 0); lv_obj_set_style_bg_opa(ck_ans, LV_OPA_COVER, 0);
  // the line with the last answer, and the strip
  ck_line = box(page, SW, CK_LINE, C_BG); lv_obj_set_pos(ck_line, 0, top);
  ck_last = small_label(ck_line, &ms_font_11, C_MUTED, "", SW - 100); lv_obj_align(ck_last, LV_ALIGN_LEFT_MID, 6, 0);
  ck_next = small_label(ck_line, &ms_font_11, C_MUTED, "", 90); lv_obj_align(ck_next, LV_ALIGN_RIGHT_MID, -6, 0);
  lv_label_set_long_mode(ck_next, LV_LABEL_LONG_CLIP);
  ck_strip = box(page, SW, CK_STRIP, C_SURF); lv_obj_set_pos(ck_strip, 0, H - CK_STRIP);
  lv_obj_remove_flag(ck_line, LV_OBJ_FLAG_SCROLLABLE); lv_obj_remove_flag(ck_strip, LV_OBJ_FLAG_SCROLLABLE);
  const int fw = SW - 198, l11 = lh(&ms_font_11), l15 = lh(&ms_font_15b), y0 = (CK_STRIP - l15 - 2 * l11) / 2;
  for (int i = 0; i < 3; i++) { ck_f[i] = small_label(ck_strip, i ? &ms_font_11 : &ms_font_15b, i ? C_MUTED : C_TEXT, "", fw); lv_obj_set_pos(ck_f[i], 6, i ? y0 + l15 + (i - 1) * l11 : y0); }
  static const char* const IC[5] = { MSI_PAUSE, MSI_ANTENNA, MSI_GPS, LV_SYMBOL_STOP, MSI_DOTS };
  static const char* const TX[5] = { "Pause", "Ping", "Mark", "Stop", "More" };
  static const lv_event_cb_t CB[5] = { pause_cb, ping_cb, [](lv_event_t*) { ck_mark(); }, [](lv_event_t*) { drive_start_stop(); }, ck_more };
  static const uint8_t BW[5] = { 41, 33, 35, 33, 34 };
  for (int i = 4, x = SW - 2; i >= 0; i--) { x -= BW[i] + 2; ck_b[i] = ck_btn(ck_strip, x, BW[i], IC[i], TX[i], i == 3 ? K_DANGER : K_NORMAL, CB[i]); }
  ck_idle = box(ck_strip, SW - 40, CK_STRIP, NONE); lv_obj_remove_flag(ck_idle, LV_OBJ_FLAG_SCROLLABLE);
  ck_reg = small_label(ck_idle, &ms_font_15b, C_TEXT, "", 150); lv_obj_set_pos(ck_reg, 6, y0);
  ck_gps = small_label(ck_idle, &ms_font_11, C_MUTED, "", 150); lv_obj_set_pos(ck_gps, 6, y0 + l15);
  ck_prev = small_label(ck_idle, &ms_font_11, C_MUTED, "", 150); lv_obj_set_pos(ck_prev, 6, y0 + l15 + l11);
  lv_obj_add_flag(ck_gps, LV_OBJ_FLAG_CLICKABLE); lv_obj_set_ext_click_area(ck_gps, 8); lv_obj_add_event_cb(ck_gps, [](lv_event_t*) { showPage(P_GPS); }, LV_EVENT_CLICKED, nullptr);
  ck_go = kit_btn(ck_idle, 116, MSI_PLAY, "Start drive", K_MAIN, [](lv_event_t*) { drive_start_stop(); });
  lv_obj_set_height(ck_go, CK_STRIP - 6); lv_obj_align(ck_go, LV_ALIGN_RIGHT_MID, -4, 0);
  // Stats, Repeaters and History: pages over the cockpit
  ck_page = box(page, SW, H, C_BG); lv_obj_add_flag(ck_page, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_t* bar = kit_bar(ck_page, SW, "", false, &ck_title);
  kit_bar_btn(bar, LV_SYMBOL_CLOSE, K_PLAIN, [](lv_event_t*) { tab_show(0); });
  d_y0 = 30; d_ch = H - d_y0;
  for (int i = 1; i < TAB_N; i++) { d_panel[i] = box(ck_page, SW, d_ch, C_BG); lv_obj_set_pos(d_panel[i], 0, d_y0); lv_obj_remove_flag(d_panel[i], LV_OBJ_FLAG_SCROLLABLE); }
  stats_build(d_panel[TAB_STATS]);
  r_list = scroll_list(d_panel[TAB_RPT], SW, d_ch); lv_obj_set_style_pad_top(r_list, 4, 0); lv_obj_set_style_pad_row(r_list, 4, 0);
  hist_build(d_panel[TAB_HIST]); lv_obj_set_style_pad_top(h_list, 4, 0); lv_obj_set_style_pad_row(h_list, 4, 0);
  // Drive settings
  d_sheet = box(page, SW, H, C_BG); lv_obj_add_flag(d_sheet, LV_OBJ_FLAG_CLICKABLE);
  bar = kit_bar(d_sheet, SW, "Drive settings", false); kit_bar_btn(bar, LV_SYMBOL_CLOSE, K_PLAIN, sheet_close);
  d_list = scroll_list(d_sheet, SW, H - 30); lv_obj_set_pos(d_list, 0, 30);
  cv_build(d_list);
  lv_obj_add_flag(d_sheet, LV_OBJ_FLAG_HIDDEN);
  r_ver = h_sig = s_ver = ck_ans_ver = 0xFFFFFFFF;
  ck_show();
}
// every second from the map loop (and at once after a button)
void drive_ui_tick(bool force) {
  static uint32_t last = 0; uint32_t now = millis();
  if (!d_page || (!force && now - last < 1000)) return;
  last = now;
  lv_indev_t* in = lv_indev_get_next(nullptr);
  bool touching = in && lv_indev_get_state(in) == LV_INDEV_STATE_PRESSED;
  if (ck_sub == TAB_STATS) stats_tick();
  else if (ck_sub == TAB_RPT) { if ((MSDrive::version() != r_ver && !touching && !rs_sheet) || force) { r_ver = MSDrive::version(); rpt_fill(); } }
  else if (ck_sub == TAB_HIST) {
    MSDrive::UploadStatus us; MSDrive::uploadStatus(us);
    uint32_t sig = MSDrive::version() * 31 + (uint32_t)MSDrive::driveCount() * 7 + us.pending * 13 + us.synced + (MSWifi::connected() ? 1 : 0);
    if ((sig != h_sig && !touching) || force) { h_sig = sig; hist_fill(); }
  } else if (!sheet_up()) ck_tick(force, touching);
  if (sheet_up()) { cv_show(false); if (now - d_sheet_at > 2000 && !touching) drive_sheet_fill(); }
}
void build_drive() { pages[P_DRIVE] = make_page(false); drive_ui_build(pages[P_DRIVE]); }
void refresh_drive() { map_set_viewport(0, 0, SW, CH()); ck_show(); drive_ui_tick(true); }
#else
// ---- tabs
static void tab_show(int t) {
  d_tab = t;
  for (int i = 0; i < TAB_N; i++) {
    bool sel = i == t;
    lv_obj_set_style_bg_opa(d_tabs[i], sel ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    lv_obj_set_style_text_color(lv_obj_get_child(d_tabs[i], 0), C(sel ? C_ON_ACCENT : C_MUTED), 0);
    if (sel) lv_obj_remove_flag(d_panel[i], LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(d_panel[i], LV_OBJ_FLAG_HIDDEN);
  }
  lv_obj_t* host = map_host();
  if (host) { if (t == TAB_LIVE) lv_obj_remove_flag(host, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(host, LV_OBJ_FLAG_HIDDEN); }
  rs_close();
  r_ver = h_sig = s_ver = 0xFFFFFFFF;
  release_pages();
  drive_ui_tick(true);
}

void drive_dock_show(bool on) {
  if (!dk) return;
  if (!on && d_tab != TAB_LIVE) tab_show(TAB_LIVE);
  if (on) { lv_obj_remove_flag(dk, LV_OBJ_FLAG_HIDDEN); map_set_viewport(0, d_y0, SW, d_ch); } else lv_obj_add_flag(dk, LV_OBJ_FLAG_HIDDEN);
  if (l_place && !on) lv_obj_add_flag(l_place, LV_OBJ_FLAG_HIDDEN);
}
void drive_release() {   // rows of the tabs and the sheet that are not shown; each is filled again when it is opened
  bool away = cur_page != P_MAP;
  if (!d_sheet || !d_list || !r_list || !h_list) return;
  if (away || lv_obj_has_flag(d_sheet, LV_OBJ_FLAG_HIDDEN)) {
    while (lv_obj_get_child_count(d_list) > 1) lv_obj_delete(lv_obj_get_child(d_list, 1));   // all but "Coverage now"
    d_sheet_at = 0;   // still open when you come back: filled at once
  }
  if (away || d_tab != TAB_RPT) { lv_obj_clean(r_list); r_ver = 0xFFFFFFFF; }
  if (away || d_tab != TAB_HIST) { lv_obj_clean(h_list); h_sig = 0xFFFFFFFF; }
  if ((away || d_tab != TAB_STATS) && an_p) { heap_caps_free(an_p); an_p = nullptr; an.n = 0; an.ver = 0xFFFFFFFF; s_ver = 0xFFFFFFFF; }
}

void drive_ui_build(lv_obj_t* page) {
  d_page = page;
  l_place = nullptr; dk = nullptr; rs_sheet = nullptr;
  int hh = lh(&ms_font_15b) + 4, th = lh(&ms_font_13) + KEYSZ(10, 5);
  d_y0 = hh + th + 2; d_ch = CH() - d_y0;
  // header: "Drive · 0:42 · 18.4 mi" and GPS / speed, settings
  lv_obj_t* hdr = box(page, SW, hh, C_BG);
  lv_obj_set_pos(hdr, 0, 0);
  lv_obj_t* ic = label(hdr, &ms_icons_14, C_AREA_DRIVE, MSI_MAP); lv_obj_align(ic, LV_ALIGN_LEFT_MID, 6, 0);
  d_title = label(hdr, &ms_font_15b, C_TEXT, "Map");
  lv_obj_set_size(d_title, SW - 26 - 110, lh(&ms_font_15b)); lv_label_set_long_mode(d_title, LV_LABEL_LONG_DOT);   // one line
  lv_obj_align(d_title, LV_ALIGN_LEFT_MID, 24, 0);
  lv_obj_t* gear = button(hdr, KEYSZ(40, 32), hh, C_BG, C_TEXT, LV_SYMBOL_SETTINGS, sheet_open_cb, nullptr);
  lv_obj_align(gear, LV_ALIGN_RIGHT_MID, 0, 0);
  lv_obj_set_ext_click_area(gear, (40 - hh) / 2 > 0 ? (40 - hh) / 2 : 0);   // 40 px touch target
  d_right = label(hdr, &ms_font_11, C_MUTED, "");
  lv_obj_align(d_right, LV_ALIGN_RIGHT_MID, KEYSZ(-42, -34), 0);
  lv_obj_add_flag(d_right, LV_OBJ_FLAG_CLICKABLE); lv_obj_set_ext_click_area(d_right, 14);   // "no GPS fix": tap for the GPS page (2.1.0)
  lv_obj_add_event_cb(d_right, [](lv_event_t*) { showPage(P_GPS); }, LV_EVENT_CLICKED, nullptr);
  // tab row: the selected tab is a teal pill
  lv_obj_t* tr = box(page, SW, th, C_BG);
  lv_obj_set_pos(tr, 0, hh);
  // four tabs as wide as their names need, the rest of the row shared out equally
  static const char* const TN[TAB_N] = { "Live", "Stats", "Repeaters", "History" };
  const lv_font_t* tf = &ms_font_13; int room = SW - 8 - (TAB_N - 1) * 4, tws[TAB_N], sum = 0;
  for (int pass = 0; pass < 2; pass++) {
    sum = 0;
    for (int i = 0; i < TAB_N; i++) sum += tws[i] = lv_text_get_width(TN[i], strlen(TN[i]), tf, 0);
    if (sum + TAB_N * 10 <= room) break;
    tf = &ms_font_11;   // Large text, held upright
  }
  int tx0 = 4;
  for (int i = 0; i < TAB_N; i++) {
    int tw = tws[i] + (room - sum) / TAB_N;
    d_tabs[i] = button(tr, tw, th - 4, C_ACCENT, C_MUTED, TN[i], tab_cb, (void*)(intptr_t)i);   // open tab: orange, as everywhere
    lv_obj_set_style_radius(d_tabs[i], (th - 4) / 2, 0);
    lv_obj_set_style_pad_hor(d_tabs[i], 0, 0);
    lv_obj_set_style_text_font(lv_obj_get_child(d_tabs[i], 0), tf, 0);
    lv_obj_set_pos(d_tabs[i], tx0, 2);
    tx0 += tw + 4;
  }
  // panels (Live's map is the Map page's view, placed by map_set_viewport)
  for (int i = 0; i < TAB_N; i++) {
    d_panel[i] = box(page, SW, d_ch, i == TAB_LIVE ? NONE : C_BG);
    lv_obj_set_pos(d_panel[i], 0, d_y0);
    lv_obj_remove_flag(d_panel[i], LV_OBJ_FLAG_SCROLLABLE);
  }
  lv_obj_remove_flag(d_panel[TAB_LIVE], LV_OBJ_FLAG_CLICKABLE);   // taps on the map part reach the map
  live_build(d_panel[TAB_LIVE]);
  stats_build(d_panel[TAB_STATS]);
  r_list = scroll_list(d_panel[TAB_RPT], SW, d_ch); lv_obj_set_pos(r_list, 0, 0);
  lv_obj_set_style_pad_top(r_list, 4, 0); lv_obj_set_style_pad_row(r_list, 4, 0);
  hist_build(d_panel[TAB_HIST]);
  lv_obj_set_style_pad_top(h_list, 4, 0); lv_obj_set_style_pad_row(h_list, 4, 0);

  // the Drive settings sheet covers the page (gear in the header)
  d_sheet = box(page, SW, CH(), C_BG);
  lv_obj_add_flag(d_sheet, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_t* sh = box(d_sheet, SW, 34, C_SURF);
  lv_obj_t* hb = button(sh, KEYSZ(44, 32), KEYSZ(34, 28), C_SURF, C_TEXT, LV_SYMBOL_LEFT, sheet_close, nullptr);
  lv_obj_align(hb, LV_ALIGN_LEFT_MID, 0, 0);
  reach_later(d_sheet, hb);
  lv_obj_t* ht = label(sh, &ms_font_15b, C_TEXT, "Drive settings"); lv_obj_align(ht, LV_ALIGN_LEFT_MID, 50, 0);
  d_list = scroll_list(d_sheet, SW, CH() - 34);
  lv_obj_set_pos(d_list, 0, 34);
  cv_build(d_list);   // first child of the list: kept when the rest of the sheet is rebuilt
  lv_obj_add_flag(d_sheet, LV_OBJ_FLAG_HIDDEN);
  r_ver = h_sig = s_ver = 0xFFFFFFFF;
  tab_show(d_tab);
}

// every second from the map loop (and at once after a button): header and the tab shown; lists only when they changed
void drive_ui_tick(bool force) {
  if (!d_page) return;
  static uint32_t last = 0;
  uint32_t now = millis();
  if (!force && now - last < 1000) return;
  last = now;
  MSDrive::State stt = MSDrive::state();
  bool on = stt != MSDrive::IDLE;
  MSDrive::Stats st; MSDrive::stats(st);
  MSDrive::Live lv; MSDrive::live(lv);
  char a[64], du[16], mi[16], ttl[64], tts[40], ttd[16];
  bool pz = MSDrive::paused();
  if (on) { fmt_dur(du, sizeof(du), st.duration_s); fmt_mi(mi, sizeof(mi), st.distance_m); 
    snprintf(ttl, sizeof(ttl), "%s · %s · %s", pz ? "Paused" : "Drive", du, mi);
    strlcpy(ttd, du, sizeof(ttd));   // the time alone, when nothing else fits
    if (pz) snprintf(tts, sizeof(tts), "Paused · %s", du); else snprintf(tts, sizeof(tts), "%s · %s", du, mi);
  }
  else { strcpy(ttl, "Map"); strcpy(tts, "Map"); strcpy(ttd, "Map"); }   // v2: one Map tab; the title says Drive while driving
  lbl_color(d_title, pz ? C_BEACON : C_TEXT);
  float mps;
  if (!lv.gps_fix) { snprintf(a, sizeof(a), "no GPS fix"); lbl_color(d_right, C_BEACON); }
  else if (speed_mps(mps)) { char sp[16]; MSUnits::speed(sp, sizeof(sp), mps); snprintf(a, sizeof(a), LV_SYMBOL_GPS " %s", sp); lbl_color(d_right, C_GOOD); }
  else { snprintf(a, sizeof(a), LV_SYMBOL_GPS " fix"); lbl_color(d_right, C_GOOD); }
  lbl_set(d_right, a);
  {   // the title gets what the GPS state and the gear leave; without the word "Drive" when that is too little
    int tw = SW - 24 - 42 - lv_text_get_width(a, strlen(a), &ms_font_11, 0) - 10;
    if (lv_obj_get_style_width(d_title, 0) != tw) lv_obj_set_width(d_title, tw);
    const char* t[] = { ttl, tts };
    const lv_font_t* f[] = { &ms_font_15b, &ms_font_13, &ms_font_11 };
    if (lbl_fits(d_title, &ms_font_11, tts)) lbl_set_first_fit(d_title, t, 2, f, 3); else lbl_set_fit(d_title, &ms_font_15b, &ms_font_13, ttd);
  }
  lv_indev_t* in = lv_indev_get_next(nullptr);
  bool touching = in && lv_indev_get_state(in) == LV_INDEV_STATE_PRESSED;
  if (d_tab == TAB_LIVE) live_tick();
  else if (d_tab == TAB_STATS) stats_tick();
  else if (d_tab == TAB_RPT) { if ((MSDrive::version() != r_ver && !touching && !rs_sheet) || force) { r_ver = MSDrive::version(); rpt_fill(); } }
  else if (d_tab == TAB_HIST) {
    MSDrive::UploadStatus us; MSDrive::uploadStatus(us);
    uint32_t sig = MSDrive::version() * 31 + (uint32_t)MSDrive::driveCount() * 7 + us.pending * 13 + us.synced + (MSWifi::connected() ? 1 : 0);
    if ((sig != h_sig && !touching) || force) { h_sig = sig; hist_fill(); }
  }
  bool sheet_open = d_sheet && !lv_obj_has_flag(d_sheet, LV_OBJ_FLAG_HIDDEN);
  if (sheet_open) cv_show(false);
  if (sheet_open && now - d_sheet_at > 2000 && !touching) drive_sheet_fill();
}

#endif
}  // namespace MSUI
