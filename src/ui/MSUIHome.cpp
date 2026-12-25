// Home: what the screen shows while nobody uses the radio (Settings > Screen > Idle screen), dimmed. From top to bottom:
// date, phone link and battery; the clock; a running drive; the newest unread messages; and how to wake the screen, which
// is always there. A touch (or the button) wakes the radio on the page you came from. Radio figures live on Radio
// statistics. The background work that every page needs (nearest place, sensor log, region data) runs from home_loop().
#include "MSScopes.h"
#include "MSUIPriv.h"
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

static lv_obj_t *h_body = nullptr, *h_date, *h_link, *h_batt, *h_time, *h_ampm, *h_drive, *h_none, *h_hint, *h_hint_l;
static const int MSG_MAX = 5;
struct MsgRow { lv_obj_t *who, *age, *text; };
static MsgRow h_msg[MSG_MAX];
static int h_rows = 0;            // message rows that fit this screen
static uint32_t hint_until = 0;   // the hint is lit until then
static char near_text[64] = "";   // console: "In Evanston, IL", refreshed when the position moves
static double near_lat = 1000, near_lon = 1000;

// ------------------------------------------------------------------ build
void build_home() {
  // the whole panel, above the status strip and the tab bar (built after them)
  lv_obj_t* p = pages[P_HOME] = box(scr, DW, SH, C_BG);
  lv_obj_set_pos(p, 0, 0);
  lv_obj_add_flag(p, LV_OBJ_FLAG_HIDDEN);
  h_body = box(p, DW, SH, NONE);
  lv_obj_add_flag(h_body, LV_OBJ_FLAG_CLICKABLE);   // awake (console "page home"): a tap goes back
  lv_obj_add_event_cb(h_body, [](lv_event_t*) { nav_back(); }, LV_EVENT_CLICKED, nullptr);
  const int X = 10, W = DW - 2 * X;
  const int l52 = lh(&ms_font_52c), l13 = lh(&ms_font_13), l11 = lh(&ms_font_11);
  int y = 6;
  h_date = line(h_body, &ms_font_13, C_TEXT, X, y, W - 90);
  h_batt = label(h_body, &ms_font_13, C_TEXT, "");
  h_link = label(h_body, &ms_icons_14, C_ACCENT, MSI_BLUETOOTH);
  y += l13 + (portrait() ? 14 : 8);
  h_time = label(h_body, &ms_font_52c, C_TEXT, "");
  lv_obj_set_y(h_time, y);
  h_ampm = label(h_body, &ms_font_13, C_TEXT, "");
  lv_obj_set_y(h_ampm, y + 4);
  y += l52 + (portrait() ? 10 : 0);
  h_drive = line(h_body, &ms_font_13, C_AREA_DRIVE, X, y, W);
  lv_obj_set_style_text_align(h_drive, LV_TEXT_ALIGN_CENTER, 0);
  y += l13 + 4;
  int hh = l13 + 14, bottom = SH - hh - 8;   // the hint, always at the bottom
  int rh = l13 + l11 + 6;
  h_rows = (bottom - y) / rh; if (h_rows > MSG_MAX) h_rows = MSG_MAX;
  for (int i = 0; i < h_rows; i++) {
    MsgRow& r = h_msg[i]; int ry = y + i * rh;
    r.who = line(h_body, &ms_font_11, C_ACCENT, X, ry, W - 44);
    r.age = line(h_body, &ms_font_11, C_MUTED, X + W - 40, ry, 40);
    lv_obj_set_style_text_align(r.age, LV_TEXT_ALIGN_RIGHT, 0);
    r.text = line(h_body, &ms_font_13, C_TEXT, X, ry + l11, W);
  }
  h_none = line(h_body, &ms_font_13, C_MUTED, X, y + ((bottom - y) - l13) / 2, W);
  lv_obj_set_style_text_align(h_none, LV_TEXT_ALIGN_CENTER, 0);
  h_hint = box(h_body, W, hh, C_SURF_HI, hh / 2);
  lv_obj_set_pos(h_hint, X, SH - hh - 6);
  h_hint_l = label(h_hint, &ms_font_13, C_TEXT, "");
  lv_obj_center(h_hint_l);
}

