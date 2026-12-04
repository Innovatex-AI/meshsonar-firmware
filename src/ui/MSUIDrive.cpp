// Drive tab: the map with drive controls on it (Andy, 2026-11-28: "a distinct Drive tab with a start stop", and
// "maps and drive could be semi or fully integrated into one tab"). The map is the view a driver wants (where pings
// were heard, where the gaps are), so the Drive tab is the Map page plus:
//   - a control strip along the bottom: Start / Stop, the live state ("Listening 6 s", "Move 12 m more"), and the
//     drive so far (pings, heard %, distance, time). Tap the strip text to ping now while driving.
//   - a Drive sheet (list button on the strip): "Coverage now" (the best signal heard in the last minute and a
//     10-minute chart), current drive in numbers, repeaters that repeated you, settings, upload and key state, past drives.
// The engine is src/drive/MSDrive.* (pings on #wardriving, echoes, SPIFFS log, upload to MeshSonar with the radio's
// own driver key); this file only shows it.
#include "MSUIPriv.h"
#include "MSDrive.h"
#include "MSWifi.h"
#include "MSUplink.h"
#include <helpers/AdvertDataHelpers.h>
#include <esp_heap_caps.h>

namespace MSUI {

static lv_obj_t *d_bar = nullptr, *d_btn, *d_line1, *d_line2, *d_line3, *d_sheet = nullptr, *d_list;
static uint32_t d_sheet_at = 0;

// ------------------------------------------------------------------ Coverage now
// The best SNR and the best RSSI of the packets this radio heard in the last minute, worked out every 5 s, and a
// 10-minute chart with one bar per 30 s (the best SNR heard in it). Walk or drive with the Drive sheet open to see where
// the mesh reaches you; it never transmits. Packets come from MSUplink's raw listeners. While the Drive tab is open the
// capture tap is forced on (who 1, next to the drive engine's own), so this works with "Log what this radio hears" off.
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
  return snr4 >= 20 ? "Good: strong and clear" : snr4 >= -20 ? "Fair: messages get through" : snr4 >= -48 ? "Weak: at the edge of coverage" : "Very weak";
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
  char cap[80]; snprintf(cap, sizeof(cap), "Best SNR per 30 s, last 10 minutes (%d to +%d dB)", CV_LO_DB, CV_HI_DB);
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
    snprintf(b, sizeof(b), "best RSSI %d dBm", rssi); lbl_set(cv_rssi, b);
    snprintf(b, sizeof(b), "%s · %d packet%s in the last minute", cv_grade(best), n, n == 1 ? "" : "s"); lbl_set(cv_line, b);
  } else {
    lbl_set(cv_snr, "--"); lbl_color(cv_snr, C_MUTED); lbl_set(cv_rssi, "");
    if (!MSUplink::tapOn()) lbl_set(cv_line, "Not listening (open the Drive tab)");
    else if (listened < CV_WIN) { snprintf(b, sizeof(b), "Listening... nothing heard yet (%d s)", listened * 5); lbl_set(cv_line, b); }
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

// three lines: the live state, the drive so far, and the last ping's two-way check (or Home zone / GPS fix is old)
static int bar_text_h() { return lv_font_get_line_height(&ms_font_13) + 2 * lv_font_get_line_height(&ms_font_11); }
int drive_bar_height() { int h = bar_text_h() + 8; return h < 46 ? 46 : h; }

static void fmt_dur(char* o, size_t n, uint32_t s) {
  if (s < 3600) snprintf(o, n, "%u:%02u", (unsigned)(s / 60), (unsigned)(s % 60));
  else snprintf(o, n, "%uh %02um", (unsigned)(s / 3600), (unsigned)(s % 3600 / 60));
}
static void fmt_km(char* o, size_t n, uint32_t m) {
  if (m < 1000) snprintf(o, n, "%u m", (unsigned)m); else snprintf(o, n, "%.1f km", m / 1000.0f);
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
static void start_stop_cb(lv_event_t* e) {
  (void)e;
  if (MSDrive::state() == MSDrive::IDLE) {
    if (!MSDrive::start()) toast("Drive", MSDrive::statusText(), -1);
  } else {
    MSDrive::stop();
  }
  drive_ui_tick(true);
}
static void ping_cb(lv_event_t* e) {
  (void)e;
  if (MSDrive::state() != MSDrive::RUNNING) return;
  if (!MSDrive::pingNow()) toast("Drive", MSDrive::statusText(), -1);
  drive_ui_tick(true);
}
static void sheet_close(lv_event_t* e) { (void)e; if (d_sheet) lv_obj_add_flag(d_sheet, LV_OBJ_FLAG_HIDDEN); }
static void sheet_open_cb(lv_event_t* e) {
  (void)e;
  if (!d_sheet) return;
  drive_sheet_fill();
  lv_obj_remove_flag(d_sheet, LV_OBJ_FLAG_HIDDEN);
  lv_obj_move_foreground(d_sheet);
}

void drive_ui_build(lv_obj_t* page) {
  int w = portrait() ? SW - 12 : SW - 58;   // landscape: left of the map buttons
  d_bar = card(page, w, drive_bar_height());
  lv_obj_set_style_bg_color(d_bar, C(C_SURF_HI), 0);
  lv_obj_set_style_pad_all(d_bar, 0, 0);
  lv_obj_align(d_bar, LV_ALIGN_BOTTOM_LEFT, 6, -6);
  lv_obj_add_flag(d_bar, LV_OBJ_FLAG_CLICKABLE);   // taps stay on the strip, not on the map under it
  d_btn = button(d_bar, 66, 36, C_ACCENT, C_ON_ACCENT, LV_SYMBOL_PLAY " Start", start_stop_cb, nullptr);
  lv_obj_align(d_btn, LV_ALIGN_LEFT_MID, 5, 0);
  int th = bar_text_h();
  lv_obj_t* txt = box(d_bar, w - 66 - 5 - 44 - 10, th, NONE);
  lv_obj_align(txt, LV_ALIGN_LEFT_MID, 76, 0);
  lv_obj_add_flag(txt, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(txt, ping_cb, LV_EVENT_CLICKED, nullptr);
  // one line each (a fixed height makes LONG_DOT cut instead of wrap); large text gets the line heights it needs
  int tw = w - 66 - 5 - 44 - 10;
  int h1 = lv_font_get_line_height(&ms_font_13), h2 = lv_font_get_line_height(&ms_font_11);
  d_line1 = label(txt, &ms_font_13, C_TEXT, "");
  lv_obj_set_size(d_line1, tw, h1); lv_label_set_long_mode(d_line1, LV_LABEL_LONG_DOT);
  lv_obj_set_pos(d_line1, 0, 0);
  d_line2 = label(txt, &ms_font_11, C_MUTED, "");
  lv_obj_set_size(d_line2, tw, h2); lv_label_set_long_mode(d_line2, LV_LABEL_LONG_DOT);
  lv_obj_set_pos(d_line2, 0, h1);
  d_line3 = label(txt, &ms_font_11, C_MUTED, "");
  lv_obj_set_size(d_line3, tw, h2); lv_label_set_long_mode(d_line3, LV_LABEL_LONG_DOT);
  lv_obj_set_pos(d_line3, 0, h1 + h2);
  lv_obj_t* more = button(d_bar, 38, 36, C_SURF_HST, C_TEXT, LV_SYMBOL_LIST, sheet_open_cb, nullptr);
  lv_obj_align(more, LV_ALIGN_RIGHT_MID, -5, 0);

  // the Drive sheet covers the map (as Map options does)
  d_sheet = box(page, SW, CH(), C_BG);
  lv_obj_add_flag(d_sheet, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_t* hdr = box(d_sheet, SW, 34, C_SURF);
  lv_obj_t* hb = button(hdr, 44, 34, C_SURF, C_TEXT, LV_SYMBOL_LEFT, sheet_close, nullptr);
  lv_obj_align(hb, LV_ALIGN_LEFT_MID, 0, 0);
  lv_obj_t* ht = label(hdr, &ms_font_15b, C_TEXT, "Drive"); lv_obj_align(ht, LV_ALIGN_LEFT_MID, 50, 0);
  d_list = scroll_list(d_sheet, SW, CH() - 34);
  lv_obj_set_pos(d_list, 0, 34);
  cv_build(d_list);   // first child of the list: kept when the rest of the sheet is rebuilt
  lv_obj_add_flag(d_sheet, LV_OBJ_FLAG_HIDDEN);
  drive_ui_tick(true);
}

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
    default: return;
  }
  MSDrive::setSettings(s);
  drive_sheet_fill();
}

static void cap(const char* t) {
  lv_obj_t* c = label(d_list, &ms_font_11, C_MUTED, t);
  lv_obj_set_style_pad_hor(c, 8, 0); lv_obj_set_style_pad_top(c, 6, 0);
}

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
  char v[4][24]; const char* k[4] = { "pings", "heard", "distance", "time" };
  snprintf(v[0], 24, "%u", (unsigned)st.pings); snprintf(v[1], 24, "%u%%", st.heard_pct);
  snprintf(v[2], 24, "%s", c2); snprintf(v[3], 24, "%s", d2);
  // the grid is SW - 12 wide with 6 px padding each side and 6 px gaps: four across in landscape, two in portrait
  int tw = portrait() ? (SW - 12 - 12 - 6) / 2 : (SW - 12 - 12 - 18) / 4;
  lv_obj_remove_flag(grid, LV_OBJ_FLAG_CLICKABLE);
  for (int i = 0; i < 4; i++) {
    lv_obj_t* t = card(grid, tw, 48);
    lv_obj_remove_flag(t, LV_OBJ_FLAG_CLICKABLE);   // a drag that starts on a tile still scrolls the sheet
    lv_obj_add_flag(t, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_set_style_pad_all(t, 4, 0);
    lv_obj_t* vl = label(t, &ms_font_15b, i == 1 ? (st.heard_pct >= 50 ? C_HEARD : C_BEACON) : C_TEXT, v[i]);
    lv_obj_align(vl, LV_ALIGN_TOP_LEFT, 2, 0);
    lv_obj_t* kl = label(t, &ms_font_11, C_MUTED, k[i]);
    lv_obj_align(kl, LV_ALIGN_BOTTOM_LEFT, 2, 0);
  }
  if (st.has_snr) snprintf(b, sizeof(b), "Best SNR %.1f dB · median %.1f dB · %d repeater%s", st.best_snr4 / 4.0f, st.median_snr4 / 4.0f, st.repeaters, st.repeaters == 1 ? "" : "s");
  else snprintf(b, sizeof(b), "%s", on ? "Nothing repeated yet" : "Start a drive from the strip on the map");
  lv_obj_t* sl = label(d_list, &ms_font_11, C_TEXT, b);
  lv_obj_set_style_pad_hor(sl, 8, 0);
  lv_obj_set_width(sl, SW - 16); lv_label_set_long_mode(sl, LV_LABEL_LONG_WRAP);
  if (st.skipped) {
    snprintf(b, sizeof(b), "%u ping%s skipped in covered spots (Skip covered spots)", (unsigned)st.skipped, st.skipped == 1 ? "" : "s");
    lv_obj_t* kl2 = label(d_list, &ms_font_11, C_MUTED, b);
    lv_obj_set_style_pad_hor(kl2, 8, 0); lv_obj_set_width(kl2, SW - 16); lv_label_set_long_mode(kl2, LV_LABEL_LONG_WRAP);
  }
  // the states a driver needs to see plainly: inside the home zone, GPS fix too old to ping, the last two-way check
  if (lv.in_home) list_row(d_list, LV_SYMBOL_HOME, C_SURF_HI, C_BEACON, "Home zone", "You are inside it: no pings or uploads here", nullptr);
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

  // repeaters that repeated you, most pings first
  int nr = MSDrive::repeaterCount();
  if (nr > 0) {
    cap("Repeaters that heard you");
    for (int i = 0; i < nr && i < 20; i++) {
      MSDrive::Repeater rp; if (!MSDrive::repeaterAt(i, rp)) break;
      const char* nm = rpt_name(rp.hex);
      snprintf(a, sizeof(a), "%s", nm ? nm : rp.hex);
      snprintf(b, sizeof(b), "%u ping%s · best %.1f dB%s%s", rp.count, rp.count == 1 ? "" : "s", rp.best_snr4 / 4.0f, nm ? " · " : "", nm ? rp.hex : "");
      list_row(d_list, "RPT", C_SURF_HI, C_BEACON, a, b, nullptr);
    }
  }

  // settings: tap to step through the values
  MSDrive::Settings s = MSDrive::settings();
  cap("Settings (tap to change)");
  auto row = [](int id, const char* tag, const char* t, const char* sub, const char* val) {
    lv_obj_t* r = list_row(d_list, tag, C_SURF_HI, C_TEXT, t, sub, val);
    lv_obj_add_event_cb(r, set_cb, LV_EVENT_CLICKED, (void*)(intptr_t)id);
  };
  snprintf(a, sizeof(a), "%u s", s.interval_s); row(0, LV_SYMBOL_REFRESH, "Ping every", "At most this often", a);
  snprintf(a, sizeof(a), "%u m", s.min_distance_m); row(1, LV_SYMBOL_GPS, "Move at least", "Between two pings", a);
  snprintf(a, sizeof(a), "%u s", s.listen_s); row(2, LV_SYMBOL_AUDIO, "Listen for repeats", "After each ping, longer while repeats arrive", a);
  row(3, LV_SYMBOL_WIFI, "Upload while driving", "To MeshSonar over Wi-Fi", s.upload_live ? "On" : "Off");
  snprintf(a, sizeof(a), "%u min", s.upload_every_min); row(4, LV_SYMBOL_UPLOAD, "Upload every", "While driving and on Wi-Fi", a);
  row(7, LV_SYMBOL_SHUFFLE, "Two-way check", "After each ping: how well a repeater hears you", s.two_way ? "On" : "Off");
  if (s.home_radius_m) snprintf(a, sizeof(a), "%u m", s.home_radius_m); else snprintf(a, sizeof(a), "Off");
  row(8, LV_SYMBOL_HOME, "Home zone", "No pings or uploads near home (set where you are now)", a);
  row(9, LV_SYMBOL_EYE_CLOSE, "Skip covered spots", "No ping where MeshSonar shows coverage and you pinged within 300 m", s.smart ? "On" : "Off");

  // upload and the radio's own MeshSonar driver key
  MSDrive::UploadStatus us; MSDrive::uploadStatus(us);
  cap("MeshSonar");
  static const char* KS[] = { "No key yet: made on the first upload", "Getting a driver key...", "Driver key ", "Key refused: tap to get a new one" };
  snprintf(b, sizeof(b), "%s%s · %s", KS[us.key], us.key == MSDrive::KEY_OK ? us.key_prefix : "", MSWifi::connected() ? "Wi-Fi on" : "no Wi-Fi");
  snprintf(a, sizeof(a), "%u waiting · %u uploaded", (unsigned)us.pending, (unsigned)us.synced);
  lv_obj_t* ur = list_row(d_list, LV_SYMBOL_UPLOAD, C_ACCENT_CT, C_ON_ACCENT_CT, us.busy ? "Uploading..." : "Upload now", a, nullptr);
  lv_obj_add_event_cb(ur, set_cb, LV_EVENT_CLICKED, (void*)5);
  lv_obj_t* kl = label(d_list, &ms_font_11, C_MUTED, b);
  lv_obj_set_style_pad_hor(kl, 8, 0);
  if (us.last && *us.last) { lv_obj_t* ll = label(d_list, &ms_font_11, C_MUTED, us.last); lv_obj_set_style_pad_hor(ll, 8, 0); }
  // drive exports (CSV, GPX, KML) on the radio's web page: MSWebDrives.cpp
  if (MSWeb::isOpen() && MSWeb::running() && MSWifi::connected()) {
    snprintf(a, sizeof(a), "Exports: open http://%s/drives on Wi-Fi", MSWifi::ip().c_str());
    snprintf(b, sizeof(b), "Code %s · CSV, GPX, KML · closes after %u min idle", MSWeb::code(), (unsigned)MSWeb::minutesLeft());
    list_row(d_list, LV_SYMBOL_DOWNLOAD, C_ACCENT_CT, C_ON_ACCENT_CT, a, b, nullptr);
  } else if (MSWifi::connected()) {
    lv_obj_t* r = list_row(d_list, LV_SYMBOL_DOWNLOAD, C_SURF_HI, C_TEXT, "Export drives", "Tap to open the radio's web page (CSV, GPX, KML)", nullptr);
    lv_obj_add_event_cb(r, set_cb, LV_EVENT_CLICKED, (void*)10);
  } else {
    lv_obj_t* el = label(d_list, &ms_font_11, C_MUTED, "Exports (CSV, GPX, KML): join Wi-Fi, then tap Export drives here");
    lv_obj_set_style_pad_hor(el, 8, 0); lv_obj_set_width(el, SW - 16); lv_label_set_long_mode(el, LV_LABEL_LONG_WRAP);
  }
  if (us.key == MSDrive::KEY_BAD) {
    lv_obj_t* r = list_row(d_list, LV_SYMBOL_REFRESH, C_SURF_HI, C_BEACON, "Get a new driver key", "The old one was refused", nullptr);
    lv_obj_add_event_cb(r, [](lv_event_t* e) { (void)e; MSDrive::newKey(); drive_sheet_fill(); }, LV_EVENT_CLICKED, nullptr);
  }

  // past drives, newest first
  int nd = MSDrive::driveCount();
  if (nd > 0) {
    cap("Drives on this radio");
    for (int i = 0; i < nd && i < 12; i++) {
      MSDrive::DriveInfo di; if (!MSDrive::driveAt(i, di)) break;
      char when[24] = "?";
      if (di.start > 1700000000UL) { time_t tt = di.start; struct tm lt; localtime_r(&tt, &lt); strftime(when, sizeof(when), "%a %b %d %H:%M", &lt); }
      snprintf(a, sizeof(a), "%s%s", di.label[0] ? di.label : when, di.running ? " (now)" : "");
      fmt_dur(d2, sizeof(d2), di.end > di.start ? di.end - di.start : 0);
      snprintf(b, sizeof(b), "%u pings · %u%% heard · %s", (unsigned)di.pings, di.heard_pct, d2);
      list_row(d_list, di.synced ? LV_SYMBOL_OK : LV_SYMBOL_UPLOAD, di.synced ? C_ACCENT_CT : C_SURF_HI, di.synced ? C_ON_ACCENT_CT : C_MUTED, a, b,
               di.synced ? "uploaded" : "to upload");
    }
  }
  lv_obj_update_layout(d_list);
  lv_obj_scroll_to_y(d_list, keep_y, LV_ANIM_OFF);
}

// called every second from the map loop (and at once after a button): the strip, and the sheet every 2 s
void drive_ui_tick(bool force) {
  if (!d_bar) return;
  static uint32_t last = 0;
  uint32_t now = millis();
  if (!force && now - last < 1000) return;
  last = now;
  MSDrive::State stt = MSDrive::state();
  bool on = stt != MSDrive::IDLE;
  lv_label_set_text(lv_obj_get_child(d_btn, 0), on ? LV_SYMBOL_STOP " Stop" : LV_SYMBOL_PLAY " Start");
  lv_obj_set_style_bg_color(d_btn, C(on ? C_DANGER : C_ACCENT), 0);
  lv_obj_set_style_text_color(lv_obj_get_child(d_btn, 0), C(on ? C_TEXT : C_ON_ACCENT), 0);
  MSDrive::Live lv; MSDrive::live(lv);
  MSDrive::Stats st; MSDrive::stats(st);
  char a[96], km[16], du[16], sk[24] = "";
  if (on) {
    lbl_set(d_line1, lv.text && *lv.text ? lv.text : (stt == MSDrive::PAUSED ? "Paused: phone app connected" : "Driving"));
    lv_obj_set_style_text_color(d_line1, C(lv.in_home || lv.fix_old ? C_BEACON : lv.listening ? C_ACCENT : (lv.heard_so_far > 0 ? C_HEARD : C_TEXT)), 0);
    fmt_km(km, sizeof(km), st.distance_m); fmt_dur(du, sizeof(du), st.duration_s);
    if (st.skipped) snprintf(sk, sizeof(sk), " · %u skipped", (unsigned)st.skipped);
    snprintf(a, sizeof(a), "%u pings · %u%% heard%s · %s · %s", (unsigned)st.pings, st.heard_pct, sk, km, du);
  } else {
    lbl_set(d_line1, lv.gps_fix ? "Ready to drive" : "Needs a GPS fix");
    lv_obj_set_style_text_color(d_line1, C(lv.gps_fix ? C_TEXT : C_MUTED), 0);
    if (MSDrive::driveId() && st.pings) { fmt_km(km, sizeof(km), st.distance_m); snprintf(a, sizeof(a), "Last: %u pings, %u%% heard, %s", (unsigned)st.pings, st.heard_pct, km); }
    else snprintf(a, sizeof(a), "Pings #wardriving, maps who hears you");
  }
  lbl_set(d_line2, a);
  // line 3: what blocks pings now (home zone, old GPS fix), else the last two-way check, else a hint
  uint32_t c3 = C_MUTED;
  if (lv.in_home) { snprintf(a, sizeof(a), "Home zone: no pings or uploads here"); c3 = C_BEACON; }
  else if (on && lv.fix_old) { snprintf(a, sizeof(a), "GPS fix is old: waiting for a fresh one"); c3 = C_BEACON; }
  else if (lv.tw_state && (on || lv.tw_age_s < 600)) { two_way_text(a, sizeof(a), lv, true); c3 = lv.tw_state == 1 ? C_HEARD : C_MUTED; }
  else if (on) snprintf(a, sizeof(a), "Tap here to ping now%s", MSDrive::settings().smart ? " · skips covered spots" : "");
  else snprintf(a, sizeof(a), "%s", MSDrive::settings().smart ? "Skip covered spots is on" : "List button: settings, exports");
  lbl_set(d_line3, a);
  lbl_color(d_line3, c3);
  // not while a finger is on the screen (a rebuild under the finger would drop the scroll or the tap)
  lv_indev_t* in = lv_indev_get_next(nullptr);
  bool touching = in && lv_indev_get_state(in) == LV_INDEV_STATE_PRESSED;
  bool sheet_open = d_sheet && !lv_obj_has_flag(d_sheet, LV_OBJ_FLAG_HIDDEN);
  if (sheet_open) cv_show(false);   // every 5 s step (labels and bar sizes only)
  if (sheet_open && now - d_sheet_at > 2000 && !touching) drive_sheet_fill();
}

}  // namespace MSUI
