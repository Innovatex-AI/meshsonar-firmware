// Drive tab: the map with drive controls on it (Andy, 2026-11-28: "a distinct Drive tab with a start stop", and
// "maps and drive could be semi or fully integrated into one tab"). The map is the view a driver wants (where pings
// were heard, where the gaps are), so the Drive tab is the Map page plus:
//   - a control strip along the bottom: Start / Stop, the live state ("Listening 6 s", "Move 12 m more"), and the
//     drive so far (pings, heard %, distance, time). Tap the strip text to ping now while driving.
//   - a Drive sheet (list button on the strip): current drive in numbers, repeaters that repeated you, settings,
//     upload and key state, past drives.
// The engine is src/drive/MSDrive.* (pings on #wardriving, echoes, SPIFFS log, upload to MeshSonar with the radio's
// own driver key); this file only shows it.
#include "MSUIPriv.h"
#include "MSDrive.h"
#include "MSWifi.h"
#include <helpers/AdvertDataHelpers.h>

namespace MSUI {

static lv_obj_t *d_bar = nullptr, *d_btn, *d_line1, *d_line2, *d_sheet = nullptr, *d_list;
static uint32_t d_sheet_at = 0;

int drive_bar_height() { return 46; }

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
  lv_obj_t* txt = box(d_bar, w - 66 - 5 - 44 - 10, 40, NONE);
  lv_obj_align(txt, LV_ALIGN_LEFT_MID, 76, 0);
  lv_obj_add_flag(txt, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(txt, ping_cb, LV_EVENT_CLICKED, nullptr);
  // one line each (a fixed height makes LONG_DOT cut instead of wrap); large text gets the line heights it needs
  int tw = w - 66 - 5 - 44 - 10;
  int h1 = lv_font_get_line_height(&ms_font_13), h2 = lv_font_get_line_height(&ms_font_11);
  d_line1 = label(txt, &ms_font_13, C_TEXT, "");
  lv_obj_set_size(d_line1, tw, h1); lv_label_set_long_mode(d_line1, LV_LABEL_LONG_DOT);
  lv_obj_set_pos(d_line1, 0, (40 - h1 - h2) / 2);
  d_line2 = label(txt, &ms_font_11, C_MUTED, "");
  lv_obj_set_size(d_line2, tw, h2); lv_label_set_long_mode(d_line2, LV_LABEL_LONG_DOT);
  lv_obj_set_pos(d_line2, 0, (40 - h1 - h2) / 2 + h1);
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
  lv_obj_clean(d_list);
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
  char a[80], km[16], du[16];
  if (on) {
    lv_label_set_text(d_line1, lv.text && *lv.text ? lv.text : (stt == MSDrive::PAUSED ? "Paused: phone app connected" : "Driving"));
    lv_obj_set_style_text_color(d_line1, C(lv.listening ? C_ACCENT : (lv.heard_so_far > 0 ? C_HEARD : C_TEXT)), 0);
    fmt_km(km, sizeof(km), st.distance_m); fmt_dur(du, sizeof(du), st.duration_s);
    snprintf(a, sizeof(a), "%u pings · %u%% heard · %s · %s · tap to ping", (unsigned)st.pings, st.heard_pct, km, du);
  } else {
    lv_label_set_text(d_line1, lv.gps_fix ? "Ready to drive" : "Needs a GPS fix");
    lv_obj_set_style_text_color(d_line1, C(lv.gps_fix ? C_TEXT : C_MUTED), 0);
    if (MSDrive::driveId() && st.pings) { fmt_km(km, sizeof(km), st.distance_m); snprintf(a, sizeof(a), "Last: %u pings, %u%% heard, %s", (unsigned)st.pings, st.heard_pct, km); }
    else snprintf(a, sizeof(a), "Pings #wardriving, maps who hears you");
  }
  lv_label_set_text(d_line2, a);
  // not while a finger is on the screen (a rebuild under the finger would drop the scroll or the tap)
  lv_indev_t* in = lv_indev_get_next(nullptr);
  bool touching = in && lv_indev_get_state(in) == LV_INDEV_STATE_PRESSED;
  if (d_sheet && !lv_obj_has_flag(d_sheet, LV_OBJ_FLAG_HIDDEN) && now - d_sheet_at > 2000 && !touching) drive_sheet_fill();
}

}  // namespace MSUI