// ------------------------------------------------------------------ refresh
static void refresh_clock() {
  char buf[32], ap[4] = "";
  uint32_t now = rtc_clock.getCurrentTime();
  if (now <= 1700000000UL) { lbl_set(h_time, "--:--"); lbl_set(h_ampm, ""); lbl_set(h_date, "Clock not set"); return; }
  time_t tt = now; struct tm lt; localtime_r(&tt, &lt);
  fmt_clock(buf, sizeof(buf), now);
  if (!clock_24) strcpy(ap, lt.tm_hour < 12 ? "AM" : "PM");
  bool moved = lbl_set(h_time, buf);
  if (lbl_set(h_ampm, ap) || moved) {   // the time and AM / PM together in the middle
    int tw = lv_text_get_width(buf, strlen(buf), &ms_font_52c, 0), aw = ap[0] ? lv_text_get_width(ap, 2, &ms_font_13, 0) + 5 : 0;
    int x = (DW - tw - aw) / 2;
    lv_obj_set_x(h_time, x); lv_obj_set_x(h_ampm, x + tw + 5);
  }
  strftime(buf, sizeof(buf), portrait() ? "%a, %b " : "%A, %b ", &lt);
  char d[4]; snprintf(d, sizeof(d), "%d", lt.tm_mday); strlcat(buf, d, sizeof(buf));
  lbl_set(h_date, buf);
}

