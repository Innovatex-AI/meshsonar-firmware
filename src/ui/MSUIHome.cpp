// Home page, in the order a user in the field looks at it:
//  1. header: time, date and battery; the nearest place; the links (GPS, Wi-Fi, uplink, phone app), alternating with the
//     running Lua app's line;
//  2. attention row: unread messages with the newest unread one's preview (tap opens that chat), nodes heard in the last
//     hour, new repeaters found by Discover, and the drive state;
//  3. the launcher grid (MSUITools.cpp launcher entries) and one tile per installed Lua app;
//  4. details: last message, last node heard, radio and Bluetooth, GPS and battery, a 24-hour chart of this radio's own
//     sensors, the MeshSonar region's live figures (Wi-Fi) and a big clock with the nearest place.
// The attention row and every detail section can be shown or hidden ("Choose what Home shows"); the choice is saved in
// NVS "mshome" with the same bit numbers as earlier builds. Built once per rotation / text size; the 2 s refresh only
// changes label text (and only when it differs).
#include "MSUIPriv.h"
#include "MSIcons.h"
#include "MSHomeData.h"
#include "MSNetStats.h"
#include "MSWifi.h"
#include "MSUplink.h"
#include "MSDrive.h"
#include "lua/MSApps.h"
#include <Preferences.h>
#include <time.h>
#include <math.h>
#include <esp_heap_caps.h>

