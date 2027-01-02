// Lock screen and Home in one: what the screen shows while nobody uses the radio (Settings > Screen > Lock screen),
// dimmed, and after a touch on the clock in the status strip. From top to bottom: the clock with date, links and battery;
// eight items as tiles or as lines, each opening what it shows; and what a touch does. To begin with: direct messages, the
// three newest channels, Drive with its start and stop, Discover, Position, Radio. Hold an item to put another in its
// place. Radio figures and graphs live under Tools. The background work that every page needs (nearest place, sensor log,
// region data) runs from home_loop().
#include "MSScopes.h"
#include "MSUIPriv.h"
#include "MSReact.h"
#include "MSUtf8.h"
#include "MSUnits.h"
#include "MSIcons.h"
#include "MSHomeData.h"
#include "../board/MSBoard.h"
#include "MSNetStats.h"
#include "MSMapNet.h"
#include "MSWifi.h"
#include "MSUplink.h"
#include "MSDrive.h"
#include "MSCmd.h"
#include "MSRfTools.h"
#include "../net/MSInboxCore.h"
#include <Preferences.h>
#include <time.h>
#include <math.h>
#include <esp_heap_caps.h>

namespace MSUI {

static int lh(const lv_font_t* f) { return lv_font_get_line_height(f); }

// a one-line label of fixed size (never wraps, dots when too long)
static lv_obj_t* line(lv_obj_t* parent, const lv_font_t* f, uint32_t color, int x, int y, int w) {
  lv_obj_t* l = label(parent, f, color, "");
  lv_obj_set_size(l, w, lh(f)); lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
  lv_obj_set_pos(l, x, y);
  return l;
}

static lv_obj_t *h_body = nullptr, *h_date, *h_batt, *h_time, *h_ampm, *h_links, *h_hint;
static int h_top = 0;              // where the clock and the date end
static int h_time_y = 0;           // where the clock stands (get_y() is 0 until the first layout)
static uint32_t hint_until = 0;   // the hint is lit until then
static char near_text[64] = "", near_short[40] = "";   // "In Evanston, IL" (console) / "Evanston, IL", refreshed when the position moves
static double near_lat = 1000, near_lon = 1000;

// ------------------------------------------------------------------ what the lock screen can show
// The ids are saved (NVS msui/lktiles): never renumber them, add new ones at the end.
enum { LT_NONE, LT_DM, LT_CH1, LT_CH2, LT_CH3, LT_DRIVE, LT_DISC, LT_PLACE, LT_RADIO, LT_HEARD, LT_PHONE, LT_SHARE, LT_BATT, LT_SIGNAL, LT_WIFI, LT_N };
struct TileDef { const char *name, *title, *icon; };
static const TileDef LT[LT_N] = {
  { "Nothing", "", "" },
  { "Direct messages", "Direct", MSI_USER }, { "Newest channel", "Channel", "#" }, { "2nd newest channel", "Channel", "#" }, { "3rd newest channel", "Channel", "#" },
  { "Drive", "Drive", MSI_CAR }, { "Discover", "Discover", MSI_DISCOVER }, { "Position", "Position", MSI_GPS }, { "Radio", "Radio", MSI_RADIO },
  { "Contacts heard", "Heard", MSI_NODES }, { "Phone", "Phone", MSI_BLUETOOTH }, { "MeshSonar sharing", "Sharing", MSI_WORLD_UP },
  { "Battery", "Battery", MSI_BATTERY }, { "Last signal", "Signal", MSI_ANTENNA }, { "Wi-Fi", "Wi-Fi", MSI_WIFI },
};
static const int CELLS = 8;
static uint8_t lk_tile[CELLS];              // in the order they stand; LT_NONE = a free place
bool lock_list = false;                     // lines instead of tiles
bool lock_text = true;                      // message text on the lock screen (off: only how many)
static bool lk_loaded = false;
static bool is_chat(int id) { return id >= LT_DM && id <= LT_CH3; }

static void lk_tidy() {   // no item twice, free places at the end
  uint8_t out[CELLS] = {}; int n = 0; bool seen[LT_N] = {};
  for (uint8_t id : lk_tile) {
    if (id == LT_NONE || id >= LT_N || seen[id]) continue;
    seen[id] = true; out[n++] = id;
  }
  memcpy(lk_tile, out, sizeof(out));
}
static void lk_load() {
  if (lk_loaded) return;
  lk_loaded = true;
  static const uint8_t DEF[CELLS] = { LT_DM, LT_CH1, LT_CH2, LT_CH3, LT_DRIVE, LT_DISC, LT_PLACE, LT_RADIO };
  memcpy(lk_tile, DEF, sizeof(DEF));
  Preferences p;
  if (p.begin("msui", true)) {
    if (p.getBytesLength("lktiles") == sizeof(lk_tile)) p.getBytes("lktiles", lk_tile, sizeof(lk_tile));
    lock_list = p.getBool("lklist", false); lock_text = p.getBool("lktext", true);
    p.end();
  }
  lk_tidy();
}
void lock_save() {
  Preferences p;
  if (p.begin("msui", false)) { p.putBytes("lktiles", lk_tile, sizeof(lk_tile)); p.putBool("lklist", lock_list); p.putBool("lktext", lock_text); p.end(); }
}

// ------------------------------------------------------------------ the chats: the direct one that waits (else the newest), and
// the three newest channels. Muted chats and the drive pings' own channel are left out.
struct Chat { bool on; int kind; uint8_t key[6]; char name[32], text[80]; uint32_t when; int unread, others; };
static Chat ch[4];
static void collect_chats() {
  static MSConv* cv = nullptr; static const int MAX = 40;   // PSRAM
  if (!cv) cv = (MSConv*) heap_caps_calloc(MAX, sizeof(MSConv), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  for (Chat& c : ch) c = Chat{};
  int n = cv ? T->conversations(cv, MAX, false) : 0, chans = 0, dm_unread = 0, dm_people = 0;
  const MSConv* dm = nullptr;
  auto fill = [](Chat& c, const MSConv& v) {
    c.on = true; c.kind = v.kind == 1 ? 1 : 0; memcpy(c.key, v.key, 6); utf8_copy(c.name, v.name, sizeof(c.name)); utf8_copy(c.text, v.last, sizeof(c.text)); c.when = v.ts; c.unread = v.unread;
  };
  for (int i = 0; i < n; i++) {
    const MSConv& v = cv[i];
    if (chat_muted(v.kind == 1 ? 1 : 0, v.key) || !v.last_id) continue;
    if (v.kind == 1) { if (chans < 3 && strcasecmp(v.name, "#wardriving") != 0) fill(ch[1 + chans++], v); continue; }
    if (v.unread) { dm_unread += v.unread; dm_people++; }
    if (!dm || (v.unread && !dm->unread)) dm = &v;
  }
  if (dm) { fill(ch[0], *dm); ch[0].unread = dm_unread; ch[0].others = dm_people > 1 ? dm_people - 1 : 0; }
}

// ------------------------------------------------------------------ what each item says
struct Say { char big[48], sub[96], sub2[48]; const char *big2; uint32_t col; };   // big over sub; the shorter words where those do not fit
static int heard_hour(char* newest, size_t n, char* age, size_t an) {
  static AdvertPath* hb = nullptr;   // PSRAM (16 x 110 bytes would be a lot of loop-task stack)
  if (!hb) hb = (AdvertPath*) heap_caps_calloc(16, sizeof(AdvertPath), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  int c = hb ? T->getRecentlyHeard(hb, 16) : 0, h = 0; uint32_t t = rtc_clock.getCurrentTime();
  newest[0] = age[0] = 0;
  for (int i = 0; i < c; i++) if (hb[i].recv_timestamp && t - hb[i].recv_timestamp < 3600) {
    if (!h++) { strlcpy(newest, hb[i].name, n); fmt_age(age, an, hb[i].recv_timestamp); }
  }
  return h;
}
static void ago_ms(char* a, size_t n, uint32_t at_ms) { fmt_age(a, n, rtc_clock.getCurrentTime() - (millis() - at_ms) / 1000); }
static void say(int id, Say& o) {
  o.big[0] = o.sub[0] = o.sub2[0] = 0; o.big2 = nullptr; o.col = C_TEXT;
  static char town[32];
  #define BIG(...) snprintf(o.big, sizeof(o.big), __VA_ARGS__)
  #define SUB(...) snprintf(o.sub, sizeof(o.sub), __VA_ARGS__)
  #define SUB2(...) snprintf(o.sub2, sizeof(o.sub2), __VA_ARGS__)
  switch (id) {
    case LT_DRIVE: {
      MSDrive::State ds = MSDrive::state(); MSDrive::Stats st; MSDrive::stats(st);
      char far[16] = ""; MSUnits::trip(far, sizeof(far), st.distance_m);
      if (ds == MSDrive::IDLE) {
        BIG("Drive");
        if (st.pings) SUB("Last: %u%% of %lu · %s", (unsigned)st.heard_pct, (unsigned long)st.pings, far); else SUB("Not driving");
        if (st.pings) SUB2("Last: %u%%", (unsigned)st.heard_pct); else SUB2("Off");
      } else {
        BIG(MSDrive::ending() ? "Stopping" : ds == MSDrive::PAUSED ? "Paused" : st.pings ? "%u%% heard" : "Driving", (unsigned)st.heard_pct); o.col = ds == MSDrive::PAUSED ? C_BEACON : C_GOOD;
        if (ds != MSDrive::PAUSED && !MSDrive::ending()) o.big2 = "Drive";
        SUB("%lu of %lu · %s · %lu:%02lu", (unsigned long)st.heard, (unsigned long)st.pings, far, (unsigned long)(st.duration_s / 3600), (unsigned long)(st.duration_s / 60 % 60));
        if (portrait()) SUB2("%lu of %lu", (unsigned long)st.heard, (unsigned long)st.pings); else SUB2("%lu of %lu · %s", (unsigned long)st.heard, (unsigned long)st.pings, far);
        MSDrive::Live lv; MSDrive::live(lv);
        if (!lv.gps_fix && ds != MSDrive::PAUSED) {   // no pings go out without one
          if (st.pings) SUB("No GPS fix · %lu of %lu", (unsigned long)st.heard, (unsigned long)st.pings); else SUB("Waiting for GPS");
          SUB2(portrait() ? "No GPS" : "No GPS fix");
        }
      }
      if (drive_asking()) { BIG(ds == MSDrive::IDLE ? "Start?" : "Stop?"); SUB(MS_TOUCH " again"); SUB2("Again"); o.col = C_TEXT; }
      if (!drive_asking() && ds != MSDrive::IDLE && st.pings) { snprintf(town, sizeof(town), "%u%%", (unsigned)st.heard_pct); o.big2 = town; }
      break; }
    case LT_DISC: {
      static UITask::Discovered* d = nullptr;   // PSRAM
      if (!d) d = (UITask::Discovered*) heap_caps_calloc(24, sizeof(UITask::Discovered), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
      int n = d ? T->discovered(d, 24) : 0, best = 0;
      for (int i = 1; i < n; i++) if (d[i].snr_in4 > d[best].snr_in4) best = i;
      if (n) {
        BIG("%d nearby", n);
        ContactInfo* c = the_mesh.lookupContactByPubKey(d[best].prefix, 6); char who[32], a[12];
        if (c) utf8_copy(who, c->name, sizeof(who)); else snprintf(who, sizeof(who), "%02X%02X", d[best].prefix[0], d[best].prefix[1]);
        ago_ms(a, sizeof(a), d[best].at_ms); SUB("%.0f dB %s · %s", d[best].snr_in4 / 4.0f, who, a); SUB2("%.0f dB · %s", d[best].snr_in4 / 4.0f, a);
      } else {
        BIG("Discover");
        int8_t r, q; uint32_t age;
        if (MSUplink::lastHeard(r, q, age)) { char a[12]; fmt_age(a, sizeof(a), rtc_clock.getCurrentTime() - age / 1000); SUB("Heard %.0f dB · %s ago", q / 4.0f, a); SUB2("%.0f dB · %s", q / 4.0f, a); } else { SUB("See who is near"); SUB2("Who is near"); }
      }
      break; }
    case LT_PLACE: {
      if (near_short[0]) { BIG("%s", near_short); strlcpy(town, near_short, sizeof(town)); if (char* c = strrchr(town, ',')) *c = 0; o.big2 = town; } else { BIG("No position"); o.big2 = "Position"; o.col = C_MUTED; }
      LocationProvider* lp = T->sensors() ? T->sensors()->getLocationProvider() : nullptr; long sats = lp && T->prefs()->gps_enabled ? lp->satellitesCount() : 0;
      switch (my_position_source()) {
        case POS_GPS: if (sats > 0) { SUB("GPS · %ld satellites", sats); SUB2("GPS · %ld sats", sats); } else SUB("GPS"); break;
        case POS_LAST_FIX: SUB(sats > 0 ? "Last GPS fix · %ld satellites" : "Last GPS fix", sats); break;
        case POS_SETTINGS: SUB("Set by hand"); break;
        default: if (!T->prefs()->gps_enabled) SUB("GPS is off"); else SUB("Searching · %ld satellites", sats);
      }
      break; }
    case LT_RADIO: { NodePrefs* pr = T->prefs(); BIG("%.3f MHz", pr->freq); snprintf(town, sizeof(town), "%.3f", pr->freq); o.big2 = town; SUB2("SF%d · %g kHz", pr->sf, pr->bw); SUB("SF%d · %g kHz · %d dBm", pr->sf, pr->bw, (int)pr->tx_power_dbm); break; }
    case LT_HEARD: {
      char who[32], age[12]; int h = heard_hour(who, sizeof(who), age, sizeof(age));
      if (h) { BIG(h >= 16 ? "16+ heard" : "%d heard", h); SUB("%s · %s", who, age); } else { BIG("None heard"); SUB("In the last hour"); o.col = C_MUTED; }
      break; }
    case LT_PHONE:
      if (T->appConnected()) { BIG("Phone linked"); SUB("The app has your messages"); o.col = C_GOOD; }
      else { BIG("No phone"); SUB(T->bleOn() ? "Bluetooth is on" : "Bluetooth is off"); o.col = C_MUTED; }
      break;
    case LT_SHARE: {
      const MSNetStats::Data& d = MSNetStats::data(); const char* code = d.code[0] ? d.code : MSUplink::iata();
      if (!MSUplink::shareOn()) { BIG("Not sharing"); SUB("MeshSonar is off"); o.col = C_MUTED; }
      else if (!code || !code[0]) { BIG("Waiting"); SUB("No region yet"); o.col = C_BEACON; }
      else if (MSUplink::shareMode() == MSUplink::SHARE_LIVE) { bool up = MSUplink::mqttConnected(); BIG(up ? "Sharing live" : "Waiting"); SUB("MeshSonar · %s", code); o.col = up ? C_GOOD : C_BEACON; }
      else { BIG("Sharing"); SUB("MeshSonar · %s", code); o.col = C_GOOD; }
      break; }
    case LT_BATT: {
#ifdef MS_USB_ABOVE_MV
      if (on_usb()) { BIG("On USB"); snprintf(town, sizeof(town), "USB"); o.big2 = town; break; }
#endif
      int pct = batt_pct(); BIG("Battery %d%%", pct); snprintf(town, sizeof(town), "%d%%", pct); o.big2 = town; if (pct <= 15) o.col = C_DANGER;
      // the last three hours decide what the line says: how long it lasts at this rate, or that it charges
      int n = MSSensorLog::count(); const MSSensorLog::Sample* e = MSSensorLog::at(n - 1); const MSSensorLog::Sample* f = nullptr;
      for (int i = n - 2; i >= 0 && e; i--) { const MSSensorLog::Sample* q = MSSensorLog::at(i); if (e->ts - q->ts > 3 * 3600) break; f = q; }
      float v = T->battMv() / 1000.0f; SUB("%.2f V", v);
      if (f && e->ts - f->ts >= 1800) {
        int d = batt_percent(f->batt_mv) - batt_percent(e->batt_mv); float h = (e->ts - f->ts) / 3600.0f;
        if (d <= -3) SUB("Charging · %.2f V", v);
        else if (d >= 3) { int left = (int)(pct * h / d); if (left < 1) left = 1; if (left < 48) SUB("About %d h left · %.2f V", left, v); else SUB("About %d days left", left / 24); }
      }
      break; }
    case LT_SIGNAL: {
      int8_t r, q; uint32_t age; if (!MSUplink::lastHeard(r, q, age)) { BIG("Quiet"); SUB("Nothing heard yet"); o.col = C_MUTED; break; }
      bool weak = drive_snr_weak(q); BIG(weak ? "Weak signal" : q >= 20 ? "Strong signal" : "Good signal"); o.col = weak ? C_BEACON : C_GOOD;
      char a[12]; fmt_age(a, sizeof(a), rtc_clock.getCurrentTime() - age / 1000); SUB("%.0f dB · %s ago", q / 4.0f, a);
      break; }
    case LT_WIFI:
      if (MSWifi::connected()) { BIG("Wi-Fi on"); SUB("%s", MSWifi::ssid()); o.col = C_GOOD; } else { BIG("No Wi-Fi"); SUB(MSWifi::enabled() ? "Looking for a network" : "Wi-Fi is off"); o.col = C_MUTED; }
      break;
  }
  #undef BIG
  #undef SUB
  #undef SUB2
}

// ------------------------------------------------------------------ build
struct Tile { int id; lv_obj_t *k, *ic, *big, *sub, *age, *pill, *btn; bool one; int w, x; };   // one: everything on one line; w: inside, x: where big (one: sub) begins, LVGL knows neither before its first layout
static Tile lt[CELLS + 1]; static int lt_n = 0;
static int lt_shown = 0;   // which channels had a place when this was drawn: another one draws it again
static int ed_cell = 0;    // the place being changed

static void drive_go() {   // two touches here, to start and to stop
  if (!drive_confirm(true)) { refresh_home(); return; }
  if (MSDrive::state() != MSDrive::IDLE) MSDrive::stop();
  else if (!MSDrive::start()) toast("Drive", MSDrive::statusText(), -1);
  refresh_home();
}
static void tile_go(int id) {
  if (is_chat(id)) { const Chat& c = ch[id - LT_DM]; showPage(P_CHATS); if (c.on) open_thread(c.kind, c.key, c.name); return; }
  nav_root(id == LT_SHARE ? P_SETTINGS : P_TOOLS);   // the tabs below set their own
  switch (id) {
    case LT_HEARD: showPage(P_NODES); break;
    #ifdef MS_TDECK_UI
    case LT_PHONE: settings_open(2); break;   // Connections
#else
    case LT_PHONE: settings_open(0); break;
#endif
    case LT_SHARE: showPage(P_SONAR); break;
    case LT_DRIVE: showPage(P_MAP); break;
    case LT_BATT: showPage(P_SENSORS); break;
    case LT_PLACE: showPage(P_GPS); break;
    case LT_DISC: case LT_SIGNAL: {   // the answers it counts, with Scan beside them; none yet: ask now
      UITask::Discovered one[1];
      if (T->discovered(one, 1)) { discover_back = P_TOOLS; discover_ack_new(); showPage(P_DISCOVER); } else launch_go(L_DISCOVER);
      break; }
    case LT_WIFI: launch_go(L_WIFI); break;
    case LT_RADIO: showPage(P_RADIO); break;
  }
}
static void lk_rebuild();
static void tile_pick(int choice) {   // "What to show here"
  if (choice < 0) return;
  int old = lk_tile[ed_cell], want = choice == LT_N - 1 ? LT_NONE : choice + 1;
  for (uint8_t& t : lk_tile) if (want && t == want) t = old;   // already on the screen: the two change places
  lk_tile[ed_cell] = want;
  lk_tidy(); lock_save(); lk_rebuild();
}
static void tile_change(int cell) {
  static const char* names[LT_N];
  for (int i = 1; i < LT_N; i++) names[i - 1] = LT[i].name;
  names[LT_N - 1] = "Nothing";
  ed_cell = cell;
  pickList("What to show here", names, LT_N, lk_tile[cell] ? lk_tile[cell] - 1 : LT_N - 1, tile_pick);
}
static bool held = false;   // the finger that opened the list also ends as a tap: skip that one
static lv_point_t down;     // where the finger came down. LVGL ends a swipe over an item as a tap, and nothing scrolls here to stop it
static void note_down(lv_event_t*) { lv_indev_get_point(lv_indev_active(), &down); }
static bool swiped() {
  lv_point_t p; lv_indev_get_point(lv_indev_active(), &p);
  return LV_ABS(p.x - down.x) > 20 || LV_ABS(p.y - down.y) > 20;   // as far as a list needs before it scrolls (MSUI.cpp)
}
static void tile_cb(lv_event_t* e) {
  int cell = (int)(intptr_t)lv_event_get_user_data(e);
  if (lv_event_get_code(e) == LV_EVENT_PRESSED) { held = false; note_down(e); }
  else if (swiped()) return;
  else if (lv_event_get_code(e) == LV_EVENT_LONG_PRESSED) { held = true; if (!saver_first_touch()) tile_change(cell); }
  else if (lv_event_get_code(e) == LV_EVENT_CLICKED && !held) { if (lk_tile[cell]) tile_go(lk_tile[cell]); else tile_change(cell); }
}
// One item. Two lines where the height allows it: icon, headline, age and count over the text; else all on one line, with
// the headlines in a column.
static void item(int cell, int x, int y, int w, int h) {
  Tile& t = lt[lt_n++]; t = Tile{}; t.id = lk_tile[cell];
  int l11 = lh(&ms_font_11), l13 = lh(&ms_font_13), b = 0, px = 6;
  if (lock_list) {
    t.k = box(h_body, w, h, NONE);
    lv_obj_set_style_border_side(t.k, LV_BORDER_SIDE_BOTTOM, 0); lv_obj_set_style_border_width(t.k, 1, 0); lv_obj_set_style_border_color(t.k, C(C_OUTLINE_V), 0);
    px = 4; h -= 1;
  } else { t.k = card(h_body, w, h); lv_obj_set_style_radius(t.k, 8, 0); b = BORDER_W; }
  lv_obj_set_pos(t.k, x, y);
  // not pressable(): its 44 px touch area reaches over the neighbours, and the item drawn last would take their touches
  lv_obj_add_flag(t.k, LV_OBJ_FLAG_CLICKABLE); lv_obj_set_ext_click_area(t.k, lock_list ? 0 : 2);
  lv_obj_set_style_bg_color(t.k, C(C_SURF_HST), LV_STATE_PRESSED); lv_obj_set_style_bg_opa(t.k, LV_OPA_COVER, LV_STATE_PRESSED);
  for (lv_event_code_t ev : { LV_EVENT_PRESSED, LV_EVENT_LONG_PRESSED, LV_EVENT_CLICKED }) lv_obj_add_event_cb(t.k, tile_cb, ev, (void*)(intptr_t)cell);
  int iw = w - 2 * b, ih = h - 2 * b;
  if (t.id == LT_NONE) { lv_obj_set_style_bg_opa(t.k, LV_OPA_TRANSP, 0); lv_obj_center(label(t.k, &ms_font_13, C_MUTED, "+")); return; }
  int right = iw - px;
  if (t.id == LT_DRIVE) {   // its own start and stop
    int bh = ih - (lock_list ? 2 : 6), bw = portrait() && !lock_list && w < DW - 40 ? 30 : bh > 34 ? bh : 34;
    t.btn = button(t.k, bw, bh, C_ACCENT, C_ON_ACCENT, nullptr, [](lv_event_t*) { if (!swiped()) drive_go(); }, nullptr);
    lv_obj_add_event_cb(t.btn, note_down, LV_EVENT_PRESSED, nullptr);
    lv_obj_set_style_radius(t.btn, 8, 0); lv_obj_set_pos(t.btn, iw - bw - (lock_list ? 0 : 3), lock_list ? 1 : 3);
    lv_obj_center(label(t.btn, &ms_font_13, C_ON_ACCENT, LV_SYMBOL_PLAY));
    right = iw - bw - 8;
  }
  t.one = ih < l13 + l11 - 2;   // the lines have a pixel of air each
  int y1 = t.one ? (ih - l13) / 2 : (ih - l13 - l11 < 0 ? 0 : (ih - l13 - l11) / 2), y2 = t.one ? y1 : ih - l11 - y1;
  if (!t.one && ih - l13 - l11 >= 6) { y1--; y2++; }
  const char* icon = LT[t.id].icon;
  t.ic = label(t.k, icon[0] == '#' ? &ms_font_13 : &ms_icons_14, C_ACCENT, icon);
  lv_obj_set_pos(t.ic, px + (icon[0] == '#' ? 2 : 0), icon[0] == '#' ? y1 : y1 + (l13 - 14) / 2);
  int tx = px + 18, col = t.one ? (iw > 260 ? 100 : 74) : 0; t.w = iw; t.x = t.one ? tx + col + 6 : tx;
  t.big = line(t.k, &ms_font_13, C_TEXT, tx, y1, t.one ? col : right - tx);
  t.sub = t.one ? line(t.k, &ms_font_13, C_MUTED, tx + col + 6, y1, right - tx - col - 6) : line(t.k, &ms_font_11, C_MUTED, lock_list ? tx : px, y2, right - (lock_list ? tx : px));
  if (is_chat(t.id)) {
    t.age = label(t.k, &ms_font_11, C_MUTED, ""); lv_obj_set_y(t.age, y1 + (l13 - l11));
    t.pill = box(t.k, 16, 14, C_ACCENT, 7); lv_obj_set_y(t.pill, y1 + (l13 - 14) / 2 + 1);
    lv_obj_center(label(t.pill, font11_normal(), C_ON_ACCENT, ""));
  }
}
static int shown_now() { int m = 0; for (int i = 0; i < 4; i++) if (ch[i].on) m |= 1 << i; return m; }
static void lk_tiles() {
  for (int i = 0; i < lt_n; i++) if (lt[i].k) lv_obj_delete(lt[i].k);
  lt_n = 0;
  collect_chats(); lt_shown = shown_now();
  int cell[CELLS], n = 0; bool room = false;
  for (int i = 0; i < CELLS; i++) {
    if (!lk_tile[i]) { if (!room) cell[n++] = i; room = true; continue; }          // one free place offers a new item
    if (lk_tile[i] >= LT_CH1 && lk_tile[i] <= LT_CH3 && !ch[lk_tile[i] - LT_DM].on) continue;   // no such channel: its place goes to the others
    cell[n++] = i;
  }
  const int pad = 6, gap = lock_list ? 0 : 5, iw = DW - 2 * pad;
  int top = h_top + 5, all = SH - lh(&ms_font_11) - 5 - top;
  // two in a row; upright the chats and the last odd one take a whole row, a list always does
  auto wide = [&](int k) { return lock_list || (portrait() && is_chat(lk_tile[cell[k]])); };
  int rows = 0; for (int k = 0; k < n; rows++) k += wide(k) || k + 1 >= n || wide(k + 1) ? 1 : 2;
  if (!rows) return;
  int h = (all - (rows - 1) * gap) / rows, spare = all - (rows - 1) * gap - h * rows, most = lock_list ? 44 : 56, y = top;
  if (h > most) { h = most; spare = 0; }
  for (int k = 0; k < n;) {
    int rh = h + (spare-- > 0 ? 1 : 0);
    if (wide(k) || k + 1 >= n || wide(k + 1)) { item(cell[k++], pad, y, iw, rh); }
    else { int w = (iw - gap) / 2; item(cell[k], pad, y, w, rh); item(cell[k + 1], pad + w + gap, y, iw - w - gap, rh); k += 2; }
    y += rh + gap;
  }
}
static const lv_font_t* clock_font() { return portrait() ? &ms_font_52c : &ms_font_64c; }
void build_home() {
  lk_load();
  // the whole panel, above the status strip and the tab bar (built after them)
  lv_obj_t* p = pages[P_HOME] = box(scr, DW, SH, C_BG);
  lv_obj_set_pos(p, 0, 0);
  lv_obj_add_flag(p, LV_OBJ_FLAG_HIDDEN);
  h_body = box(p, DW, SH, NONE);
  lv_obj_add_flag(h_body, LV_OBJ_FLAG_CLICKABLE);   // the clock: back to the page you came from
  lv_obj_add_event_cb(h_body, note_down, LV_EVENT_PRESSED, nullptr);
  lv_obj_add_event_cb(h_body, [](lv_event_t*) { if (!swiped()) nav_back(); }, LV_EVENT_CLICKED, nullptr);   // a swipe is no touch here either
  int lc = lh(clock_font()), l11 = lh(&ms_font_11), l13 = lh(&ms_font_13);
  h_time_y = 6; h_top = h_time_y + lc;
  h_time = label(h_body, clock_font(), C_TEXT, ""); lv_obj_set_pos(h_time, 8, h_time_y);
  h_ampm = label(h_body, &ms_font_11, C_MUTED, "");
  int y = h_time_y + (lc - l13 - 14 - 5) / 2; (void) l11;
  h_date = label(h_body, &ms_font_13, C_TEXT, ""); lv_obj_set_y(h_date, y);
  h_links = label(h_body, &ms_icons_14, C_MUTED, ""); lv_obj_set_y(h_links, y + l13 + 5);
  h_batt = label(h_body, &ms_font_11, C_TEXT, ""); lv_obj_set_y(h_batt, y + l13 + 5);
  h_hint = line(h_body, &ms_font_11, C_MUTED, 8, SH - l11 - 2, DW - 16);
  lv_obj_set_style_text_align(h_hint, LV_TEXT_ALIGN_CENTER, 0);
  lt_n = 0;   // the old objects went with the old screen
  lk_tiles();
}
bool home_shows(int kind, const uint8_t* key) {
  collect_chats();
  if (shown_now() != lt_shown) lk_tiles();   // a channel that had no message yet
  for (int i = 0; i < lt_n; i++) if (is_chat(lt[i].id)) {
    const Chat& c = ch[lt[i].id - LT_DM];
    if (c.on && c.kind == kind && (kind == 0 || !memcmp(c.key, key, 6))) return true;
  }
  return false;
}
static void lk_rebuild() { if (h_body) { lk_tiles(); refresh_home(); } }
void lock_changed() { lock_save(); lk_rebuild(); }

// ------------------------------------------------------------------ refresh
static int text_wide(const lv_font_t* f, const char* t) { return lv_text_get_width(t, strlen(t), f, 0); }
static void refresh_clock() {
  char buf[32], ap[4] = "";
  uint32_t now = rtc_clock.getCurrentTime();
  if (now <= 1700000000UL) { lbl_set(h_time, "--:--"); lbl_set(h_ampm, ""); lbl_set(h_date, "Clock not set"); }
  else {
    time_t tt = now; struct tm lt; localtime_r(&tt, &lt);
    fmt_clock(buf, sizeof(buf), now);
    if (!clock_24) strcpy(ap, lt.tm_hour < 12 ? "AM" : "PM");
    lbl_set(h_time, buf); lbl_set(h_ampm, ap);
    char wd[12], mo[8]; strftime(wd, sizeof(wd), "%a", &lt); strftime(mo, sizeof(mo), "%b", &lt);
    snprintf(buf, sizeof(buf), "%s, %s %d", wd, mo, lt.tm_mday); lbl_set(h_date, buf);
  }
  int tw = text_wide(clock_font(), lv_label_get_text(h_time));
  lv_obj_set_pos(h_ampm, 8 + tw + 5, h_time_y - 2);
  int room = DW - 8 - (8 + tw + 8);
  const char* d = lv_label_get_text(h_date);
  lv_obj_set_style_text_font(h_date, text_wide(&ms_font_13, d) <= room - (ap[0] ? 22 : 0) ? &ms_font_13 : font11_normal(), 0);
  lv_obj_set_x(h_date, DW - 8 - text_wide(lv_obj_get_style_text_font(h_date, 0), d));
}
static void refresh_state() {
  char buf[48]; int pct = batt_pct();
  snprintf(buf, sizeof(buf), "%s %d%%", pct > 80 ? LV_SYMBOL_BATTERY_FULL : pct > 60 ? LV_SYMBOL_BATTERY_3 : pct > 40 ? LV_SYMBOL_BATTERY_2 : pct > 15 ? LV_SYMBOL_BATTERY_1 : LV_SYMBOL_BATTERY_EMPTY, pct);
#ifdef MS_USB_ABOVE_MV
  if (on_usb()) strcpy(buf, LV_SYMBOL_USB " USB");
#endif
  lbl_set(h_batt, buf); lbl_color(h_batt, pct <= 15 ? C_DANGER : C_TEXT);
  int x = DW - 8 - text_wide(&ms_font_11, buf); lv_obj_set_x(h_batt, x);
  // what is linked now: phone, Wi-Fi, sharing. Nothing linked, nothing shown.
  buf[0] = 0;
  if (T->appConnected()) strlcat(buf, MSI_BLUETOOTH " ", sizeof(buf));
  if (MSWifi::connected()) strlcat(buf, MSI_WIFI " ", sizeof(buf));
  if (MSUplink::shareOn() && !portrait()) strlcat(buf, MSI_WORLD_UP " ", sizeof(buf));
  lbl_set(h_links, buf); lbl_color(h_links, C_GOOD);
  lv_obj_set_x(h_links, x - text_wide(&ms_icons_14, buf) - 2);
}
static void place_right(Tile& t, const char* age, int unread) {   // age and count at the right end of the headline
  char b[8]; snprintf(b, sizeof(b), unread > 99 ? "99+" : "%d", unread);
  lbl_set(t.age, age); lbl_set(lv_obj_get_child(t.pill, 0), unread ? b : "");
  int end = t.w - 6, pw = 0;
  if (unread) { pw = text_wide(font11_normal(), b) + 8; if (pw < 16) pw = 16; lv_obj_set_width(t.pill, pw); lv_obj_set_x(t.pill, end - pw); lv_obj_remove_flag(t.pill, LV_OBJ_FLAG_HIDDEN); pw += 4; }
  else lv_obj_add_flag(t.pill, LV_OBJ_FLAG_HIDDEN);
  int aw = age[0] ? text_wide(&ms_font_11, age) : 0; lv_obj_set_x(t.age, end - pw - aw);
  int room = end - pw - aw - (aw ? 5 : 0);
  lv_obj_set_width(t.one ? t.sub : t.big, room - t.x);
}
static void refresh_tile(Tile& t) {
  if (!t.id) return;
  if (is_chat(t.id)) {
    const Chat& c = ch[t.id - LT_DM]; bool hide = lock_active() || !lock_text; char age[12] = "", b[64];
    if (!c.on) { place_right(t, "", 0); lbl_set(t.big, lbl_fits(t.big, &ms_font_13, "Direct messages") ? "Direct messages" : "Direct"); lbl_set(t.sub, "No messages yet"); lbl_color(t.big, C_MUTED); return; }
    fmt_age(age, sizeof(age), c.when);
    const char* nm = c.kind == 1 && c.name[0] == '#' ? c.name + 1 : c.name;   // the icon is the #
    place_right(t, age, c.unread);   // first: it sets the room for the name
    if (hide && c.kind == 0) strlcpy(b, "Direct messages", sizeof(b)); else if (c.others) snprintf(b, sizeof(b), "%s +%d", nm, c.others); else strlcpy(b, nm, sizeof(b));
    if (!t.one && !lbl_fits(t.big, &ms_font_11, nm)) place_right(t, "", c.unread);   // a long name matters more than the age
    if (!lbl_fits(t.big, &ms_font_13, b)) strlcpy(b, hide && c.kind == 0 ? "Direct" : nm, sizeof(b));   // the count says how many too
    lbl_set_fit(t.big, &ms_font_13, &ms_font_11, b);
    if (hide) { if (c.unread) snprintf(b, sizeof(b), c.unread == 1 ? "%d new message" : "%d new messages", c.unread); else strcpy(b, "Nothing new"); }
    lbl_set(t.sub, hide ? b : c.text);
    lbl_color(t.big, C_TEXT); lbl_color(t.sub, c.unread ? C_TEXT : C_MUTED);
    return;
  }
  Say o; say(t.id, o);
  lbl_set_fit(t.big, &ms_font_13, &ms_font_11, o.big2 && !lbl_fits(t.big, &ms_font_13, o.big) ? o.big2 : o.big); lbl_color(t.big, o.col);
  if (t.id == LT_RADIO && !lbl_fits(t.sub, lv_obj_get_style_text_font(t.sub, 0), o.sub2)) snprintf(o.sub2, sizeof(o.sub2), "SF%d", T->prefs()->sf);
  lbl_set(t.sub, o.sub2[0] && !lbl_fits(t.sub, lv_obj_get_style_text_font(t.sub, 0), o.sub) ? o.sub2 : o.sub);
  if (t.btn) {
    bool on = MSDrive::state() != MSDrive::IDLE; lv_obj_t* l = lv_obj_get_child(t.btn, 0);
    lbl_set(l, on ? LV_SYMBOL_STOP : LV_SYMBOL_PLAY); lv_obj_set_style_bg_color(t.btn, C(on ? C_DANGER : C_ACCENT), 0);
  }
}
static void refresh_hint() {
  bool lit = hint_until && (int32_t)(hint_until - millis()) > 0;
  if (!lit) hint_until = 0;
#ifdef MS_NO_TOUCH
  const char* what = "OK opens, the menu key changes, Back goes back";
#else
  const char* what = "Touch to open, hold to change, clock to go back";
#endif
  if (touch_waits()) what = "Press the button to wake";
  else if (!lbl_fits(h_hint, &ms_font_11, what)) what =
#ifdef MS_NO_TOUCH
    "OK: open. Menu key: change";
#else
    "Touch: open. Hold: change";
#endif
  lbl_set(h_hint, what);
  lbl_color(h_hint, lit ? C_ACCENT : C_MUTED);
}
void home_wake_hint() { if (h_body) { hint_until = (millis() + 2000) | 1; refresh_hint(); } }

void refresh_home() {
  if (!h_body) return;
  refresh_clock();
  refresh_state();
  collect_chats();
  if (shown_now() != lt_shown) lk_tiles();
  for (int i = 0; i < lt_n; i++) refresh_tile(lt[i]);
  refresh_hint();
}

// ------------------------------------------------------------------ background work
static void update_near(double lat, double lon) {
  const char *nm, *st; float km;
  near_short[0] = 0;
  if (!MSPlaces::nearest(lat, lon, &nm, &st, &km)) near_text[0] = 0;
  else if (km < 3) snprintf(near_text, sizeof(near_text), "In %s, %s", nm, st);
  else if (km < 200) snprintf(near_text, sizeof(near_text), "Near %s, %s · %.0f km", nm, st, km);
  else snprintf(near_text, sizeof(near_text), "No listed US place within 200 km");
  if (near_text[0] && km < 200) snprintf(near_short, sizeof(near_short), "%s, %s", nm, st);
}

// "Choose what Home shows" is gone since v2: its saved choice (NVS "mshome") is wiped once
static void forget_old_prefs() {
  Preferences p;
  bool had = false;
  if (p.begin("mshome", true)) { had = p.isKey("mask") || p.isKey("chart"); p.end(); }
  if (had && p.begin("mshome", false)) { p.clear(); p.end(); }
}

// ------------------------------------------------------------------ region data: refresh on request and every 6 hours
// Repeater names and positions (hop names in Message Details, Packets, Discover, map markers) and coverage come from
// MSMapNet's overlays; before this they were fetched only while the Map page was open (Andy, 2026-11-29).
static bool rg_want = false;          // a refresh asked for: overlays after the Home figures
static char rg_seen[16] = "";         // overlay region last seen: a new region fetches at once
static uint32_t rg_next = 0;
static const uint32_t RG_EVERY_S = 6UL * 3600, RG_RETRY_MS = 30UL * 60 * 1000;

void region_refresh_all() { MSNetStats::refreshNow(); rg_want = true; }
bool region_refreshing() { return rg_want || MSNetStats::busy() || MSMapNet::overlayBusy(); }

static void region_loop(uint32_t now) {
  if (!MSWifi::connected() || MSNetStats::busy() || MSMapNet::overlayBusy()) return;
  const char* r = MSMapNet::region();
  if (!r[0]) return;
  bool changed = strcmp(r, rg_seen) != 0;
  uint32_t fetched = MSMapNet::overlayFetchedAt(), rtc = rtc_clock.getCurrentTime();
  bool old = !fetched || rtc < fetched || rtc - fetched > RG_EVERY_S;
  bool due = (int32_t)(now - rg_next) >= 0;
  if (!(rg_want || changed || (old && due))) return;
  double la, lo;
  if (!my_position(la, lo)) {
    const MSNetStats::Data& d = MSNetStats::data();
    if (d.slug[0] && strcmp(d.slug, r) == 0) { la = (d.bbox[1] + d.bbox[3]) / 2; lo = (d.bbox[0] + d.bbox[2]) / 2; }
    else { la = 0; lo = 0; }
  }
  strncpy(rg_seen, r, sizeof(rg_seen) - 1);
  rg_want = false;
  rg_next = now + RG_RETRY_MS;
  MSMapNet::fetchOverlays(la, lo);
}

void home_loop() {
  static bool started = false; static uint32_t next_pos = 0;
  if (!started) { started = true; forget_old_prefs(); MSSensorLog::begin(T->sensors(), T->board()); }
  MS_PROF("h.sensorlog", MSSensorLog::loop());
  uint32_t now = millis();
  if (hint_until && (int32_t)(now - hint_until) >= 0) refresh_hint();
  static bool asked = false; bool ask = drive_asking(); if (asked && !ask) refresh_home(); asked = ask;
  if ((int32_t)(now - next_pos) >= 0) {
    next_pos = now + 10000;
    double la, lo;
    bool ok = my_position(la, lo);
    MSNetStats::setPositionGps(ok && my_position_source() == POS_GPS);
    MSNetStats::setPosition(ok, la, lo);
    if (ok && (fabs(la - near_lat) > 0.005 || fabs(lo - near_lon) > 0.005)) { near_lat = la; near_lon = lo; MS_PROF("h.near", update_near(la, lo)); }
    if (!ok) near_text[0] = near_short[0] = 0, near_lat = near_lon = 1000;
  }
  MS_PROF("h.netstats", MSNetStats::loop());
  static Page shown = P_HOME; static bool was = false;
  bool busy = region_refreshing();
  MS_PROF("h.region", region_loop(now));
  if (cur_page == P_SETTINGS && (busy != was || shown != cur_page)) refresh_page(P_SETTINGS, false);
  was = busy; shown = cur_page;
}

// ------------------------------------------------------------------ console
bool home_console(const char* cmd, const char* arg) {
  if (strcmp(cmd, "home") == 0) {
    if (h_body) {
      Serial.printf("HOME near=\"%s\" date=\"%s\" time=\"%s %s\" batt=\"%s\" hint=\"%s\" unread=%d\n", near_text, lv_label_get_text(h_date), lv_label_get_text(h_time),
                    lv_label_get_text(h_ampm), lv_label_get_text(h_batt), lv_label_get_text(h_hint), T->unread());
      for (int i = 0; i < lt_n; i++) Serial.printf("HOME %s \"%s\" \"%s\"\n", LT[lt[i].id].title, lt[i].big ? lv_label_get_text(lt[i].big) : "", lt[i].sub ? lv_label_get_text(lt[i].sub) : "");
    }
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
    else if (arg && strncmp(arg, "region ", 7) == 0) {   // net region auto | net region <slug>: the region set by hand
      MSNetStats::setManualRegion(strcmp(arg + 7, "auto") == 0 ? "" : arg + 7);
      Serial.printf("OK region %s\n", MSNetStats::manualRegion()[0] ? MSNetStats::manualRegion() : "automatic (from the position)");
    }
    else if (arg && strcmp(arg, "refresh") == 0) { MSNetStats::refreshNow(); Serial.println("OK refresh queued"); }
    else Serial.printf("NET %s busy=%d\n", MSNetStats::stateText(), MSNetStats::busy());
    return true;
  }
  return false;
}

bool audit_console(const char* cmd, const char* arg);   // MSUIAudit.cpp
bool consoleExtra(const char* cmd, const char* arg) {
  return audit_console(cmd, arg) || home_console(cmd, arg) || tile_console(cmd, arg) || chat_console(cmd, arg) || rftools_console(cmd, arg) || radio_console(cmd, arg) || setup_console(cmd, arg) ||
         MSScopes::console(cmd, arg) || sos_console(cmd, arg) || quick_console(cmd, arg);
}

}  // namespace MSUI
