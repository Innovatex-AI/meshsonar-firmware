// Home page (launcher): a compact status header (clock, battery, radio, the running Lua app's line, unread, GPS, Wi-Fi,
// uplink), a grid of large tiles for every screen (MSUITools.cpp launcher entries) and one tile per installed Lua app,
// then the Status sections below: clock and nearest place, radio and Bluetooth state, unread / heard / contact counts, last message, last node
// heard, GPS fix and battery, a 24-hour chart of this radio's own sensors, and the MeshSonar region's live figures (Wi-Fi).
// Every section can be shown or hidden ("Choose what Home shows"); the choice is saved in NVS "mshome".
#include "MSUIPriv.h"
#include "MSIcons.h"
#include "MSHomeData.h"
#include "MSNetStats.h"
#include "MSWifi.h"
#include "MSUplink.h"
#include "lua/MSApps.h"
#include <Preferences.h>
#include <time.h>
#include <math.h>
#include <esp_heap_caps.h>

namespace MSUI {

enum { W_CLOCK, W_RADIO, W_COUNTS, W_LASTMSG, W_HEARD, W_GPSBATT, W_CHART, W_NET, W_COUNT };
static const char* W_NAMES[W_COUNT] = { "Clock and nearest place", "Radio and Bluetooth", "Unread, heard and contacts", "Last message",
                                        "Last node heard", "GPS and battery", "Sensor chart, last 24 hours", "MeshSonar network (Wi-Fi)" };
static uint32_t w_mask = (1u << W_COUNT) - 1;
static int chart_series = 0;   // 0 temperature, 1 pressure, 2 battery
static bool prefs_loaded = false;

static lv_obj_t* h_body;        // the scrolling page
static lv_obj_t* h_sect;        // the Status sections (rebuilt by the chooser)
static lv_obj_t *hh_time, *hh_right, *hh_l2, *hh_l3;   // the header
static lv_obj_t* h_tile_st[L_COUNT];
static lv_obj_t *h_apps_cap, *h_apps;                  // one tile per installed Lua app
static uint32_t h_apps_seq = 0xFFFFFFFF;
static const int H_MAX_APPS = 12;
static char h_app_id[H_MAX_APPS][11];
static lv_obj_t *h_time, *h_date, *h_near;
static lv_obj_t *h_name, *h_preset, *h_chip_lbl, *h_wifi;
static lv_obj_t *h_unread, *h_unread_cap, *h_heard, *h_contacts;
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

// ------------------------------------------------------------------ building blocks
static lv_obj_t* stat_tile(lv_obj_t* parent, int w, const char* cap, lv_obj_t** val, Page target, lv_obj_t** cap_out = nullptr) {
  lv_obj_t* t = card(parent, w, 54);
  pressable(t);
  lv_obj_add_event_cb(t, nav_cb, LV_EVENT_CLICKED, (void*)(intptr_t)target);
  lv_obj_t* c = label(t, &ms_font_11, C_MUTED, cap);
  lv_obj_set_width(c, w - 12); lv_label_set_long_mode(c, LV_LABEL_LONG_DOT);
  lv_obj_align(c, LV_ALIGN_TOP_LEFT, 8, 5);
  if (cap_out) *cap_out = c;
  *val = label(t, &ms_font_22c, C_TEXT, "0");
  lv_obj_align(*val, LV_ALIGN_BOTTOM_LEFT, 8, -3);
  return t;
}

static lv_obj_t* text_card(lv_obj_t* parent, int w, int h, Page target, lv_obj_t** cap, lv_obj_t** l1, lv_obj_t** l2, const char* cap_txt) {
  lv_obj_t* k = card(parent, w, h);
  if (target != P_COUNT) { pressable(k); lv_obj_add_event_cb(k, nav_cb, LV_EVENT_CLICKED, (void*)(intptr_t)target); }
  *cap = label(k, &ms_font_11, C_MUTED, cap_txt);
  lv_obj_set_width(*cap, w - 18); lv_label_set_long_mode(*cap, LV_LABEL_LONG_DOT);
  lv_obj_align(*cap, LV_ALIGN_TOP_LEFT, 9, 4);
  *l1 = label(k, &ms_font_13, C_TEXT, "");
  lv_obj_set_width(*l1, w - 18); lv_label_set_long_mode(*l1, LV_LABEL_LONG_DOT);
  lv_obj_align(*l1, LV_ALIGN_TOP_LEFT, 9, 19);
  *l2 = label(k, &ms_font_11, C_MUTED, "");
  lv_obj_set_width(*l2, w - 18); lv_label_set_long_mode(*l2, LV_LABEL_LONG_DOT);
  lv_obj_align(*l2, LV_ALIGN_TOP_LEFT, 9, 38);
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
static void build_sections();
static void wc_close(lv_event_t* e) { (void)e; if (wc_ov) { lv_obj_delete(wc_ov); wc_ov = nullptr; } }
static void wc_switch_cb(lv_event_t* e) {
  int w = (int)(intptr_t) lv_event_get_user_data(e);
  lv_obj_t* sw = (lv_obj_t*) lv_event_get_target(e);
  if (lv_obj_has_state(sw, LV_STATE_CHECKED)) w_mask |= 1u << w; else w_mask &= ~(1u << w);
  prefs_save();
  build_sections();
  refresh_home();
}
static void wc_open(lv_event_t* e) {
  (void)e;
  if (wc_ov) lv_obj_delete(wc_ov);
  wc_ov = box(lv_layer_top(), SW, SH, C_BG);
  lv_obj_add_flag(wc_ov, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_t* h = header(wc_ov, "Choose what Home shows", wc_close, nullptr, nullptr, nullptr);
  (void)h;
  lv_obj_t* list = scroll_list(wc_ov, SW, SH - 34);
  lv_obj_set_pos(list, 0, 34);
  for (int i = 0; i < W_COUNT; i++) {
    lv_obj_t* r = box(list, SW, 44, NONE);
    lv_obj_set_style_border_side(r, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_color(r, C(C_SURF_HI), 0);
    lv_obj_set_style_border_width(r, 1, 0);
    lv_obj_t* l = label(r, &ms_font_13, C_TEXT, W_NAMES[i]);
    lv_obj_set_width(l, SW - 86); lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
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

// ------------------------------------------------------------------ build
static void build_sections() {
  lv_obj_clean(h_sect);
  h_time = h_date = h_near = h_name = h_preset = h_chip_lbl = h_wifi = nullptr;
  h_unread = h_unread_cap = h_heard = h_contacts = h_last_peer = h_last_text = h_last_when = nullptr;
  h_lh_when = h_lh_name = h_lh_sub = h_gps_cap = h_gps = h_batt = nullptr;
  h_chart = h_chart_cap = h_chart_foot = nullptr; h_ser = nullptr; h_chip[0] = h_chip[1] = h_chip[2] = nullptr;
  h_net_title = h_net_l1 = h_net_l2 = h_net_foot = nullptr;
  chart_seen = 0xFFFFFFFF;
  int iw = SW - 12;
  bool pt = portrait();

  if (shown(W_CLOCK)) {
    lv_obj_t* k = card(h_sect, iw, pt ? 84 : 64);
    h_time = label(k, &ms_font_52c, C_TEXT, "00:00");
    lv_obj_align(h_time, LV_ALIGN_TOP_LEFT, 8, pt ? 0 : 2);
    h_date = label(k, &ms_font_15b, C_TEXT, "");
    lv_obj_align(h_date, LV_ALIGN_TOP_LEFT, 126, pt ? 10 : 12);
    h_near = label(k, &ms_font_11, C_MUTED, "");
    lv_label_set_long_mode(h_near, LV_LABEL_LONG_DOT);
    if (pt) { lv_obj_set_width(h_near, iw - 18); lv_obj_align(h_near, LV_ALIGN_BOTTOM_LEFT, 9, -6); }
    else { lv_obj_set_width(h_near, iw - 136); lv_obj_align(h_near, LV_ALIGN_TOP_LEFT, 126, 34); }
  }
  if (shown(W_RADIO)) {
    lv_obj_t* id = card(h_sect, iw, pt ? 88 : 62);
    pressable(id);
    lv_obj_add_event_cb(id, nav_cb, LV_EVENT_CLICKED, (void*)(intptr_t)P_RADIO);
    h_name = label(id, &ms_font_15b, C_TEXT, "");
    lv_obj_set_width(h_name, pt ? iw - 18 : iw - 140); lv_label_set_long_mode(h_name, LV_LABEL_LONG_DOT);
    lv_obj_align(h_name, LV_ALIGN_TOP_LEFT, 10, 4);
    h_preset = label(id, &ms_font_11, C_MUTED, "");
    lv_obj_set_width(h_preset, pt ? iw - 18 : iw - 140); lv_label_set_long_mode(h_preset, LV_LABEL_LONG_DOT);
    lv_obj_align(h_preset, LV_ALIGN_TOP_LEFT, 10, 24);
    h_wifi = label(id, &ms_font_11, C_MUTED, "");
    lv_obj_set_width(h_wifi, pt ? iw - 18 : iw - 140); lv_label_set_long_mode(h_wifi, LV_LABEL_LONG_DOT);
    lv_obj_align(h_wifi, LV_ALIGN_TOP_LEFT, 10, 40);
    lv_obj_t* chip = box(id, 118, 24, C_ACCENT_CT, 12);
    if (pt) lv_obj_align(chip, LV_ALIGN_BOTTOM_LEFT, 8, -5); else lv_obj_align(chip, LV_ALIGN_RIGHT_MID, -8, 0);
    h_chip_lbl = label(chip, &ms_font_11, C_ON_ACCENT_CT, "");
    lv_obj_center(h_chip_lbl);
  }
  if (shown(W_COUNTS)) {
    lv_obj_t* row = box(h_sect, iw, 54, NONE);
    flex(row, LV_FLEX_FLOW_ROW, 6);
    int tw = (iw - 12) / 3;
    stat_tile(row, tw, "Unread", &h_unread, P_CHATS, &h_unread_cap);
    stat_tile(row, tw, pt ? "Heard 1h" : "Heard 1 h", &h_heard, P_NODES);
    stat_tile(row, tw, "Contacts", &h_contacts, P_NODES);
    lv_obj_set_style_text_color(h_unread, C(C_ACCENT), 0);
  }
  if (shown(W_LASTMSG)) text_card(h_sect, iw, 58, P_CHATS, &h_last_when, &h_last_peer, &h_last_text, "Last message");
  if (shown(W_HEARD)) text_card(h_sect, iw, 58, P_NODES, &h_lh_when, &h_lh_name, &h_lh_sub, "Last node heard");
  if (shown(W_GPSBATT)) text_card(h_sect, iw, 58, P_GPS, &h_gps_cap, &h_gps, &h_batt, "GPS");
  if (shown(W_CHART)) {
    lv_obj_t* k = card(h_sect, iw, 128);
    h_chart_cap = label(k, &ms_font_11, C_MUTED, "");
    lv_obj_set_width(h_chart_cap, iw - 150); lv_label_set_long_mode(h_chart_cap, LV_LABEL_LONG_DOT);
    lv_obj_align(h_chart_cap, LV_ALIGN_TOP_LEFT, 9, 9);
    static const char* CH[3] = { "Temp", "hPa", "Batt" };
    for (int i = 0; i < 3; i++) {
      h_chip[i] = button(k, 44, 30, C_SURF_HI, C_MUTED, CH[i], chip_cb, (void*)(intptr_t)i);
      lv_obj_set_style_radius(h_chip[i], 15, 0);
      lv_obj_align(h_chip[i], LV_ALIGN_TOP_RIGHT, -4 - (2 - i) * 47, 3);
    }
    h_chart = lv_chart_create(k);
    lv_obj_set_size(h_chart, iw - 16, 64);
    lv_obj_align(h_chart, LV_ALIGN_TOP_LEFT, 8, 38);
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
    h_chart_foot = label(k, &ms_font_11, C_MUTED, "");
    lv_obj_set_width(h_chart_foot, iw - 18); lv_label_set_long_mode(h_chart_foot, LV_LABEL_LONG_DOT);
    lv_obj_align(h_chart_foot, LV_ALIGN_BOTTOM_LEFT, 9, -4);
  }
  if (shown(W_NET)) {
    lv_obj_t* k = card(h_sect, iw, 78);
    pressable(k);
    lv_obj_add_event_cb(k, net_cb, LV_EVENT_CLICKED, nullptr);
    h_net_title = label(k, &ms_font_13, C_ACCENT, "MeshSonar");
    lv_obj_set_width(h_net_title, iw - 18); lv_label_set_long_mode(h_net_title, LV_LABEL_LONG_DOT);
    lv_obj_align(h_net_title, LV_ALIGN_TOP_LEFT, 9, 4);
    h_net_l1 = label(k, &ms_font_11, C_TEXT, "");
    lv_obj_set_width(h_net_l1, iw - 18); lv_label_set_long_mode(h_net_l1, LV_LABEL_LONG_DOT);
    lv_obj_align(h_net_l1, LV_ALIGN_TOP_LEFT, 9, 23);
    h_net_l2 = label(k, &ms_font_11, C_TEXT, "");
    lv_obj_set_width(h_net_l2, iw - 18); lv_label_set_long_mode(h_net_l2, LV_LABEL_LONG_DOT);
    lv_obj_align(h_net_l2, LV_ALIGN_TOP_LEFT, 9, 39);
    h_net_foot = label(k, &ms_font_11, C_MUTED, "");
    lv_obj_set_width(h_net_foot, iw - 18); lv_label_set_long_mode(h_net_foot, LV_LABEL_LONG_DOT);
    lv_obj_align(h_net_foot, LV_ALIGN_TOP_LEFT, 9, 56);
  }
  lv_obj_t* cb = button(h_sect, iw, 34, C_SURF_HI, C_TEXT, LV_SYMBOL_SETTINGS "  Choose what Home shows", wc_open, nullptr);
  (void)cb;
  if (w_mask == 0) {
    lv_obj_t* l = label(h_sect, &ms_font_13, C_MUTED, "Every Home section is hidden. Tap the button above to show some again.");
    lv_obj_set_width(l, iw); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
  }
}

// ------------------------------------------------------------------ launcher: header, tiles, app tiles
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
  int iw = SW - 12, lh = lv_font_get_line_height(&ms_font_11);
  // Header. Landscape: the clock on the left, three short lines beside it (two full rows of tiles stay in view).
  // Portrait: the clock and date on one row, the two status lines under it.
  lv_obj_t* k;
  if (!portrait()) {
    k = card(h_body, iw, 3 * lh + 12);
    hh_time = label(k, &ms_font_22c, C_TEXT, "--:--");
    lv_obj_align(hh_time, LV_ALIGN_LEFT_MID, 8, 0);
    int x = 8 + lv_text_get_width("00:00", 5, &ms_font_22c, 0) + 10, lw = iw - x - 8;
    hh_right = label(k, &ms_font_11, C_TEXT, "");
    hh_l2 = label(k, &ms_font_11, C_MUTED, "");
    hh_l3 = label(k, &ms_font_11, C_MUTED, "");
    lv_obj_t* ls[3] = { hh_right, hh_l2, hh_l3 };
    for (int i = 0; i < 3; i++) { lv_obj_set_size(ls[i], lw, lh); lv_label_set_long_mode(ls[i], LV_LABEL_LONG_DOT); lv_obj_set_pos(ls[i], x, 5 + i * lh); }
  } else {
    k = card(h_body, iw, 33 + 2 * lh + 4);
    hh_time = label(k, &ms_font_22c, C_TEXT, "--:--");
    lv_obj_align(hh_time, LV_ALIGN_TOP_LEFT, 8, 3);
    hh_right = label(k, &ms_font_13, C_TEXT, "");
    lv_obj_align(hh_right, LV_ALIGN_TOP_RIGHT, -8, 8);
    hh_l2 = label(k, &ms_font_11, C_MUTED, "");
    lv_obj_set_size(hh_l2, iw - 18, lh); lv_label_set_long_mode(hh_l2, LV_LABEL_LONG_DOT);
    lv_obj_set_pos(hh_l2, 9, 30);
    hh_l3 = label(k, &ms_font_11, C_MUTED, "");
    lv_obj_set_size(hh_l3, iw - 18, lh); lv_label_set_long_mode(hh_l3, LV_LABEL_LONG_DOT);
    lv_obj_set_pos(hh_l3, 9, 31 + lh);
  }
  // every screen as a tile
  lv_obj_t* grid = tile_grid(h_body, iw);
  int w = tile_w(iw);
  for (int i = 0; i < L_COUNT; i++)
    tile(grid, w, launch_icon(i), launch_name(i), launch_cb, (void*)(intptr_t)i, &h_tile_st[i], &ms_icons_22,
         i == L_SCREEN_OFF ? C_MUTED : i == L_FLOOD ? C_BEACON : C_ACCENT);
  h_apps_cap = caption(h_body, "Apps on this radio");
  h_apps = tile_grid(h_body, iw);
  build_app_tiles();
  caption(h_body, "Status");
  h_sect = box(h_body, iw, LV_SIZE_CONTENT, NONE);
  flex(h_sect, LV_FLEX_FLOW_COLUMN, 6, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  build_sections();
}

// ------------------------------------------------------------------ refresh
static AdvertPath* heard_buf = nullptr;   // PSRAM (16 x 110 bytes would be a lot of loop-task stack)
static int recently_heard() {
  if (!heard_buf) heard_buf = (AdvertPath*) heap_caps_calloc(16, sizeof(AdvertPath), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return heard_buf ? the_mesh.getRecentlyHeard(heard_buf, 16) : 0;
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
    lv_obj_set_style_text_color(lv_obj_get_child(h_chip[i], 0), C(i == chart_series ? C_ON_ACCENT : C_MUTED), 0);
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
    if (v < mn) mn = v; if (v > mx) mx = v;
  }
  if (have) {
    int32_t pad = (mx - mn) / 8 + (chart_series == 2 ? 20 : 2);
    lv_chart_set_range(h_chart, LV_CHART_AXIS_PRIMARY_Y, mn - pad, mx + pad);
  }
  lv_chart_refresh(h_chart);
  char cap[64], foot[96];
  const char* what = chart_series == 0 ? (chip ? "Chip temperature" : "Temperature") : chart_series == 1 ? "Pressure" : "Battery";
  snprintf(cap, sizeof(cap), "%s, 24 h", what);
  lv_label_set_text(h_chart_cap, cap);
  if (!have) snprintf(foot, sizeof(foot), n ? (chart_series == 1 ? "No pressure sensor on this radio" : "No readings yet") : "First reading about 20 s after start, then every 5 min");
  else if (chart_series == 0) snprintf(foot, sizeof(foot), "Now %.1f C (%.0f F) · low %.1f · high %.1f", last / 10.0f, last / 10.0f * 9 / 5 + 32, mn / 10.0f, mx / 10.0f);
  else if (chart_series == 1) snprintf(foot, sizeof(foot), "Now %.1f hPa · low %.1f · high %.1f", last / 10.0f, mn / 10.0f, mx / 10.0f);
  else snprintf(foot, sizeof(foot), "Now %.2f V · low %.2f · high %.2f", last / 1000.0f, mn / 1000.0f, mx / 1000.0f);
  lv_label_set_text(h_chart_foot, foot);
}

static void refresh_net() {
  if (!h_net_title) return;
  const MSNetStats::Data& d = MSNetStats::data();
  char t[96], a[24], b[24], c2[24];
  if (d.slug[0]) snprintf(t, sizeof(t), "MeshSonar · %s", d.name); else snprintf(t, sizeof(t), "MeshSonar network");
  lv_label_set_text(h_net_title, t);
  if (!d.fetched_at) {
    lv_label_set_text(h_net_l1, MSWifi::connected() ? "Getting your region's live figures..." : "Live figures for your region appear here");
    lv_label_set_text(h_net_l2, MSWifi::connected() ? "" : "when the radio is on Wi-Fi (More > Wi-Fi).");
    lv_label_set_text(h_net_foot, MSNetStats::stateText());
    return;
  }
  fmt_count(a, sizeof(a), d.repeaters24h); fmt_count(b, sizeof(b), d.companions24h); fmt_count(c2, sizeof(c2), d.observers_online);
  snprintf(t, sizeof(t), "%s repeaters, %s companions active today · %s stations online", a, b, c2);
  lv_label_set_text(h_net_l1, t);
  fmt_count(a, sizeof(a), d.packets24h); fmt_count(b, sizeof(b), d.packets_hour); fmt_count(c2, sizeof(c2), d.messages24h);
  snprintf(t, sizeof(t), "%s packets in 24 h · %s last hour · %s channel messages", a, b, c2);
  lv_label_set_text(h_net_l2, t);
  char age[12]; fmt_age(age, sizeof(age), d.fetched_at);
  const char* st = MSNetStats::stateText();
  if (strcmp(st, "Updated") == 0 || strcmp(st, "Saved figures") == 0) snprintf(t, sizeof(t), "Updated %s ago · tap to update", age);
  else snprintf(t, sizeof(t), "From %s ago · %s", age, st);
  lv_label_set_text(h_net_foot, t);
}

static void refresh_sections() {
  char buf[128];
  NodePrefs* pr = T->prefs();
  if (h_time) {
    uint32_t now = rtc_clock.getCurrentTime();
    if (now > 1700000000UL) {
      time_t tt = now; struct tm lt; localtime_r(&tt, &lt);
      lv_obj_set_style_text_font(h_time, &ms_font_52c, 0);
      lv_label_set_text_fmt(h_time, "%02d:%02d", lt.tm_hour, lt.tm_min);
      strftime(buf, sizeof(buf), "%a %b %d", &lt);
      lv_label_set_text(h_date, buf);
    } else {
      lv_obj_set_style_text_font(h_time, &ms_font_22c, 0);
      lv_label_set_text(h_time, "Clock not set");
      lv_label_set_text(h_date, "");
    }
    lv_obj_align(h_date, LV_ALIGN_TOP_LEFT, now > 1700000000UL ? 126 : 150, portrait() ? 10 : 12);
    lv_label_set_text(h_near, near_text[0] ? near_text : "No position yet: turn on GPS or set one in GPS settings");
  }
  if (h_name) {
    lv_label_set_text(h_name, pr->node_name);
    snprintf(buf, sizeof(buf), "%.3f MHz · SF%d · BW%g · CR%d · %d dBm", pr->freq, pr->sf, pr->bw, pr->cr, pr->tx_power_dbm);
    app_home_preset(h_preset, buf);   // alternates with the running Lua app's home line
    snprintf(buf, sizeof(buf), "Wi-Fi: %s", MSWifi::enabled() ? MSWifi::stateText() : "off");
    lv_label_set_text(h_wifi, buf);
    if (T->appConnected()) lv_label_set_text(h_chip_lbl, LV_SYMBOL_BLUETOOTH " App connected");
    else if (T->bleOn()) lv_label_set_text_fmt(h_chip_lbl, "BLE PIN %06u", (unsigned)the_mesh.getBLEPin());
    else lv_label_set_text(h_chip_lbl, "Bluetooth off");
  }
  int nheard = (h_unread || h_lh_name) ? recently_heard() : 0;
  if (h_unread) {
    static MSConv* cv = nullptr;   // PSRAM
    if (!cv) cv = (MSConv*) heap_caps_calloc(40, sizeof(MSConv), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    int n = cv ? T->conversations(cv, 40, false) : 0, dm = 0, ch = 0;
    for (int i = 0; i < n; i++) { if (cv[i].kind == 1) ch += cv[i].unread; else dm += cv[i].unread; }
    lv_label_set_text_fmt(h_unread, "%d", dm + ch);
    if (dm + ch == 0) lv_label_set_text(h_unread_cap, "Unread");
    else lv_label_set_text_fmt(h_unread_cap, "Unread · %d DM", dm);
    lv_label_set_text_fmt(h_heard, "%d", heard_last_hour(heard_buf, nheard));
    lv_label_set_text_fmt(h_contacts, "%d", the_mesh.getNumContacts());
  }
  if (h_last_peer) {
    const MSMessage* m = nullptr;
    for (int i = T->messageCount() - 1; i >= 0; i--) {   // newest chat message (not commands or notes)
      const MSMessage* x = T->message(i);
      if (!(x->flags & 1) && (x->kind == MK_DM_IN || x->kind == MK_DM_OUT || x->kind == MK_CH_IN || x->kind == MK_CH_OUT || x->kind == MK_ROOM_IN)) { m = x; break; }
    }
    if (m) {
      char age[12]; fmt_age(age, sizeof(age), m->ts);
      lv_label_set_text_fmt(h_last_when, "Last message · %s", age);
      if (m->kind == MK_CH_IN && m->sender[0]) snprintf(buf, sizeof(buf), "%s · %s", m->peer, m->sender);
      else snprintf(buf, sizeof(buf), "%s%s", (m->kind == MK_DM_OUT || m->kind == MK_CH_OUT) ? "You to " : "", m->peer);
      lv_label_set_text(h_last_peer, buf);
      lv_label_set_text(h_last_text, m->text);
    } else { lv_label_set_text(h_last_when, "Last message"); lv_label_set_text(h_last_peer, "No messages yet"); lv_label_set_text(h_last_text, ""); }
  }
  if (h_lh_name) {
    AdvertPath* ap = heard_buf;
    int n = nheard, bi = -1;
    for (int i = 0; i < n; i++) if (ap[i].name[0] && (bi < 0 || ap[i].recv_timestamp > ap[bi].recv_timestamp)) bi = i;
    if (bi >= 0) {
      char age[12]; fmt_age(age, sizeof(age), ap[bi].recv_timestamp);
      lv_label_set_text_fmt(h_lh_when, "Last node heard · %s ago", age);
      lv_label_set_text(h_lh_name, ap[bi].name);
      ContactInfo* c = the_mesh.lookupContactByPubKey(ap[bi].pubkey_prefix, 6);
      int hops = ap[bi].path_len & 63;
      char hb[16];
      if (hops == 0) snprintf(hb, sizeof(hb), "direct"); else snprintf(hb, sizeof(hb), "%d hop%s", hops, hops == 1 ? "" : "s");
      snprintf(buf, sizeof(buf), "%s · %s · %02X%02X%02X", c ? type_name(c->type) : "Not in contacts", hb,
               ap[bi].pubkey_prefix[0], ap[bi].pubkey_prefix[1], ap[bi].pubkey_prefix[2]);
      lv_label_set_text(h_lh_sub, buf);
    } else { lv_label_set_text(h_lh_when, "Last node heard"); lv_label_set_text(h_lh_name, "Nothing heard yet"); lv_label_set_text(h_lh_sub, "Adverts from nearby nodes show here"); }
  }
  if (h_gps) {
    LocationProvider* lp = T->sensors() ? T->sensors()->getLocationProvider() : nullptr;
    if (!pr->gps_enabled || !lp) { lv_label_set_text(h_gps_cap, "GPS off"); }
    else if (lp->isValid()) lv_label_set_text_fmt(h_gps_cap, "GPS fix · %ld satellites", lp->satellitesCount());
    else lv_label_set_text_fmt(h_gps_cap, "GPS searching · %ld satellites seen", lp->satellitesCount());
    double la, lo;
    if (lp && lp->isValid()) snprintf(buf, sizeof(buf), "%.5f, %.5f", lp->getLatitude() / 1e6, lp->getLongitude() / 1e6);
    else if (my_position(la, lo)) snprintf(buf, sizeof(buf), "Advert position %.4f, %.4f", la, lo);
    else snprintf(buf, sizeof(buf), "No position");
    lv_label_set_text(h_gps, buf);
    lv_label_set_text_fmt(h_batt, "Battery %d%% · %.2f V", batt_pct(), T->board()->getBattMilliVolts() / 1000.0f);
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
  if (strcmp(lv_label_get_text(hh_time), part)) lv_label_set_text(hh_time, part);
  snprintf(buf, sizeof(buf), "%s   %s %d%%", date, bs, bp);
  if (strcmp(lv_label_get_text(hh_right), buf)) {
    lv_label_set_text(hh_right, buf);
    if (portrait()) lv_obj_align(hh_right, LV_ALIGN_TOP_RIGHT, -8, 8);
  }
  // radio line, alternating with the running Lua app's line
  snprintf(buf, sizeof(buf), "%s · %.3f MHz · SF%d · BW%g · %d dBm", pr->node_name, pr->freq, pr->sf, pr->bw, pr->tx_power_dbm);
  int l2w = lv_obj_get_width(hh_l3);   // app_home_preset sizes the label for the old Home card: put the header width back
  app_home_preset(hh_l2, buf);
  lv_obj_set_size(hh_l2, l2w, lv_font_get_line_height(&ms_font_11));
  // unread, GPS, Wi-Fi, uplink, app link
  int u = T->unread();
  int o = u ? snprintf(buf, sizeof(buf), "%d unread", u) : snprintf(buf, sizeof(buf), "No unread");
  LocationProvider* lp = T->sensors() ? T->sensors()->getLocationProvider() : nullptr;
  o += snprintf(buf + o, sizeof(buf) - o, " · %s", !pr->gps_enabled || !lp ? "GPS off" : lp->isValid() ? "GPS fix" : "GPS searching");
  if (MSWifi::connected()) o += snprintf(buf + o, sizeof(buf) - o, " · Wi-Fi %s", MSWifi::ssid());
  else o += snprintf(buf + o, sizeof(buf) - o, " · Wi-Fi %s", MSWifi::enabled() ? "on" : "off");
  if (o < (int)sizeof(buf)) {
    if (MSUplink::shareOn()) o += snprintf(buf + o, sizeof(buf) - o, " · Uplink %s", MSUplink::mqttConnected() ? "sharing" : "waiting");
    else o += snprintf(buf + o, sizeof(buf) - o, " · Uplink off%s", MSUplink::captureOn() ? " (logging)" : "");
  }
  if (T->appConnected() && o < (int)sizeof(buf)) snprintf(buf + o, sizeof(buf) - o, " · App connected");
  if (strcmp(lv_label_get_text(hh_l3), buf)) lv_label_set_text(hh_l3, buf);
  lv_obj_set_style_text_color(hh_l3, C(u ? C_ACCENT : C_MUTED), 0);
}

void refresh_home() {
  if (!h_body) return;
  refresh_header();
  char st[40]; bool hot;
  for (int i = 0; i < L_COUNT; i++) { launch_status(i, st, sizeof(st), &hot); tile_set_status(h_tile_st[i], st, hot); }
  if (MSApps::changeSeq() != h_apps_seq) build_app_tiles();
  refresh_sections();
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
  if (strcmp(cmd, "homeshow") == 0 && arg) {   // homeshow <hex mask>: bit 0 clock ... bit 7 network
    w_mask = strtoul(arg, nullptr, 16) & ((1u << W_COUNT) - 1);
    prefs_save();
    if (h_sect) { build_sections(); refresh_home(); }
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