namespace MSUI {

// NVS bit numbers: never renumber (saved masks from earlier builds keep their meaning)
enum { W_CLOCK, W_RADIO, W_COUNTS, W_LASTMSG, W_HEARD, W_GPSBATT, W_CHART, W_NET, W_COUNT };
static const char* W_NAMES[W_COUNT] = { "Big clock and nearest place", "Radio and Bluetooth", "Attention row (unread, heard, drive)",
                                        "Last message", "Last node heard", "GPS and battery", "Sensor chart, last 24 hours", "MeshSonar network (Wi-Fi)" };
static const uint8_t W_ORDER[W_COUNT] = { W_COUNTS, W_LASTMSG, W_HEARD, W_RADIO, W_GPSBATT, W_CHART, W_NET, W_CLOCK };   // as shown
static uint32_t w_mask = (1u << W_COUNT) - 1;
static int chart_series = 0;   // 0 temperature, 1 pressure, 2 battery
static bool prefs_loaded = false;

static lv_obj_t* h_body;        // the scrolling page
static lv_obj_t* h_att;         // the attention row (rebuilt by the chooser)
static lv_obj_t* h_sect;        // the detail sections (rebuilt by the chooser)
static lv_obj_t *hh_time, *hh_l1, *hh_l2, *hh_l3;     // the header
static int hh_l3_w = 0, h_preset_w = 0;
static lv_obj_t* h_tile_st[L_COUNT];
static lv_obj_t *h_apps_cap, *h_apps;                  // one tile per installed Lua app
static uint32_t h_apps_seq = 0xFFFFFFFF;
static const int H_MAX_APPS = 12;
static char h_app_id[H_MAX_APPS][11];
// attention row
static lv_obj_t *a_unread, *a_age, *a_prev, *a_heard, *a_new, *a_drive, *a_drive_cap;
static int a_kind = -1; static uint8_t a_key[6]; static char a_name[32];
// detail sections
static lv_obj_t *h_time, *h_date, *h_near;
static int h_clock_ok = -1;     // layout of the big clock: -1 unknown, 0 clock not set, 1 set
static lv_obj_t *h_name, *h_preset, *h_chip_lbl, *h_wifi;
static lv_obj_t *h_last_peer, *h_last_text, *h_last_when;
static lv_obj_t *h_lh_when, *h_lh_name, *h_lh_sub;
static lv_obj_t *h_gps_cap, *h_gps, *h_batt;
static lv_obj_t *h_chart, *h_chart_cap, *h_chart_foot, *h_chip[3];
static lv_chart_series_t* h_ser;
static lv_obj_t *h_net_title, *h_net_l1, *h_net_l2, *h_net_foot;
static uint32_t chart_seen = 0xFFFFFFFF;

// nearest place, refreshed when the position moves
static char near_text[64] = "";
static double near_lat = 1000, near_lon = 1000;

static void prefs_load() {
  prefs_loaded = true;
  Preferences p;
  if (p.begin("mshome", true)) { w_mask = p.getUInt("mask", (1u << W_COUNT) - 1); chart_series = p.getUChar("chart", 0) % 3; p.end(); }
}
static void prefs_save() {
  Preferences p;
  if (p.begin("mshome", false)) { p.putUInt("mask", w_mask); p.putUChar("chart", chart_series); p.end(); }
}
static bool shown(int w) { return (w_mask >> w) & 1; }
static int lh(const lv_font_t* f) { return lv_font_get_line_height(f); }

// a one-line label of fixed size (never wraps, dots when too long)
static lv_obj_t* line(lv_obj_t* parent, const lv_font_t* f, uint32_t color, int x, int y, int w) {
  lv_obj_t* l = label(parent, f, color, "");
  lv_obj_set_size(l, w, lh(f)); lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
  lv_obj_set_pos(l, x, y);
  return l;
}

// ------------------------------------------------------------------ building blocks
// caption, a 13 px line and an 11 px line; height from the font line heights (fits Normal and Large text)
static lv_obj_t* text_card(lv_obj_t* parent, int w, Page target, lv_obj_t** cap, lv_obj_t** l1, lv_obj_t** l2, const char* cap_txt) {
  int lk = lh(&ms_font_11), lv = lh(&ms_font_13);
  lv_obj_t* k = card(parent, w, 3 + lk + lv + lk + 5);
  if (target != P_COUNT) { pressable(k); lv_obj_add_event_cb(k, nav_cb, LV_EVENT_CLICKED, (void*)(intptr_t)target); }
  *cap = line(k, &ms_font_11, C_MUTED, 9, 2, w - 18);
  lv_label_set_text(*cap, cap_txt);
  *l1 = line(k, &ms_font_13, C_TEXT, 9, 2 + lk, w - 18);
  *l2 = line(k, &ms_font_11, C_MUTED, 9, 2 + lk + lv, w - 18);
  return k;
}

static void chip_cb(lv_event_t* e) {
  chart_series = (int)(intptr_t) lv_event_get_user_data(e);
  prefs_save();
  chart_seen = 0xFFFFFFFF;
  refresh_home();
}
static void net_cb(lv_event_t* e) {
  (void)e;
  if (!MSWifi::connected()) { toast("MeshSonar network", "Connect to Wi-Fi (More > Wi-Fi) to update these figures", -1); return; }
  MSNetStats::refreshNow();
  toast("MeshSonar network", "Updating the figures...", -1);
}

// ------------------------------------------------------------------ widget chooser (overlay)
static lv_obj_t* wc_ov = nullptr;
static void build_attention();
static void build_sections();
static void wc_close(lv_event_t* e) { (void)e; if (wc_ov) { lv_obj_delete(wc_ov); wc_ov = nullptr; } }
static void wc_switch_cb(lv_event_t* e) {
  int w = (int)(intptr_t) lv_event_get_user_data(e);
  lv_obj_t* sw = (lv_obj_t*) lv_event_get_target(e);
  if (lv_obj_has_state(sw, LV_STATE_CHECKED)) w_mask |= 1u << w; else w_mask &= ~(1u << w);
  prefs_save();
  build_attention();
  build_sections();
  refresh_home();
}
static void wc_open(lv_event_t* e) {
  (void)e;
  if (wc_ov) lv_obj_delete(wc_ov);
  wc_ov = box(lv_layer_top(), SW, SH, C_BG);
  lv_obj_add_flag(wc_ov, LV_OBJ_FLAG_CLICKABLE);
  header(wc_ov, "Choose what Home shows", wc_close, nullptr, nullptr, nullptr);
  lv_obj_t* list = scroll_list(wc_ov, SW, SH - 34);
  lv_obj_set_pos(list, 0, 34);
  int rh = lh(&ms_font_13) * 2 + 10; if (rh < 44) rh = 44;   // long names wrap to two lines at Large text
  for (int k = 0; k < W_COUNT; k++) {
    int i = W_ORDER[k];
    lv_obj_t* r = box(list, SW, rh, NONE);
    lv_obj_set_style_border_side(r, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_color(r, C(C_SURF_HI), 0);
    lv_obj_set_style_border_width(r, 1, 0);
    lv_obj_t* l = label(r, &ms_font_13, C_TEXT, W_NAMES[i]);
    lv_obj_set_width(l, SW - 86); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);   // one or two lines
    lv_obj_align(l, LV_ALIGN_LEFT_MID, 10, 0);
    lv_obj_t* sw = lv_switch_create(r);
    lv_obj_set_size(sw, 52, 30);
    lv_obj_align(sw, LV_ALIGN_RIGHT_MID, -10, 0);
    lv_obj_set_style_bg_color(sw, C(C_ACCENT), LV_PART_INDICATOR | LV_STATE_CHECKED);
    if (shown(i)) lv_obj_add_state(sw, LV_STATE_CHECKED);
    lv_obj_add_event_cb(sw, wc_switch_cb, LV_EVENT_VALUE_CHANGED, (void*)(intptr_t)i);
  }
  lv_obj_t* note = label(list, &ms_font_11, C_MUTED, "Saved on the radio. Turn the radio to see Home in the other orientation.");
  lv_obj_set_width(note, SW - 20); lv_label_set_long_mode(note, LV_LABEL_LONG_WRAP); lv_obj_set_style_pad_all(note, 10, 0);
}

// ------------------------------------------------------------------ header
static void build_header() {
  int iw = SW - 12, l11 = lh(&ms_font_11), l13 = lh(&ms_font_13), l22 = lh(&ms_font_22c);
  int tw = lv_text_get_width("00:00", 5, &ms_font_22c, 0);
  if (!portrait()) {
    // the clock on the left, three short lines beside it (two full rows of tiles stay in view)
    int h = 3 * l11 + 10; if (h < l22 + 8) h = l22 + 8;
    lv_obj_t* k = card(h_body, iw, h);
    hh_time = label(k, &ms_font_22c, C_TEXT, "--:--");
    lv_obj_align(hh_time, LV_ALIGN_LEFT_MID, 8, 0);
    int x = 8 + tw + 10, w = iw - x - 8, y = (h - 2 - 3 * l11) / 2;
    hh_l1 = line(k, &ms_font_11, C_TEXT, x, y, w);
    hh_l2 = line(k, &ms_font_11, C_MUTED, x, y + l11, w);
    hh_l3 = line(k, &ms_font_11, C_MUTED, x, y + 2 * l11, w);
    hh_l3_w = w;
  } else {
    // the clock and the date / battery on one row, the place and the links under it
    lv_obj_t* k = card(h_body, iw, 2 + l22 + 2 * l11 + 6);
    hh_time = label(k, &ms_font_22c, C_TEXT, "--:--");
    lv_obj_set_pos(hh_time, 8, 1);
    int x = 8 + tw + 8, w = iw - x - 10;
    hh_l1 = line(k, &ms_font_13, C_TEXT, x, 1 + (l22 - l13) / 2, w);
    lv_obj_set_style_text_align(hh_l1, LV_TEXT_ALIGN_RIGHT, 0);
    hh_l2 = line(k, &ms_font_11, C_MUTED, 9, 2 + l22, iw - 18);
    hh_l3 = line(k, &ms_font_11, C_MUTED, 9, 2 + l22 + l11, iw - 18);
    hh_l3_w = iw - 18;
  }
}

// ------------------------------------------------------------------ attention row
static void att_unread_cb(lv_event_t* e) { (void)e; if (a_kind >= 0) open_thread(a_kind, a_key, a_name); else showPage(P_CHATS); }
static void att_new_cb(lv_event_t* e) { (void)e; open_discover(P_HOME); }

static lv_obj_t* att_tile(lv_obj_t* row, int w, int h, const char* cap, lv_obj_t** val, lv_event_cb_t cb, void* ud) {
  lv_obj_t* t = card(row, w, h);
  pressable(t);
  lv_obj_add_event_cb(t, cb, LV_EVENT_CLICKED, ud);
  lv_obj_t* c = line(t, &ms_font_11, C_MUTED, 7, 3, w - 14);
  lv_label_set_text(c, cap);
  *val = line(t, &ms_font_15b, C_TEXT, 7, 3 + lh(&ms_font_11), w - 14);
  return c;
}

static void build_attention() {
  lv_obj_clean(h_att);
  a_unread = a_age = a_prev = a_heard = a_new = a_drive = a_drive_cap = nullptr;
  if (!shown(W_COUNTS)) { lv_obj_add_flag(h_att, LV_OBJ_FLAG_HIDDEN); return; }
  lv_obj_remove_flag(h_att, LV_OBJ_FLAG_HIDDEN);
  int iw = SW - 12, l11 = lh(&ms_font_11), l13 = lh(&ms_font_13), l15 = lh(&ms_font_15b);
  // unread: count, and the newest unread message (else the newest message) with its age; tap opens that chat
  lv_obj_t* u = card(h_att, iw, 3 + l13 + l11 + 5);
  pressable(u);
  lv_obj_add_event_cb(u, att_unread_cb, LV_EVENT_CLICKED, nullptr);
  int aw = lv_text_get_width("59m", 3, &ms_font_11, 0) + 6;
  a_unread = line(u, &ms_font_13, C_TEXT, 8, 2, iw - 18 - aw);
  a_age = line(u, &ms_font_11, C_MUTED, iw - 10 - aw, 2 + (l13 - l11) / 2, aw);
  lv_obj_set_style_text_align(a_age, LV_TEXT_ALIGN_RIGHT, 0);
  a_prev = line(u, &ms_font_11, C_MUTED, 8, 2 + l13, iw - 18);
  // heard in the last hour | new repeaters | drive
  int th = 3 + l11 + l15 + 5;
  lv_obj_t* row = box(h_att, iw, th, NONE);
  flex(row, LV_FLEX_FLOW_ROW, 6);
  int tw = (iw - 12) / 3;
  att_tile(row, tw, th, "Heard 1 h", &a_heard, nav_cb, (void*)(intptr_t)P_NODES);
  att_tile(row, tw, th, portrait() ? "New rptrs" : "New repeaters", &a_new, att_new_cb, nullptr);
  a_drive_cap = att_tile(row, tw, th, "Drive", &a_drive, nav_cb, (void*)(intptr_t)P_MAP);
}

// ------------------------------------------------------------------ detail sections
static void build_sections() {
  lv_obj_clean(h_sect);
  h_time = h_date = h_near = h_name = h_preset = h_chip_lbl = h_wifi = nullptr;
  h_last_peer = h_last_text = h_last_when = nullptr;
  h_lh_when = h_lh_name = h_lh_sub = h_gps_cap = h_gps = h_batt = nullptr;
  h_chart = h_chart_cap = h_chart_foot = nullptr; h_ser = nullptr; h_chip[0] = h_chip[1] = h_chip[2] = nullptr;
  h_net_title = h_net_l1 = h_net_l2 = h_net_foot = nullptr;
  chart_seen = 0xFFFFFFFF; h_clock_ok = -1;
  int iw = SW - 12, l11 = lh(&ms_font_11), l13 = lh(&ms_font_13), l15 = lh(&ms_font_15b);
  bool pt = portrait();

  for (int k = 0; k < W_COUNT; k++) {
    switch (W_ORDER[k]) {
      case W_LASTMSG: if (shown(W_LASTMSG)) text_card(h_sect, iw, P_CHATS, &h_last_when, &h_last_peer, &h_last_text, "Last message"); break;
      case W_HEARD: if (shown(W_HEARD)) text_card(h_sect, iw, P_NODES, &h_lh_when, &h_lh_name, &h_lh_sub, "Last node heard"); break;
      case W_GPSBATT: if (shown(W_GPSBATT)) text_card(h_sect, iw, P_GPS, &h_gps_cap, &h_gps, &h_batt, "GPS"); break;
      case W_RADIO: {
        if (!shown(W_RADIO)) break;
        int body = 3 + l15 + 2 * l11 + 5;
        lv_obj_t* id = card(h_sect, iw, pt ? body + 30 : (body < 34 ? 34 : body));
        pressable(id);
        lv_obj_add_event_cb(id, nav_cb, LV_EVENT_CLICKED, (void*)(intptr_t)P_RADIO);
        int w = pt ? iw - 18 : iw - 140;
        h_preset_w = w;
        h_name = line(id, &ms_font_15b, C_TEXT, 10, 2, w);
        h_preset = line(id, &ms_font_11, C_MUTED, 10, 2 + l15, w);
        h_wifi = line(id, &ms_font_11, C_MUTED, 10, 2 + l15 + l11, w);
        lv_obj_t* chip = box(id, 118, 24, C_ACCENT_CT, 12);
        if (pt) lv_obj_align(chip, LV_ALIGN_BOTTOM_LEFT, 8, -4); else lv_obj_align(chip, LV_ALIGN_RIGHT_MID, -8, 0);
        h_chip_lbl = label(chip, &ms_font_11, C_ON_ACCENT_CT, "");
        lv_obj_center(h_chip_lbl);
        break;
      }
      case W_CHART: {
        if (!shown(W_CHART)) break;
        lv_obj_t* k2 = card(h_sect, iw, 38 + 64 + l11 + 6);
        h_chart_cap = line(k2, &ms_font_11, C_MUTED, 9, 3 + (30 - l11) / 2, iw - 18 - 3 * 47);
        static const char* CH[3] = { "Temp", "hPa", "Batt" };
        for (int i = 0; i < 3; i++) {
          h_chip[i] = button(k2, 44, 30, C_SURF_HI, C_MUTED, CH[i], chip_cb, (void*)(intptr_t)i);
          lv_obj_set_style_radius(h_chip[i], 15, 0);
          lv_obj_align(h_chip[i], LV_ALIGN_TOP_RIGHT, -4 - (2 - i) * 47, 3);
        }
        h_chart = lv_chart_create(k2);
        lv_obj_set_size(h_chart, iw - 16, 64);
        lv_obj_align(h_chart, LV_ALIGN_TOP_LEFT, 8, 37);
        lv_obj_remove_flag(h_chart, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_bg_opa(h_chart, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(h_chart, 0, 0);
        lv_obj_set_style_pad_all(h_chart, 2, 0);
        lv_obj_set_style_line_color(h_chart, C(C_OUTLINE_V), LV_PART_MAIN);
        lv_obj_set_style_size(h_chart, 0, 0, LV_PART_INDICATOR);    // no point markers
        lv_obj_set_style_line_width(h_chart, 2, LV_PART_ITEMS);
        lv_chart_set_type(h_chart, LV_CHART_TYPE_LINE);
        lv_chart_set_div_line_count(h_chart, 3, 0);
        lv_chart_set_point_count(h_chart, MSSensorLog::CAP);
        lv_chart_set_update_mode(h_chart, LV_CHART_UPDATE_MODE_SHIFT);
        h_ser = lv_chart_add_series(h_chart, C(C_ACCENT), LV_CHART_AXIS_PRIMARY_Y);
        h_chart_foot = line(k2, &ms_font_11, C_MUTED, 9, 38 + 64 + 1, iw - 18);
        break;
      }
      case W_NET: {
        if (!shown(W_NET)) break;
        lv_obj_t* k2 = card(h_sect, iw, 3 + l13 + 3 * l11 + 5);
        pressable(k2);
        lv_obj_add_event_cb(k2, net_cb, LV_EVENT_CLICKED, nullptr);
        h_net_title = line(k2, &ms_font_13, C_ACCENT, 9, 2, iw - 18);
        lv_label_set_text(h_net_title, "MeshSonar");
        h_net_l1 = line(k2, &ms_font_11, C_TEXT, 9, 2 + l13, iw - 18);
        h_net_l2 = line(k2, &ms_font_11, C_TEXT, 9, 2 + l13 + l11, iw - 18);
        h_net_foot = line(k2, &ms_font_11, C_MUTED, 9, 2 + l13 + 2 * l11, iw - 18);
        break;
      }
      case W_CLOCK: {
        if (!shown(W_CLOCK)) break;
        // the big clock with the date and the nearest place beside it (landscape) or the date beside and the place
        // under it (portrait); x from the measured clock width, so the date never runs into the digits
        int l52 = lh(&ms_font_52c), tw = lv_text_get_width("00:00", 5, &ms_font_52c, 0);
        int x = 8 + tw + 10, w = iw - x - 8;
        int top = l52 > 2 * l15 ? l52 : 2 * l15;   // portrait: the clock or the two date lines, whichever is taller
        lv_obj_t* k2 = card(h_sect, iw, pt ? top + l11 + 8 : l52 + 6);
        h_time = label(k2, &ms_font_52c, C_TEXT, "00:00");
        lv_obj_set_pos(h_time, 8, 1);
        if (!pt) {
          int y = (l52 + 4 - l15 - l11) / 2;
          h_date = line(k2, &ms_font_15b, C_TEXT, x, y, w);
          h_near = line(k2, &ms_font_11, C_MUTED, x, y + l15, w);
        } else {
          h_date = label(k2, &ms_font_15b, C_TEXT, "");   // two lines: weekday / month and day
          lv_obj_set_size(h_date, w, 2 * l15); lv_label_set_long_mode(h_date, LV_LABEL_LONG_DOT);
          lv_obj_set_pos(h_date, x, (l52 - 2 * l15) / 2 > 0 ? (l52 - 2 * l15) / 2 : 0);
          h_near = line(k2, &ms_font_11, C_MUTED, 9, top + 2, iw - 18);
        }
        break;
      }
      default: break;
    }
  }
  button(h_sect, iw, 34, C_SURF_HI, C_TEXT, LV_SYMBOL_SETTINGS "  Choose what Home shows", wc_open, nullptr);
  if (w_mask == 0) {
    lv_obj_t* l = label(h_sect, &ms_font_13, C_MUTED, "Every Home section is hidden. Tap the button above to show some again.");
    lv_obj_set_width(l, iw); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
  }
}

// ------------------------------------------------------------------ launcher: tiles, app tiles
static char h_run_id[11];
static void app_run_async(void* ud) { (void)ud; MSApps::run(h_run_id); }
static void app_tile_cb(lv_event_t* e) {
  int i = (int)(intptr_t) lv_event_get_user_data(e);
  if (i < 0 || i >= H_MAX_APPS || !MSApps::find(h_app_id[i])) return;
  const MSApps::Info* cur = MSApps::current();
  if (!(MSApps::running() && cur && !strcmp(cur->id, h_app_id[i]))) {
    strlcpy(h_run_id, h_app_id[i], sizeof(h_run_id));
    lv_async_call(app_run_async, nullptr);   // start it from a timer, not inside this touch event (same as the Apps list)
  }
  showPage(P_APP);
}

static void build_app_tiles() {
  h_apps_seq = MSApps::changeSeq();
  lv_obj_clean(h_apps);
  int n = MSApps::count(); if (n > H_MAX_APPS) n = H_MAX_APPS;
  int w = tile_w(SW - 12);
  const MSApps::Info* cur = MSApps::running() ? MSApps::current() : nullptr;
  for (int i = 0; i < n; i++) {
    const MSApps::Info* in = MSApps::info(i);
    strlcpy(h_app_id[i], in->id, sizeof(h_app_id[i]));
    lv_obj_t* st = nullptr;
    bool icon_txt = in->icon[0] != 0;
    tile(h_apps, w, icon_txt ? in->icon : MSI_APPS, in->name, app_tile_cb, (void*)(intptr_t)i, &st, icon_txt ? &ms_font_15b : &ms_icons_22);
    bool on = cur && !strcmp(cur->id, in->id);
    tile_set_status(st, on ? "Running" : "Lua app", on);
  }
  if (n) { lv_obj_remove_flag(h_apps_cap, LV_OBJ_FLAG_HIDDEN); lv_obj_remove_flag(h_apps, LV_OBJ_FLAG_HIDDEN); }
  else { lv_obj_add_flag(h_apps_cap, LV_OBJ_FLAG_HIDDEN); lv_obj_add_flag(h_apps, LV_OBJ_FLAG_HIDDEN); }
}

static lv_obj_t* caption(lv_obj_t* parent, const char* t) {
  lv_obj_t* l = label(parent, &ms_font_11, C_MUTED, t);
  lv_obj_set_style_pad_left(l, 3, 0);
  lv_obj_set_style_pad_top(l, 2, 0);
  return l;
}

void build_home() {
  if (!prefs_loaded) prefs_load();
  if (wc_ov) { lv_obj_delete(wc_ov); wc_ov = nullptr; }   // the chooser was sized for the old orientation
  lv_obj_t* p = pages[P_HOME] = make_page(false);
  h_body = scroll_list(p, SW, CH());
  lv_obj_set_style_pad_all(h_body, 6, 0);
  lv_obj_set_style_pad_row(h_body, 6, 0);
  int iw = SW - 12;
  build_header();
  h_att = box(h_body, iw, LV_SIZE_CONTENT, NONE);
  flex(h_att, LV_FLEX_FLOW_COLUMN, 6, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  build_attention();
  // every screen as a tile
  lv_obj_t* grid = tile_grid(h_body, iw);
  int w = tile_w(iw);
  for (int i = 0; i < L_COUNT; i++)
    tile(grid, w, launch_icon(i), launch_name(i), launch_cb, (void*)(intptr_t)i, &h_tile_st[i], &ms_icons_22,
         i == L_SCREEN_OFF ? C_MUTED : i == L_FLOOD ? C_BEACON : C_ACCENT);
  h_apps_cap = caption(h_body, "Apps on this radio");
  h_apps = tile_grid(h_body, iw);
  build_app_tiles();
  caption(h_body, "Details");
  h_sect = box(h_body, iw, LV_SIZE_CONTENT, NONE);
  flex(h_sect, LV_FLEX_FLOW_COLUMN, 6, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  build_sections();
}

// ------------------------------------------------------------------ refresh
static AdvertPath* heard_buf = nullptr;   // PSRAM (16 x 110 bytes would be a lot of loop-task stack)
static const int HEARD_MAX = 16;
static int recently_heard() {
  if (!heard_buf) heard_buf = (AdvertPath*) heap_caps_calloc(HEARD_MAX, sizeof(AdvertPath), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return heard_buf ? the_mesh.getRecentlyHeard(heard_buf, HEARD_MAX) : 0;
}
static int heard_last_hour(const AdvertPath* ap, int n) {
  uint32_t now = rtc_clock.getCurrentTime();
  int c = 0;
  for (int i = 0; i < n; i++) if (ap[i].recv_timestamp && now - ap[i].recv_timestamp < 3600) c++;
  return c;
}

static void fmt_count(char* out, size_t n, int32_t v) {
  if (v < 0) { snprintf(out, n, "-"); return; }
  if (v >= 1000000) snprintf(out, n, "%ld,%03ld,%03ld", (long)(v / 1000000), (long)(v / 1000 % 1000), (long)(v % 1000));
  else if (v >= 1000) snprintf(out, n, "%ld,%03ld", (long)(v / 1000), (long)(v % 1000));
  else snprintf(out, n, "%ld", (long)v);
}

static void refresh_chart() {
  if (!h_chart) return;
  for (int i = 0; i < 3; i++) {
    lv_obj_set_style_bg_color(h_chip[i], C(i == chart_series ? C_ACCENT : C_SURF_HI), 0);
    lbl_color(lv_obj_get_child(h_chip[i], 0), i == chart_series ? C_ON_ACCENT : C_MUTED);
  }
  uint32_t key = MSSensorLog::seq() * 4 + chart_series;
  if (key == chart_seen) return;
  chart_seen = key;
  int n = MSSensorLog::count();
  int32_t mn = INT32_MAX, mx = INT32_MIN, last = 0; int have = 0; bool chip = false;
  uint8_t need = chart_series == 0 ? MSSensorLog::F_TEMP : chart_series == 1 ? MSSensorLog::F_PRESS : 0;
  lv_chart_set_all_value(h_chart, h_ser, LV_CHART_POINT_NONE);
  int32_t* ys = lv_chart_get_y_array(h_chart, h_ser);
  int off = MSSensorLog::CAP - n;   // newest at the right edge
  uint32_t now = rtc_clock.getCurrentTime();
  for (int i = 0; i < n; i++) {
    const MSSensorLog::Sample* s = MSSensorLog::at(i);
    if (now > 1700000000UL && s->ts > 1700000000UL && now - s->ts > 86400) continue;   // older than 24 h (radio was off a while)
    if (need && !(s->flags & need)) continue;
    if (!need && s->batt_mv == 0) continue;
    int32_t v = chart_series == 0 ? s->temp10 : chart_series == 1 ? s->press10 : s->batt_mv;
    if (chart_series == 0 && (s->flags & MSSensorLog::F_TEMP_CHIP)) chip = true;
    ys[off + i] = v; have++; last = v;
    if (v < mn) mn = v;
    if (v > mx) mx = v;
  }
  if (have) {
    int32_t pad = (mx - mn) / 8 + (chart_series == 2 ? 20 : 2);
    lv_chart_set_range(h_chart, LV_CHART_AXIS_PRIMARY_Y, mn - pad, mx + pad);
  }
  lv_chart_refresh(h_chart);
  char cap[64], foot[96];
  const char* what = chart_series == 0 ? (chip ? "Chip temperature" : "Temperature") : chart_series == 1 ? "Pressure" : "Battery";
  snprintf(cap, sizeof(cap), "%s, 24 h", what);
  lbl_set(h_chart_cap, cap);
  if (!have) snprintf(foot, sizeof(foot), n ? (chart_series == 1 ? "No pressure sensor on this radio" : "No readings yet") : "First reading about 20 s after start, then every 5 min");
  else if (chart_series == 0) snprintf(foot, sizeof(foot), "Now %.1f C (%.0f F) · low %.1f · high %.1f", last / 10.0f, last / 10.0f * 9 / 5 + 32, mn / 10.0f, mx / 10.0f);
  else if (chart_series == 1) snprintf(foot, sizeof(foot), "Now %.1f hPa · low %.1f · high %.1f", last / 10.0f, mn / 10.0f, mx / 10.0f);
  else snprintf(foot, sizeof(foot), "Now %.2f V · low %.2f · high %.2f", last / 1000.0f, mn / 1000.0f, mx / 1000.0f);
  lbl_set(h_chart_foot, foot);
}

static void refresh_net() {
  if (!h_net_title) return;
  const MSNetStats::Data& d = MSNetStats::data();
  char t[96], a[24], b[24], c2[24];
  if (d.slug[0]) snprintf(t, sizeof(t), "MeshSonar · %s", d.name); else snprintf(t, sizeof(t), "MeshSonar network");
  lbl_set(h_net_title, t);
  if (!d.fetched_at) {
    lbl_set(h_net_l1, MSWifi::connected() ? "Getting your region's live figures..." : "Live figures for your region appear here");
    lbl_set(h_net_l2, MSWifi::connected() ? "" : "when the radio is on Wi-Fi (More > Wi-Fi).");
    lbl_set(h_net_foot, MSNetStats::stateText());
    return;
  }
  fmt_count(a, sizeof(a), d.repeaters24h); fmt_count(b, sizeof(b), d.companions24h); fmt_count(c2, sizeof(c2), d.observers_online);
  snprintf(t, sizeof(t), "%s repeaters, %s companions active today · %s stations online", a, b, c2);
  lbl_set(h_net_l1, t);
  fmt_count(a, sizeof(a), d.packets24h); fmt_count(b, sizeof(b), d.packets_hour); fmt_count(c2, sizeof(c2), d.messages24h);
  snprintf(t, sizeof(t), "%s packets in 24 h · %s last hour · %s channel messages", a, b, c2);
  lbl_set(h_net_l2, t);
  char age[12]; fmt_age(age, sizeof(age), d.fetched_at);
  const char* st = MSNetStats::stateText();
  if (strcmp(st, "Updated") == 0 || strcmp(st, "Saved figures") == 0) snprintf(t, sizeof(t), "Updated %s ago · tap to update", age);
  else snprintf(t, sizeof(t), "From %s ago · %s", age, st);
  lbl_set(h_net_foot, t);
}

static const char* no_position_text() {
  NodePrefs* pr = T->prefs();
  LocationProvider* lp = T->sensors() ? T->sensors()->getLocationProvider() : nullptr;
  if (pr->gps_enabled && lp) return "No position yet: GPS searching";
  return "No position: turn on GPS or set one in GPS settings";
}

static MSConv* conv_buf = nullptr;   // PSRAM
static const int CONV_MAX = 40;

static void refresh_attention(int nheard) {
  if (!a_unread) return;
  char buf[200], age[12];
  if (!conv_buf) conv_buf = (MSConv*) heap_caps_calloc(CONV_MAX, sizeof(MSConv), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  int n = conv_buf ? T->conversations(conv_buf, CONV_MAX, false) : 0, dm = 0, ch = 0, fi = -1;
  for (int i = 0; i < n; i++) {
    if (conv_buf[i].unread && fi < 0) fi = i;   // newest first
    if (conv_buf[i].kind == 1) ch += conv_buf[i].unread; else dm += conv_buf[i].unread;
  }
  if (dm + ch) {
    if (dm && ch) snprintf(buf, sizeof(buf), "%d unread · %d direct", dm + ch, dm);
    else snprintf(buf, sizeof(buf), "%d unread %s", dm + ch, dm ? (dm == 1 ? "direct message" : "direct messages") : (ch == 1 ? "channel message" : "channel messages"));
    lbl_set(a_unread, buf); lbl_color(a_unread, C_ACCENT);
  } else { lbl_set(a_unread, "No unread messages"); lbl_color(a_unread, C_TEXT); }
  int pi = fi >= 0 ? fi : (n ? 0 : -1);   // newest unread, else the newest conversation
  if (pi >= 0) {
    const MSConv& c = conv_buf[pi];
    snprintf(buf, sizeof(buf), "%s%s: %s", fi < 0 ? "Last · " : "", c.name, c.last[0] ? c.last : "...");
    lbl_set(a_prev, buf);
    fmt_age(age, sizeof(age), c.ts); lbl_set(a_age, c.ts ? age : "");
  } else { lbl_set(a_prev, "Messages show here"); lbl_set(a_age, ""); }
  if (fi >= 0) { a_kind = conv_buf[fi].kind; memcpy(a_key, conv_buf[fi].key, 6); strlcpy(a_name, conv_buf[fi].name, sizeof(a_name)); }
  else a_kind = -1;

  int hh = heard_last_hour(heard_buf, nheard);
  snprintf(buf, sizeof(buf), "%d%s", hh, hh >= HEARD_MAX ? "+" : "");   // MeshCore's recently-heard list holds 16
  lbl_set(a_heard, buf); lbl_color(a_heard, hh ? C_GOOD : C_MUTED);

  int nw = discover_new_count();
  snprintf(buf, sizeof(buf), "%d", nw);
  lbl_set(a_new, buf); lbl_color(a_new, nw ? C_ACCENT : C_MUTED);

  MSDrive::State ds = MSDrive::state();
  if (ds == MSDrive::IDLE) { lbl_set(a_drive_cap, "Drive"); lbl_set(a_drive, "Off"); lbl_color(a_drive, C_MUTED); }
  else {
    MSDrive::Stats st; MSDrive::stats(st);
    snprintf(buf, sizeof(buf), "%s · %lu pings", ds == MSDrive::PAUSED ? "Paused" : "Driving", (unsigned long)st.pings);
    lbl_set(a_drive_cap, buf);
    snprintf(buf, sizeof(buf), "%u%% heard", (unsigned)st.heard_pct);
    lbl_set(a_drive, buf); lbl_color(a_drive, ds == MSDrive::PAUSED ? C_BEACON : C_HEARD);
  }
}

static void refresh_sections(int nheard) {
  char buf[200];
  NodePrefs* pr = T->prefs();
  if (h_time) {
    uint32_t now = rtc_clock.getCurrentTime();
    bool ok = now > 1700000000UL;
    if (h_clock_ok != (int)ok) {   // re-lay out only when the clock becomes set / unset
      h_clock_ok = ok;
      if (ok) {
        lv_obj_remove_flag(h_time, LV_OBJ_FLAG_HIDDEN);
        int x = 8 + lv_text_get_width("00:00", 5, &ms_font_52c, 0) + 10;
        lv_obj_set_x(h_date, x); lv_obj_set_width(h_date, SW - 12 - x - 8);
        if (!portrait()) { lv_obj_set_x(h_near, x); lv_obj_set_width(h_near, SW - 12 - x - 8); }
      } else {   // the big font only has digits: show the words in the date line instead
        lv_obj_add_flag(h_time, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_x(h_date, 9); lv_obj_set_width(h_date, SW - 12 - 18);
        if (!portrait()) { lv_obj_set_x(h_near, 9); lv_obj_set_width(h_near, SW - 12 - 18); }
      }
    }
    if (ok) {
      time_t tt = now; struct tm lt; localtime_r(&tt, &lt);
      snprintf(buf, sizeof(buf), "%02d:%02d", lt.tm_hour, lt.tm_min);
      lbl_set(h_time, buf);
      strftime(buf, sizeof(buf), portrait() ? "%a\n%b %d" : "%a %b %d", &lt);
      lbl_set(h_date, buf);
    } else lbl_set(h_date, "Clock not set");
    lbl_set(h_near, near_text[0] ? near_text : no_position_text());
  }
  if (h_name) {
    lbl_set(h_name, pr->node_name);
    snprintf(buf, sizeof(buf), "%.3f MHz · SF%d · BW%g · CR%d · %d dBm", pr->freq, pr->sf, pr->bw, pr->cr, pr->tx_power_dbm);
    app_home_preset(h_preset, buf);   // alternates with the running Lua app's home line
    lv_obj_set_size(h_preset, h_preset_w, lh(&ms_font_11));
    snprintf(buf, sizeof(buf), "Wi-Fi: %s", MSWifi::enabled() ? MSWifi::stateText() : "off");
    lbl_set(h_wifi, buf);
    if (T->appConnected()) lbl_set(h_chip_lbl, LV_SYMBOL_BLUETOOTH " App connected");
    else if (T->bleOn()) { snprintf(buf, sizeof(buf), "BLE PIN %06u", (unsigned)the_mesh.getBLEPin()); lbl_set(h_chip_lbl, buf); }
    else lbl_set(h_chip_lbl, "Bluetooth off");
  }
  if (h_last_peer) {
    const MSMessage* m = nullptr;
    for (int i = T->messageCount() - 1; i >= 0; i--) {   // newest chat message (not commands or notes)
      const MSMessage* x = T->message(i);
      if (!(x->flags & 1) && (x->kind == MK_DM_IN || x->kind == MK_DM_OUT || x->kind == MK_CH_IN || x->kind == MK_CH_OUT || x->kind == MK_ROOM_IN)) { m = x; break; }
    }
    if (m) {
      char age[12]; fmt_age(age, sizeof(age), m->ts);
      snprintf(buf, sizeof(buf), "Last message · %s ago", age); lbl_set(h_last_when, buf);
      if (m->kind == MK_CH_IN && m->sender[0]) snprintf(buf, sizeof(buf), "%s · %s", m->peer, m->sender);
      else snprintf(buf, sizeof(buf), "%s%s", (m->kind == MK_DM_OUT || m->kind == MK_CH_OUT) ? "You to " : "", m->peer);
      lbl_set(h_last_peer, buf);
      lbl_set(h_last_text, m->text);
    } else { lbl_set(h_last_when, "Last message"); lbl_set(h_last_peer, "No messages yet"); lbl_set(h_last_text, ""); }
  }
  if (h_lh_name) {
    AdvertPath* ap = heard_buf;
    int n = nheard, bi = -1;
    for (int i = 0; i < n; i++) if (ap[i].name[0] && (bi < 0 || ap[i].recv_timestamp > ap[bi].recv_timestamp)) bi = i;
    if (bi >= 0) {
      char age[12]; fmt_age(age, sizeof(age), ap[bi].recv_timestamp);
      snprintf(buf, sizeof(buf), "Last node heard · %s ago", age); lbl_set(h_lh_when, buf);
      lbl_set(h_lh_name, ap[bi].name);
      ContactInfo* c = the_mesh.lookupContactByPubKey(ap[bi].pubkey_prefix, 6);
      int hops = ap[bi].path_len & 63;
      char hb[16];
      if (hops == 0) snprintf(hb, sizeof(hb), "direct"); else snprintf(hb, sizeof(hb), "%d hop%s", hops, hops == 1 ? "" : "s");
      snprintf(buf, sizeof(buf), "%s · %s · %02X%02X%02X", c ? type_name(c->type) : "Not in contacts", hb,
               ap[bi].pubkey_prefix[0], ap[bi].pubkey_prefix[1], ap[bi].pubkey_prefix[2]);
      lbl_set(h_lh_sub, buf);
    } else { lbl_set(h_lh_when, "Last node heard"); lbl_set(h_lh_name, "Nothing heard yet"); lbl_set(h_lh_sub, "Adverts from nearby nodes show here"); }
  }
  if (h_gps) {
    LocationProvider* lp = T->sensors() ? T->sensors()->getLocationProvider() : nullptr;
    if (!pr->gps_enabled || !lp) lbl_set(h_gps_cap, "GPS off");
    else if (lp->isValid()) { snprintf(buf, sizeof(buf), "GPS fix · %ld satellites", lp->satellitesCount()); lbl_set(h_gps_cap, buf); }
    else { snprintf(buf, sizeof(buf), "GPS searching · %ld satellites seen", lp->satellitesCount()); lbl_set(h_gps_cap, buf); }
    double la, lo;
    if (lp && pr->gps_enabled && lp->isValid()) snprintf(buf, sizeof(buf), "%.5f, %.5f", lp->getLatitude() / 1e6, lp->getLongitude() / 1e6);
    else if (my_position(la, lo)) snprintf(buf, sizeof(buf), "Advert position %.4f, %.4f", la, lo);
    else snprintf(buf, sizeof(buf), "No position");
    lbl_set(h_gps, buf);
    snprintf(buf, sizeof(buf), "Battery %d%% · %.2f V", batt_pct(), T->board()->getBattMilliVolts() / 1000.0f);
    lbl_set(h_batt, buf);
  }
  refresh_chart();
  refresh_net();
}

static void refresh_header() {
  char buf[128], part[24];
  NodePrefs* pr = T->prefs();
  uint32_t now = rtc_clock.getCurrentTime();
  int bp = batt_pct();
  const char* bs = bp > 80 ? LV_SYMBOL_BATTERY_FULL : bp > 55 ? LV_SYMBOL_BATTERY_3 : bp > 30 ? LV_SYMBOL_BATTERY_2 : bp > 10 ? LV_SYMBOL_BATTERY_1 : LV_SYMBOL_BATTERY_EMPTY;
  char date[24] = "Clock not set";
  if (now > 1700000000UL) {
    time_t tt = now; struct tm lt; localtime_r(&tt, &lt);
    snprintf(part, sizeof(part), "%02d:%02d", lt.tm_hour, lt.tm_min);
    strftime(date, sizeof(date), "%a %b %d", &lt);
  } else snprintf(part, sizeof(part), "--:--");
  lbl_set(hh_time, part);
  snprintf(buf, sizeof(buf), "%s · %s %d%%", date, bs, bp);
  lbl_set(hh_l1, buf);
  lbl_color(hh_l1, bp <= 15 ? C_DANGER : C_TEXT);
  lbl_set(hh_l2, near_text[0] ? near_text : no_position_text());
  // links: GPS, Wi-Fi, uplink, phone app (and unread when the attention row is hidden), alternating with the app line
  int o = 0;
  buf[0] = 0;
  if (!a_unread) { int u = T->unread(); if (u) o += snprintf(buf + o, sizeof(buf) - o, "%d unread · ", u); }
  LocationProvider* lp = T->sensors() ? T->sensors()->getLocationProvider() : nullptr;
  o += snprintf(buf + o, sizeof(buf) - o, "%s", !pr->gps_enabled || !lp ? "GPS off" : lp->isValid() ? "GPS fix" : "GPS searching");
  if (MSWifi::connected()) o += snprintf(buf + o, sizeof(buf) - o, " · Wi-Fi %s", MSWifi::ssid());
  else o += snprintf(buf + o, sizeof(buf) - o, " · Wi-Fi %s", MSWifi::enabled() ? "on" : "off");
  if (o < (int)sizeof(buf)) {
    if (MSUplink::shareOn()) o += snprintf(buf + o, sizeof(buf) - o, " · Uplink %s", MSUplink::mqttConnected() ? "sharing" : "waiting");
    else o += snprintf(buf + o, sizeof(buf) - o, " · Uplink off%s", MSUplink::captureOn() ? " (logging)" : "");
  }
  if (T->appConnected() && o < (int)sizeof(buf)) snprintf(buf + o, sizeof(buf) - o, " · App connected");
  app_home_preset(hh_l3, buf);   // sizes the label for the Radio card: put the header size back
  lv_obj_set_size(hh_l3, hh_l3_w, lh(&ms_font_11));
}

void refresh_home() {
  if (!h_body) return;
  int nheard = (a_unread || h_lh_name) ? recently_heard() : 0;
  refresh_header();
  refresh_attention(nheard);
  char st[40]; bool hot;
  for (int i = 0; i < L_COUNT; i++) { launch_status(i, st, sizeof(st), &hot); tile_set_status(h_tile_st[i], st, hot); }
  if (MSApps::changeSeq() != h_apps_seq) build_app_tiles();
  refresh_sections(nheard);
}

// ------------------------------------------------------------------ background work
static void update_near(double lat, double lon) {
  const char *nm, *st; float km;
  if (!MSPlaces::nearest(lat, lon, &nm, &st, &km)) { near_text[0] = 0; return; }
  if (km < 3) snprintf(near_text, sizeof(near_text), "In %s, %s", nm, st);
  else if (km < 200) snprintf(near_text, sizeof(near_text), "Near %s, %s · %.0f km", nm, st, km);
  else snprintf(near_text, sizeof(near_text), "No listed US place within 200 km");
}

void home_loop() {
  static bool started = false; static uint32_t next_pos = 0;
  if (!started) { started = true; if (!prefs_loaded) prefs_load(); MSSensorLog::begin(T->sensors(), T->board()); }
  MSSensorLog::loop();
  uint32_t now = millis();
  if ((int32_t)(now - next_pos) >= 0) {
    next_pos = now + 10000;
    double la, lo;
    bool ok = my_position(la, lo);
    MSNetStats::setPosition(ok, la, lo);
    if (ok && (fabs(la - near_lat) > 0.005 || fabs(lo - near_lon) > 0.005)) { near_lat = la; near_lon = lo; update_near(la, lo); }
    if (!ok) near_text[0] = 0, near_lat = near_lon = 1000;
  }
  MSNetStats::loop();
}

// ------------------------------------------------------------------ console
bool home_console(const char* cmd, const char* arg) {
  if (strcmp(cmd, "home") == 0) {
    Serial.printf("HOME mask=0x%02X chart=%d near=\"%s\"\n", (unsigned)w_mask, chart_series, near_text);
    int n = MSSensorLog::count();
    const MSSensorLog::Sample* s = MSSensorLog::at(n - 1);
    if (s) Serial.printf("HOME sensors %d samples, last ts=%lu temp=%.1f%s press=%.1f batt=%umV flags=%u\n", n, (unsigned long)s->ts, s->temp10 / 10.0f,
                         (s->flags & MSSensorLog::F_TEMP_CHIP) ? "(chip)" : "", s->press10 / 10.0f, s->batt_mv, s->flags);
    else Serial.println("HOME sensors 0 samples");
    const MSNetStats::Data& d = MSNetStats::data();
    Serial.printf("HOME net state=\"%s\" region=%s code=%s name=\"%s\" fetched=%lu rpt24=%ld comp24=%ld room24=%ld rpt_total=%ld obs=%ld pk24=%ld pk1h=%ld msg24=%ld\n",
                  MSNetStats::stateText(), d.slug, d.code, d.name, (unsigned long)d.fetched_at, (long)d.repeaters24h, (long)d.companions24h, (long)d.rooms24h,
                  (long)d.repeaters_total, (long)d.observers_online, (long)d.packets24h, (long)d.packets_hour, (long)d.messages24h);
    return true;
  }
  if (strcmp(cmd, "homeshow") == 0 && arg) {   // homeshow <hex mask>: bit 0 big clock, 2 attention row ... 7 network
    w_mask = strtoul(arg, nullptr, 16) & ((1u << W_COUNT) - 1);
    prefs_save();
    if (h_sect) { build_attention(); build_sections(); refresh_home(); }
    Serial.printf("OK home mask 0x%02X\n", (unsigned)w_mask);
    return true;
  }
  if (strcmp(cmd, "sense") == 0) {
    MSSensorLog::sampleNow();
    const MSSensorLog::Sample* s = MSSensorLog::at(MSSensorLog::count() - 1);
    if (s) Serial.printf("OK sample %d: temp=%.1f press=%.1f batt=%umV flags=%u\n", MSSensorLog::count(), s->temp10 / 10.0f, s->press10 / 10.0f, s->batt_mv, s->flags);
    return true;
  }
  if (strcmp(cmd, "sensehist") == 0) {
    int n = MSSensorLog::count();
    for (int i = n > 24 ? n - 24 : 0; i < n; i++) { const MSSensorLog::Sample* s = MSSensorLog::at(i); Serial.printf("SENS %d ts=%lu t=%.1f p=%.1f b=%u f=%u\n", i, (unsigned long)s->ts, s->temp10 / 10.0f, s->press10 / 10.0f, s->batt_mv, s->flags); }
    Serial.printf("SENS %d total\n", n);
    return true;
  }
  if (strcmp(cmd, "near") == 0 && arg) {   // near <lat> <lon>
    double la = 0, lo = 0;
    if (sscanf(arg, "%lf %lf", &la, &lo) != 2) { Serial.println("ERR near <lat> <lon>"); return true; }
    const char *nm, *st; float km;
    if (MSPlaces::nearest(la, lo, &nm, &st, &km)) Serial.printf("NEAR %s, %s %.1f km (%d places)\n", nm, st, km, MSPlaces::count());
    else Serial.println("NEAR none");
    return true;
  }
  if (strcmp(cmd, "net") == 0) {   // net | net refresh | net region
    if (arg && strcmp(arg, "region") == 0) { MSNetStats::forgetRegion(); Serial.println("OK region will be picked again"); }
    else if (arg && strcmp(arg, "refresh") == 0) { MSNetStats::refreshNow(); Serial.println("OK refresh queued"); }
    else Serial.printf("NET %s busy=%d\n", MSNetStats::stateText(), MSNetStats::busy());
    return true;
  }
  return false;
}

bool consoleExtra(const char* cmd, const char* arg) { return home_console(cmd, arg) || tile_console(cmd, arg) || chat_console(cmd, arg); }

}  // namespace MSUI