static void refresh_state() {
  char buf[96];
  int pct = batt_pct();
  snprintf(buf, sizeof(buf), "%s %d%%", pct > 80 ? LV_SYMBOL_BATTERY_FULL : pct > 60 ? LV_SYMBOL_BATTERY_3 : pct > 40 ? LV_SYMBOL_BATTERY_2 : pct > 15 ? LV_SYMBOL_BATTERY_1 : LV_SYMBOL_BATTERY_EMPTY, pct);
  lbl_set(h_batt, buf);
  lbl_color(h_batt, pct <= 15 ? C_DANGER : C_TEXT);
  int bx = DW - 10 - lv_text_get_width(buf, strlen(buf), &ms_font_13, 0);
  lv_obj_set_pos(h_batt, bx, 6);
  lv_obj_set_pos(h_link, bx - 22, 6 + (lh(&ms_font_13) - 14) / 2);
  if (T->appConnected()) lv_obj_remove_flag(h_link, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(h_link, LV_OBJ_FLAG_HIDDEN);
  MSDrive::State ds = MSDrive::state();
  if (ds != MSDrive::IDLE) {
    MSDrive::Stats st; MSDrive::stats(st);
    snprintf(buf, sizeof(buf), "%s · %lu of %lu heard", ds == MSDrive::PAUSED ? "Drive paused" : "Driving", (unsigned long)st.heard, (unsigned long)st.pings);
    lbl_set(h_drive, buf); lbl_color(h_drive, C_AREA_DRIVE);
  }
}

// the newest unread messages, as many as fit; with a screen PIN only how many there are
static void refresh_messages() {
  int n = T->unread(), at = 0;
  char buf[96], age[12];
  if (!lock_active())
    for (int i = T->messageCount() - 1; i >= 0 && at < h_rows && at < n; i--) {
      const MSMessage* m = T->message(i);
      if ((m->flags & 1) || (m->kind != MK_DM_IN && m->kind != MK_CH_IN && m->kind != MK_ROOM_IN)) continue;
      if (m->kind == MK_CH_IN && !UITask::chanCurrent(m)) continue;
      if (m->kind == MK_CH_IN && MSInboxCore::pingShape(m->text, strlen(m->text))) continue;   // a drive ping stored by an older version: not a message
      if (m->id <= T->readMark(UITask::convKindOf(m->kind), m->key)) continue;
      MsgRow& r = h_msg[at++];
      if (m->kind != MK_DM_IN && m->sender[0]) snprintf(buf, sizeof(buf), "%s · %s", m->peer, m->sender);
      else snprintf(buf, sizeof(buf), "%s", m->peer);
      lbl_set(r.who, buf);
      fmt_age(age, sizeof(age), msWhen(m)); lbl_set(r.age, age);
      lbl_set(r.text, m->text);
    }
  for (int i = at; i < h_rows; i++) { lbl_set(h_msg[i].who, ""); lbl_set(h_msg[i].age, ""); lbl_set(h_msg[i].text, ""); }
  if (MSDrive::state() == MSDrive::IDLE) {   // more than fit: how many
    if (at && n > at) snprintf(buf, sizeof(buf), "%d new messages", n); else buf[0] = 0;
    lbl_set(h_drive, buf); lbl_color(h_drive, C_MUTED);
  }
  if (at) lbl_set(h_none, "");
  else if (!n) lbl_set(h_none, "No new messages");
  else { snprintf(buf, sizeof(buf), "%d new message%s", n, n == 1 ? "" : "s"); lbl_set(h_none, buf); }
  lbl_color(h_none, n ? C_TEXT : C_MUTED);
}

static void refresh_hint() {
  bool lit = hint_until && (int32_t)(hint_until - millis()) > 0;
  if (!lit) hint_until = 0;
  lbl_set(h_hint_l, wake_button_only ? "Press the button to wake" : "Touch to wake");
  lv_obj_set_style_bg_color(h_hint, C(lit ? C_ACCENT : C_SURF_HI), 0);
  lbl_color(h_hint_l, lit ? C_ON_ACCENT : C_TEXT);
}
void home_wake_hint() { if (h_body) { hint_until = (millis() + 2000) | 1; refresh_hint(); } }

void refresh_home() {
  if (!h_body) return;
  refresh_clock();
  refresh_state();
  refresh_messages();
  refresh_hint();
}

// ------------------------------------------------------------------ background work
static void update_near(double lat, double lon) {
  const char *nm, *st; float km;
  if (!MSPlaces::nearest(lat, lon, &nm, &st, &km)) near_text[0] = 0;
  else if (km < 3) snprintf(near_text, sizeof(near_text), "In %s, %s", nm, st);
  else if (km < 200) snprintf(near_text, sizeof(near_text), "Near %s, %s · %.0f km", nm, st, km);
  else snprintf(near_text, sizeof(near_text), "No listed US place within 200 km");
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
  if ((int32_t)(now - next_pos) >= 0) {
    next_pos = now + 10000;
    double la, lo;
    bool ok = my_position(la, lo);
    MSNetStats::setPositionGps(ok && my_position_source() == POS_GPS);
    MSNetStats::setPosition(ok, la, lo);
    if (ok && (fabs(la - near_lat) > 0.005 || fabs(lo - near_lon) > 0.005)) { near_lat = la; near_lon = lo; MS_PROF("h.near", update_near(la, lo)); }
    if (!ok) near_text[0] = 0, near_lat = near_lon = 1000;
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
      Serial.printf("HOME near=\"%s\" date=\"%s\" time=\"%s %s\" batt=\"%s\" drive=\"%s\" hint=\"%s\"\n", near_text, lv_label_get_text(h_date), lv_label_get_text(h_time),
                    lv_label_get_text(h_ampm), lv_label_get_text(h_batt), lv_label_get_text(h_drive), lv_label_get_text(h_hint_l));
      Serial.printf("HOME unread=%d rows=%d none=\"%s\"\n", T->unread(), h_rows, lv_label_get_text(h_none));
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
  return audit_console(cmd, arg) || home_console(cmd, arg) || tile_console(cmd, arg) || chat_console(cmd, arg) || rftools_console(cmd, arg) || radio_console(cmd, arg) ||
         MSScopes::console(cmd, arg) || sos_console(cmd, arg) || quick_console(cmd, arg);
}

}  // namespace MSUI
