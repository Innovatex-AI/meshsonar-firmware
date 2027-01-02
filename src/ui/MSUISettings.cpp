// Settings (screen and text, notifications, Bluetooth, radio, position and privacy, clock, battery, device), GPS, own sensors,
// the lock screen and per-chat mute. Mesh settings go through MeshCore's companion commands (MSCmd), so
// MeshCore saves them itself; display, lock and notification settings are ours and live in NVS "msui".
#include "MSBig.h"
#include "MSUplink.h"
#include "MSBoard.h"
#include "MSUIPriv.h"
#include "MSKit.h"
#include "MSIcons.h"
void ble_apply_pin(uint32_t pin);   // UITask.cpp: set the pairing PIN now (BLE builds)
#include "MSCmd.h"
#include "MSScopes.h"
#include "MSKeyboard.h"
#include "MSTouch.h"
#include "MSImu.h"
#include "MSWifi.h"
#include "MSNetStats.h"
#include "MSMapNet.h"
#include "MSHomeData.h"
#include "MSUnits.h"
#include "MSRfMath.h"
#include <Preferences.h>
#include <math.h>
#include <stdarg.h>
#include <SHA256.h>
#include <helpers/sensors/LPPDataHelpers.h>
#include <time.h>
#include "MSUIHwCheck.h"
#include "MSKeysTDeck.h"

LV_FONT_DECLARE(ms_font_11_l);   // Large text set (Settings > Text size), global like the other fonts
LV_FONT_DECLARE(ms_font_13_l);
LV_FONT_DECLARE(ms_font_15b_l);

namespace MSUI {

uint32_t screen_timeout_ms = 120000;
bool channel_banners = true;
bool word_row_on = true;
bool kb_t9 = false;
#ifndef MS_BATT_FULL_MV
#define MS_BATT_FULL_MV 4150
#endif
uint16_t batt_empty_mv = 3300, batt_full_mv = MS_BATT_FULL_MV;
bool screensaver_on = false;
uint8_t btn_double_action = 0;
bool wake_button_only = false;
bool font_large = false;
bool clock_24 = false;   // Settings > Clock > 24-hour clock; 12-hour (1:05 PM) by default, as the app (2.1.0)
static int tz_idx = 0;
static uint8_t lock_hash[8]; static bool lock_set = false; static bool locked = false;

static const uint32_t TIMEOUTS[6] = { 30000, 60000, 120000, 300000, 600000, 0 };
static const char* TIMEOUT_NAMES[6] = { "30 s", "1 min", "2 min", "5 min", "10 min", "Never" };
static const char* TZ_NAMES[] = { "Eastern", "Central", "Mountain", "Arizona", "Pacific", "Alaska", "Hawaii", "UTC",
                                  "Atlantic", "Newfoundland", "Saskatchewan",   // the saved number is the place in this list: add at the end
                                  "Manitoba", "Alberta, N.W.T.", "British Columbia, Yukon" };   // no clock changes there since November 1, 2026 (Yukon 2020)
static const char* TZ_RULES[] = { "EST5EDT,M3.2.0,M11.1.0", "CST6CDT,M3.2.0,M11.1.0", "MST7MDT,M3.2.0,M11.1.0", "MST7",
                                   "PST8PDT,M3.2.0,M11.1.0", "AKST9AKDT,M3.2.0,M11.1.0", "HST10", "UTC0",
                                   "AST4ADT,M3.2.0,M11.1.0", "NST3:30NDT,M3.2.0,M11.1.0", "CST6",
                                   "EST5", "CST6", "MST7" };
static const uint8_t TZ_SHOW[] = { 9, 8, 0, 11, 1, 10, 12, 2, 3, 13, 4, 5, 6, 7 };   // the order on the screen, east to west
static const int TZ_N = sizeof(TZ_NAMES) / sizeof(TZ_NAMES[0]);
static_assert(sizeof(TZ_RULES) == sizeof(TZ_NAMES) && sizeof(TZ_SHOW) == TZ_N, "one rule and one place for each zone");

// ------------------------------------------------------------------ stored settings
#ifdef MS_BOARD_TDECK
static bool screen_inverted = false;   // some T-Deck screens show a negative
#endif
static void save_settings() {
  Preferences p;
  if (!p.begin("msui", false)) return;
  p.putUInt("scrto", screen_timeout_ms); p.putBool("chbn", channel_banners); p.putUChar("tz", tz_idx);
  p.putBool("lset", lock_set); p.putBytes("lhash", lock_hash, 8);
  p.putUShort("bempty", batt_empty_mv); p.putUShort("bfull", batt_full_mv);
  p.putBool("saver", screensaver_on); p.putUChar("btn2", btn_double_action); p.putBool("wakebtn", wake_button_only); p.putBool("fontl", font_large); p.putBool("c24", clock_24);
  p.putBool("dmretry", T->autoRetry()); p.putBool("words", word_row_on);
#ifdef MS_BOARD_TDECK
  p.putBool("inv", screen_inverted);
#endif
  p.end();
}

// ------------------------------------------------------------------ font size
// The Large set is the same Barlow faces two or three pixels bigger (lv_font_conv, see src/fonts headers). Every screen
// uses &ms_font_11 / 13 / 15b, so the glyph sets are swapped inside those font objects and the screens rebuilt.
static lv_font_t n11, n13, n15; static bool fonts_saved = false;
const lv_font_t* font11_normal() { return fonts_saved ? &n11 : &ms_font_11; }
void fonts_apply(bool large) {
  if (!fonts_saved) { n11 = ms_font_11; n13 = ms_font_13; n15 = ms_font_15b; fonts_saved = true; }
  lv_font_t* f11 = (lv_font_t*)&ms_font_11; lv_font_t* f13 = (lv_font_t*)&ms_font_13; lv_font_t* f15 = (lv_font_t*)&ms_font_15b;
  *f11 = large ? ms_font_11_l : n11;
  *f13 = large ? ms_font_13_l : n13;
  *f15 = large ? ms_font_15b_l : n15;
  // behind each: its accented letters (ms_latin_*), then every emoji (MSEmoji.cpp)
}

// ------------------------------------------------------------------ battery scale
int batt_percent(int mv) {
  return MSRf::batteryPercent(mv, batt_empty_mv, batt_full_mv);
}

// ------------------------------------------------------------------ clock: is it set, and what set it
// MeshCore and our Wi-Fi code set the RTC directly, so the source is worked out from what changed when the clock moved:
// a jump while internet time just synced = NTP, a GPS fix held for 10 s = GPS (MeshCore's GPS code syncs the clock
// once the fix is valid), a jump while the phone app is connected = phone app (CMD_SET_DEVICE_TIME). A clock already
// valid at start is an estimate (kept across a restart, or MeshCore's guess from the newest contact).
static const uint32_t T2025 = 1735689600UL;   // 2025-01-01 00:00 UTC
enum { CS_NONE, CS_EST, CS_GPS, CS_NTP, CS_APP, CS_MESH, CS_SAVED, CS_MANUAL };
static uint8_t clk_src = CS_NONE;
static bool clk_manual_pending = false, clk_app_pending = false;
// The clock survives a power-off without Wi-Fi: once it is set, the time is written to NVS (msui/clkt) every minute;
// at start, a clock that is not set (a power-on loses the ESP32's own time) is restored from it ("Saved": it is behind by
// however long the radio was off, until GPS, the phone app or Wi-Fi corrects it). Settings > Clock sets it by hand.
static void clock_save(uint32_t t) { Preferences p; if (p.begin("msui", false)) { p.putUInt("clkt", t); p.end(); } }
bool clock_set() { return rtc_clock.getCurrentTime() >= T2025; }
bool clockTrusted() { return clock_set() && (clk_src == CS_GPS || clk_src == CS_NTP || clk_src == CS_APP || clk_src == CS_MANUAL); }
void clockSetByApp() { clk_app_pending = true; }   // clock_watch takes it from here
const char* clock_source() {
  if (!clock_set()) return "Not set";
  switch (clk_src) {
    case CS_GPS: return "GPS"; case CS_NTP: return "Internet (NTP)"; case CS_APP: return "Phone app";
    case CS_MESH: return "Mesh"; case CS_SAVED: return "Saved, may be behind"; case CS_MANUAL: return "Set by hand"; default: return "Estimated";
  }
}
void clock_watch(uint32_t now) {
  static uint32_t last_ms = 0, last_t = 0, gps_since = 0; static bool ntp_was = false;
  if (last_ms && now - last_ms < 1000) return;
  uint32_t t = rtc_clock.getCurrentTime();
  bool ntp = MSWifi::timeSynced();
  LocationProvider* lp = T && T->sensors() ? T->sensors()->getLocationProvider() : nullptr;
  bool gps = lp && T->prefs()->gps_enabled && lp->isValid();
  if (gps) { if (!gps_since) gps_since = now ? now : 1; } else gps_since = 0;
  static uint32_t saved_ms = 0;
  if (!last_ms) {
    // after a restart the ESP32 keeps only the time last *set* (MeshCore's RTC backup), which can be well behind;
    // the time saved every 10 minutes is newer then, and a clock never runs backwards across a restart
    Preferences p; uint32_t st = 0;
    if (p.begin("msui", true)) { st = p.getUInt("clkt", 0); p.end(); }
    if (st >= T2025 && st > t + 60) { rtc_clock.setCurrentTime(st); t = st; clk_src = CS_SAVED; Serial.printf("CLOCK restored from saved time %lu\n", (unsigned long)st); }
    else if (t >= T2025) clk_src = CS_EST;
    saved_ms = now ? now : 1;
  } else if (clk_manual_pending) {
    int32_t by = (int32_t)(t - (last_t + (now - last_ms) / 1000));
    bool was = clockTrusted();
    clk_manual_pending = false; clk_src = CS_MANUAL; clock_save(t); saved_ms = now ? now : 1;
    Serial.printf("CLOCK set by hand: %lu\n", (unsigned long)t);
    if (T && (by > 5 || by < -5)) T->clockMoved(by, was);
  } else {
    int32_t drift = (int32_t)(t - (last_t + (now - last_ms) / 1000));
    if (drift > 5 || drift < -5) {
      bool was = clockTrusted();
      if (clk_app_pending) clk_src = CS_APP;
      else if (ntp && !ntp_was) clk_src = CS_NTP;
      else if (gps) clk_src = CS_GPS;
      else if (T && T->appConnected()) clk_src = CS_APP;
      else clk_src = CS_MESH;
      Serial.printf("CLOCK set by %s (moved %ld s)\n", clock_source(), (long)drift);
      if (T) T->clockMoved(drift, was);
    } else if (ntp && !ntp_was && t >= T2025) clk_src = CS_NTP;
    else if (clk_app_pending && t >= T2025 && !clockTrusted()) {   // the phone says the time was right already
      clk_src = CS_APP;
      Serial.println("CLOCK confirmed by Phone app");
    }
    clk_app_pending = false;
  }
  if (gps_since && now - gps_since > 10000 && t >= T2025 && clk_src != CS_GPS) clk_src = CS_GPS;
  static bool trusted = false;
  if (T && !trusted && clockTrusted()) T->clockMoved(0, false);   // it was right all along: the times are good
  trusted = clockTrusted();
  if (t >= T2025 && now - saved_ms > 60000UL) { clock_save(t); saved_ms = now ? now : 1; }
  ntp_was = ntp; last_ms = now ? now : 1; last_t = t;
}
// Settings > Clock: "YYYY-MM-DD HH:MM" in the chosen time zone
static void clock_manual_done(const char* text) {
  int y, mo, d, h, mi;
  if (!text || sscanf(text, "%d-%d-%d %d:%d", &y, &mo, &d, &h, &mi) != 5 || y < 2025 || y > 2099 || mo < 1 || mo > 12 ||
      d < 1 || d > 31 || h < 0 || h > 23 || mi < 0 || mi > 59) {
    toast("Clock not changed", "Type it as 2026-11-29 14:05", -1); return;
  }
  struct tm lt = {}; lt.tm_year = y - 1900; lt.tm_mon = mo - 1; lt.tm_mday = d; lt.tm_hour = h; lt.tm_min = mi; lt.tm_isdst = -1;
  time_t t = mktime(&lt);   // local time in the chosen zone (TZ is set by apply_time_zone)
  if (t < (time_t)T2025) { toast("Clock not changed", "Type it as 2026-11-29 14:05", -1); return; }
  rtc_clock.setCurrentTime((uint32_t)t);
  clk_manual_pending = true; clock_save((uint32_t)t);
  toast("Clock set", "GPS, Wi-Fi or the phone app will correct it if they know better", -1);
}
void set_screen_timeout(uint32_t ms) { screen_timeout_ms = ms; save_settings(); }
void settings_save_now() { save_settings(); }

void apply_time_zone() { setenv("TZ", TZ_RULES[tz_idx], 1); tzset(); }

void settings_load() {
  theme_load();   // colours first: everything built after this uses them
  Preferences p;
  if (p.begin("msui", true)) {
    screen_timeout_ms = p.getUInt("scrto", 120000);
    brightness_load(p.getUChar("bri", 0));
    channel_banners = p.getBool("chbn", true);
    tz_idx = p.getUChar("tz", 0) % TZ_N;
    lock_set = p.getBool("lset", false);
    if (p.getBytesLength("lhash") == 8) p.getBytes("lhash", lock_hash, 8);
    batt_empty_mv = p.getUShort("bempty", 3300); batt_full_mv = p.getUShort("bfull", MS_BATT_FULL_MV);
    screensaver_on = p.getBool("saver", false);
    btn_double_action = p.getUChar("btn2", 0) & 3;
    wake_button_only = p.getBool("wakebtn", false);
    font_large = p.getBool("fontl", false);
    clock_24 = p.getBool("c24", false);
    word_row_on = p.getBool("words", true); kb_t9 = p.getBool("t9", false);
#ifdef MS_BOARD_TDECK
    screen_inverted = p.getBool("inv", false);
    if (screen_inverted) display()->invertColors(true);
#endif
    T->setAutoRetry(p.getBool("dmretry", true));   // Auto-retry DMs (MSRetry), default On
    p.end();
  }
  MSUnits::load();
  apply_time_zone();
  fonts_apply(font_large);
  notify_load();
}

// ------------------------------------------------------------------ per-chat mute (NVS "msmute", up to 32 chats)
struct MuteEnt { uint8_t kind; uint8_t key[6]; };
static MuteEnt mutes[32]; static int nmute = -1;
static void mute_load() {
  nmute = 0;
  Preferences p;
  if (p.begin("msmute", true)) {
    size_t n = p.getBytesLength("m");
    if (n && n <= sizeof(mutes) && n % sizeof(MuteEnt) == 0) { p.getBytes("m", mutes, n); nmute = n / sizeof(MuteEnt); }
    p.end();
  }
}
static bool mute_match(const MuteEnt& m, int kind, const uint8_t* key) {
  return m.kind == kind && (kind == 1 ? m.key[0] == key[0] : memcmp(m.key, key, 6) == 0);
}
bool chat_muted(int kind, const uint8_t* key) {
  if (nmute < 0) mute_load();
  for (int i = 0; i < nmute; i++) if (mute_match(mutes[i], kind, key)) return true;
  return false;
}
bool toggle_chat_mute(int kind, const uint8_t* key) {
  if (nmute < 0) mute_load();
  bool now_muted;
  int at = -1;
  for (int i = 0; i < nmute; i++) if (mute_match(mutes[i], kind, key)) at = i;
  if (at >= 0) { mutes[at] = mutes[nmute - 1]; nmute--; now_muted = false; }
  else {
    if (nmute == 32) { mutes[0] = mutes[31]; nmute = 31; }
    mutes[nmute].kind = kind; memcpy(mutes[nmute].key, key, 6); if (kind == 1) memset(mutes[nmute].key + 1, 0, 5);
    nmute++; now_muted = true;
  }
  Preferences p;
  if (p.begin("msmute", false)) { p.putBytes("m", mutes, nmute * sizeof(MuteEnt)); p.end(); }
  return now_muted;
}

// ------------------------------------------------------------------ lock screen
static void pin_hash(const char* pin, uint8_t out[8]) {
  uint8_t d[32]; SHA256 sha; sha.update("msui-lock:", 10); sha.update(pin, strlen(pin)); sha.finalize(d, 32);
  memcpy(out, d, 8);
}
bool lock_active() { return locked; }
void lock_on_sleep() { if (lock_set) locked = true; }

static lv_obj_t *lk_ov = nullptr, *lk_dots = nullptr, *lk_msg = nullptr;
static char lk_buf[9]; static int lk_len = 0; static int lk_fails = 0; static uint32_t lk_wait_until = 0;

static void lk_update() {
  char d[20] = ""; for (int i = 0; i < lk_len; i++) strcat(d, "* ");
  lv_label_set_text(lk_dots, lk_len ? d : " ");
}
static void lk_press(int k) {
  last_activity = millis();
  if (lk_wait_until && millis() < lk_wait_until) { lv_label_set_text_fmt(lk_msg, "Wait %lu s", (unsigned long)((lk_wait_until - millis()) / 1000 + 1)); return; }
  if (k >= 0 && k <= 9) { if (lk_len < 8) lk_buf[lk_len++] = '0' + k; }
  else if (k == 10) { if (lk_len) lk_len--; }
  else if (k == 11) {
    lk_buf[lk_len] = 0;
    uint8_t h[8]; pin_hash(lk_buf, h);
    if (memcmp(h, lock_hash, 8) == 0) { locked = false; lk_fails = 0; lv_obj_delete(lk_ov); lk_ov = nullptr; lk_len = 0; refresh_page(cur_page, true); return; }
    lk_fails++; lk_len = 0;
    if (lk_fails >= 5) { lk_wait_until = millis() + 30000; lk_fails = 0; lv_label_set_text(lk_msg, "Wrong PIN 5 times: wait 30 s"); }
    else lv_label_set_text(lk_msg, "Wrong PIN");
  }
  lk_update();
}
static void lk_key(lv_event_t* e) { lk_press((int)(intptr_t) lv_event_get_user_data(e)); }
bool lock_key(uint8_t c) {
  if (!locked || !lk_ov) return false;
  if (c >= '0' && c <= '9') lk_press(c - '0');
  else if (c == 0x08 || c == 0x7F) lk_press(10);
  else if (c == 0x0D) lk_press(11);
  return true;
}

void lock_show() {
  if (!locked) return;
  if (lk_ov) { lv_obj_delete(lk_ov); lk_ov = nullptr; }
  lk_len = 0;
  lk_ov = box(lv_layer_top(), DW, SH, C_BG);
  lv_obj_add_flag(lk_ov, LV_OBJ_FLAG_CLICKABLE);   // swallows touches meant for the screens underneath
  bool land = DW > SH;
  int padw = land ? DW / 2 - 8 : DW - 16, padh = land ? SH - 16 : SH - 110;
  lv_obj_t* info = box(lk_ov, land ? DW / 2 - 8 : DW, land ? SH : 100, NONE);
  lv_obj_set_pos(info, 0, 0);
  lv_obj_t* t = label(info, &ms_font_15b, C_TEXT, LV_SYMBOL_EYE_CLOSE "  Locked");
  lv_obj_align(t, LV_ALIGN_CENTER, 0, -26);
  lk_dots = label(info, &ms_font_22c, C_ACCENT, " ");
  lv_obj_align(lk_dots, LV_ALIGN_CENTER, 0, 4);
  lk_msg = label(info, &ms_font_11, C_MUTED, "Enter your PIN");
  lv_obj_align(lk_msg, LV_ALIGN_CENTER, 0, 30);
  lv_obj_t* pad = box(lk_ov, padw, padh, NONE);
  if (land) lv_obj_set_pos(pad, DW / 2, 8); else lv_obj_set_pos(pad, 8, 102);
  flex(pad, LV_FLEX_FLOW_ROW_WRAP, 6, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  int kw = (padw - 12) / 3, kh = (padh - 18) / 4;
  static const int ORDER[12] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 0, 11 };
  for (int i = 0; i < 12; i++) {
    int k = ORDER[i];
    char txt[8]; if (k <= 9) snprintf(txt, sizeof(txt), "%d", k); else snprintf(txt, sizeof(txt), "%s", k == 10 ? LV_SYMBOL_BACKSPACE : LV_SYMBOL_OK);
    lv_obj_t* b = button(pad, kw, kh, k == 11 ? C_ACCENT : C_SURF_HI, k == 11 ? C_ON_ACCENT : C_TEXT, txt, lk_key, (void*)(intptr_t)k);
    lv_obj_set_style_text_font(lv_obj_get_child(b, 0), &ms_font_15b, 0);
  }
}

// ------------------------------------------------------------------ settings page
#ifdef MS_TDECK_UI
static const int ST_N = 64;   // 50 and up: T-Deck only (td_cb)
extern uint8_t pl_wake, pl_auto; extern bool pl_light; void pl_save(); uint8_t key_light(); void key_light_set(uint8_t v);
#elif defined(MS_HW_CHECK)
static const int ST_N = 49;   // 46 Invert colors, 47 Reverse trackball (T-Deck), 48 Hardware check
#elif defined(MS_TOUCH_SHARES_LCD_RESET)
static const int ST_N = 50;   // 49 Touch test (V4-R8)
#else
static const int ST_N = 46;   // setting ids are 0 to ST_N - 1
#endif
static lv_obj_t* st_val[ST_N];
int settings_return = -1;
static int st_cat = -1;            // -1: the category list; else the category page shown
static lv_obj_t *st_body = nullptr, *st_title = nullptr;
static void st_fill();
static void st_back(lv_event_t* e) {
  (void)e;
  if (st_cat >= 0) { st_cat = -1; st_fill(); refresh_page(P_SETTINGS, false); }
  else nav_back();
}
bool settings_in_category() { return st_cat >= 0; }
void settings_root() { if (st_cat >= 0) st_back(nullptr); }
void settings_open(int category) { showPage(P_SETTINGS); st_cat = category; st_fill(); refresh_page(P_SETTINGS, false); }

static void pin_new_done(const char* t) {
  int n = strlen(t); bool digits = n >= 4 && n <= 8;
  for (int i = 0; i < n; i++) if (t[i] < '0' || t[i] > '9') digits = false;
  if (!digits) { toast("Lock screen", "The PIN must be 4 to 8 digits", -1); return; }
  pin_hash(t, lock_hash); lock_set = true; save_settings();
  toast("Lock screen", "On. The screen locks when it turns off.", -1);
  refresh_page(P_SETTINGS, false);
}
static void pin_off_done(const char* t) {
  uint8_t h[8]; pin_hash(t, h);
  if (memcmp(h, lock_hash, 8) != 0) { toast("Lock screen", "Wrong PIN: the lock stays on", -1); return; }
  lock_set = false; save_settings(); toast("Lock screen", "Off", -1); refresh_page(P_SETTINGS, false);
}
static void ble_pin_done(const char* t) {
  uint32_t pin = strtoul(t, nullptr, 10);
  if (!(pin == 0 || (pin >= 100000 && pin <= 999999))) { toast("Bluetooth PIN", "Use 6 digits (not starting with 0), or 0 for the default 000000", -1); return; }
  MSCmd::setBlePin(pin); refresh_soon();
#ifdef BLE_PIN_CODE
  ::ble_apply_pin(pin ? pin : (uint32_t)BLE_PIN_CODE);
#endif
#ifdef BLE_PIN_CODE
  const uint32_t def_pin = BLE_PIN_CODE;
#else
  const uint32_t def_pin = 0;   // the Wi-Fi companion build has no Bluetooth link
#endif
  char m[48]; snprintf(m, sizeof(m), "PIN %06u. New pairings use it now.", (unsigned)(pin ? pin : def_pin));
  toast("Bluetooth PIN", m, -1);
  refresh_page(P_SETTINGS, false);
}
static void reboot_done(void*) { MSCmd::reboot(); }
static void batt_empty_done(const char* t) {
  int mv = atoi(t);
  if (mv < 2900 || mv > 3700 || mv > batt_full_mv - 300) { toast("Battery", "Empty must be 2900 to 3700 mV, and 300 below full", -1); return; }
  batt_empty_mv = mv; save_settings(); refresh_page(P_SETTINGS, false);
}
static void batt_full_done(const char* t) {
  int mv = atoi(t);
  if (mv < 3800 || mv > 4450 || mv < batt_empty_mv + 300) { toast("Battery", "Full must be 3800 to 4450 mV, and 300 above empty", -1); return; }
  batt_full_mv = mv; save_settings(); refresh_page(P_SETTINGS, false);
}
static void batt_cal_full(bool yes, void* ud) {
  (void)ud;
  if (!yes) return;
  int mv = T->board()->getBattMilliVolts();
  if (mv < 3800 || mv > 4450) { toast("Battery", "Reading is not a full battery: nothing changed", -1); return; }
  batt_full_mv = mv; if (batt_empty_mv > mv - 300) batt_empty_mv = mv - 300;
  save_settings();
  char b[48]; snprintf(b, sizeof(b), "Full is now %.2f V (100 %%)", mv / 1000.0f);
  toast("Battery calibrated", b, -1);
  refresh_page(P_SETTINGS, false);
}
// Front-end LNA: switchable on the V4.3 (KCT8103L) and the V4-R8, fixed on the V4.2 (GC1109). MSBoard reads it at boot.
// (Before 0.4 this checked HELTEC_LORA_V4 only, so the V4-R8 wrongly showed "Fixed".)
static bool fem_adjustable() { return MSBoard::caps().has_fem_lna_ctl; }
static bool fem_on() {
#if defined(HELTEC_LORA_V4) || defined(HELTEC_V4_R8)
  return fem_adjustable() && board.loRaFEMControl.isLNAEnabled();
#else
  return false;
#endif
}

static uint8_t next_mode(uint8_t m) { return m == 2 ? 0 : (m == 0 ? 1 : 2); }   // allowed contacts -> everyone -> no one
static void send_other(NodePrefs* p) {
  MSCmd::setOther(p->manual_add_contacts, p->telemetry_mode_base, p->telemetry_mode_loc, p->telemetry_mode_env, p->advert_loc_policy, p->multi_acks);
  refresh_soon();
}

static int st_pressed = -1; static uint32_t st_pressed_at = 0;   // the setting tapped last
#ifdef MS_TDECK_UI
static const char* const PL_AUTO[5] = { "Never", "When the screen turns off", "1 min after screen off", "5 min after screen off", "15 min after screen off" };
static const char* const PL_WAKE[3] = { "Any key, twice", "Alt + L", "Hold Space" };
static const char* const KL[4] = { "Off", "Low", "Medium", "High" }; static const uint8_t KLV[4] = { 0, 60, 140, 255 };
static int kl_now() { int k = 0; for (int i = 0; i < 4; i++) if (key_light() >= KLV[i]) k = i; return k; }
static void profile_set(int i) {
  if (i < 0) return;
  static const struct { uint32_t off; uint8_t bright, lock; bool banners; } P[4] = { { 60000, 192, 3, true }, { 600000, 255, 0, true }, { 30000, 70, 2, true }, { 60000, 110, 1, false } };
  screen_timeout_ms = P[i].off; set_brightness(P[i].bright); pl_auto = P[i].lock; channel_banners = P[i].banners; pl_save();
  if (i == 2) key_light_set(0);
  save_settings(); refresh_page(P_SETTINGS, false);
  static const char* const T[4] = { "Everyday", "Driving", "Longest battery", "Quiet" };
  static const char* const S[4] = { "Screen off after 1 min, locks 5 min later", "Bright, stays on 10 min, no pocket lock", "Dim, off after 30 s, key light off", "Dim, locks with the screen, no channel banners" };
  toast(T[i], S[i], -1);
}
static void map_opts_open_from_settings() { showPage(P_MAP); map_opts_open(); }
void setup_sheet();
static bool td_cb(int id) {
  auto again = [](int) {}; (void)again;
  switch (id) {
    case 50: showPage(P_LOOK); return true;
    case 51: showPage(P_KEYS); return true;
    case 52: showPage(P_PACKS); return true;
    case 53: showPage(P_PEOPLE); return true;
    case 54: pickList("Pocket lock by itself", PL_AUTO, 5, pl_auto, [](int i) { if (i >= 0) { pl_auto = i; pl_save(); refresh_page(P_SETTINGS, false); } }); return true;
    case 55: pickList("What opens it", PL_WAKE, MSKeysTDeck::rawKeys() ? 3 : 2, pl_wake, [](int i) { if (i >= 0) { pl_wake = i; pl_save(); refresh_page(P_SETTINGS, false); } }); return true;
    case 56: pl_light = !pl_light; pl_save(); break;
    case 57: pickList("Keyboard light", KL, 4, kl_now(), [](int i) { if (i >= 0) { key_light_set(KLV[i]); refresh_page(P_SETTINGS, false); } }); return true;
    case 58: pocket_lock(); return true;
    case 59: { static const char* const N[4] = { "Everyday", "Driving", "Longest battery", "Quiet" }; pickList("Profile", N, 4, -1, profile_set); return true; }
    case 60: map_opts_open_from_settings(); return true;
    case 61: promptText("Name others see", T->prefs()->node_name, [](const char* t) { if (!t || !*t) return; char c[48]; snprintf(c, sizeof(c), "set name %s", t); MSCmd::localCli(c); refresh_page(P_SETTINGS, false); }); return true;
    case 62: MSKeysTDeck::keyboardAsk(); toast("Keyboard", "Press a few keys, then look here again", -1); return true;
    case 63: showPage(P_GPS); return true;
    case 49: setup_sheet(); return true;
    default: return false;
  }
  refresh_page(P_SETTINGS, false);
  return true;
}
static void st_cb(lv_event_t* e);
// Set up: the five things a new radio needs, on one sheet. Shown once by itself on a radio with nobody in it; My radio > Set up later.
void setup_sheet() {
  lv_obj_t* l = kit_sheet_open("Set up this radio", "Everything here is in Settings too", 184);
  char b[40]; NodePrefs* p = T->prefs();
  auto R = [&](const char* ic, const char* t, const char* v, int id) { kit_row(l, ic, C_ACCENT, t, nullptr, v, [](lv_event_t* e) { kit_sheet_close(); st_cb(e); }, (void*)(intptr_t)id); };
  R(MSI_USER, "Your name", p->node_name, 61);
  snprintf(b, sizeof(b), "%.3f MHz", p->freq); R(MSI_ANTENNA, "Radio settings", b, 36);
  R(MSI_CLOCK, "Time zone", TZ_NAMES[tz_idx], 3);
  snprintf(b, sizeof(b), "PIN %06u", (unsigned)the_mesh.getBLEPin()); R(MSI_BLUETOOTH, "Phone app", b, 6);
  R(MSI_WIFI, "Wi-Fi", nullptr, 37);
  R(MSI_BRIGHT, "Look", nullptr, 50);
}
void setup_first() {   // from the loop, once
  static bool done = false; if (done || millis() < 4000) return; done = true;
  Preferences p; if (!p.begin("msui", false)) return;
  bool seen = p.getBool("setup", false); if (!seen) p.putBool("setup", true); p.end();
  if (!seen && !the_mesh.getNumContacts() && !T->messageCount() && !lock_active()) setup_sheet();
}
#endif
static void st_cb(lv_event_t* e) {
  int id = (int)(intptr_t) lv_event_get_user_data(e);
  st_pressed = id; st_pressed_at = millis();
#ifdef MS_TDECK_UI
  if (td_cb(id)) return;
#endif
  NodePrefs* p = T->prefs();
  NodePrefs n = *p;   // changed copy; MeshCore applies and saves it when the command runs
  switch (id) {
    case 0: { uint8_t b = brightness(); b = b >= 250 ? 64 : (b < 100 ? 128 : (b < 170 ? 192 : 255)); set_brightness(b); break; }
    case 1: { int i = 0; for (int k = 0; k < 6; k++) if (TIMEOUTS[k] == screen_timeout_ms) i = k; screen_timeout_ms = TIMEOUTS[(i + 1) % 6]; save_settings(); break; }
    case 2:   // no motion sensor (the V4-R8's Expansion Kit V2 has none): each tap turns the screen a quarter
      if (!imu()->isOk()) setRotation((rotation() + 1) % 4, true);
      else if (rotationLocked()) setAutoRotate(); else setRotation(rotation(), true);
      break;
    case 3: {   // each zone with the time there now, so the right one is easy to see
      MS_BIG(char, rows, [TZ_N][48]); static const char* L[TZ_N]; int cur = 0;
      uint32_t t = rtc_clock.getCurrentTime();
      for (int i = 0; i < TZ_N; i++) {
        int z = TZ_SHOW[i]; if (z == tz_idx) cur = i;
        setenv("TZ", TZ_RULES[z], 1); tzset();
        char h[16]; fmt_clock_ampm(h, sizeof(h), t);
        snprintf(rows[i], sizeof(rows[i]), clock_set() ? "%s  \xC2\xB7  %s" : "%s", TZ_NAMES[z], h);
        L[i] = rows[i];
      }
      apply_time_zone();
      pickList("Time zone", L, TZ_N, cur, [](int i) {
        if (i < 0) return;
        tz_idx = TZ_SHOW[i]; apply_time_zone(); save_settings(); refresh_page(P_SETTINGS, false);
      });
      return; }
    case 4: if (lock_set) promptText("Type your PIN to turn the lock off", "", pin_off_done, true); else promptText("Choose a lock PIN (4 to 8 digits)", "", pin_new_done, true); return;
    case 5:
      if (T->bleOn() && T->appConnected()) {   // turning it off drops the phone: ask first, as the quick panel does
        askYesNo("Bluetooth off?", "The phone app is connected and will lose the radio.", "Turn off", "Keep on",
                 [](bool yes, void*) { if (yes) T->setBle(false); refresh_page(P_SETTINGS, false); }, nullptr);
        return;
      }
      T->setBle(!T->bleOn()); break;
    case 6: promptText("Bluetooth PIN: 6 digits, or 0 for the default 000000", "", ble_pin_done, true); return;
    case 7: n.advert_loc_policy = p->advert_loc_policy ? 0 : 1; send_other(&n); break;
    case 8: {   // Automatically (all) -> Companions -> Repeaters -> Companions and rooms -> Ask me (none)
      static const uint8_t PRE[4] = { 0x02, 0x04, 0x0A, 0x00 };
      uint8_t keep = p->autoadd_config & 0x01;   // "replace the oldest when full" stays as it was
      int cur = -1;
      if (p->manual_add_contacts & 1) for (int i = 0; i < 4; i++) if ((p->autoadd_config & 0x1E) == PRE[i]) cur = i;
      int nx = cur + 1;   // -1 (automatic) -> 0 ... 3 (ask me) -> back to automatic
      if (nx >= 4) { n.manual_add_contacts = 0; send_other(&n); }
      else {
        n.manual_add_contacts = 1; send_other(&n);
        MSCmd::setAutoAdd(PRE[nx] | keep, p->autoadd_max_hops); p->autoadd_config = PRE[nx] | keep;
      }
      break;
    }
    case 30: {
      bool on = !p->isRepeatEn();
      uint32_t khz = (uint32_t) lroundf(p->freq * 1000);
      if (on && khz != 433000 && khz != 869495 && khz != 918000) {   // MyMesh::repeat_freq_ranges: the radio would refuse it without a word
        char t[110]; snprintf(t, sizeof(t), "Not on %.3f MHz. MeshCore lets a companion repeat only on 433, 869.495 or 918 MHz.", p->freq);
        toast("Repeat packets", t, -1); return;
      }
      MSCmd::setRadio(p->freq, p->bw, p->sf, p->cr, on);
      toast("Repeat packets", on ? "On: this radio repeats what it hears" : "Off: this radio no longer repeats", -1);
      break;
    }
    case 31: scope_pick_default(); return;   // MSUIScope.cpp: None, known regions, type one, find regions nearby
    case 35: T->setAutoRetry(!T->autoRetry()); save_settings();
      toast("Auto-retry DMs", T->autoRetry() ? "On: up to 8 tries, like the MeshCore app" : "Off: one try, then Not delivered (" MS_TAP_L " it to resend)", -1);
      break;
    case 9: n.telemetry_mode_base = next_mode(p->telemetry_mode_base); send_other(&n); break;
    case 10: n.telemetry_mode_loc = next_mode(p->telemetry_mode_loc); send_other(&n); break;
    case 11: n.telemetry_mode_env = next_mode(p->telemetry_mode_env); send_other(&n); break;
    case 12: n.multi_acks = p->multi_acks ? 0 : 1; send_other(&n); break;
    case 13: channel_banners = !channel_banners; save_settings(); break;
    case 28: touch()->setSensitivity((touch()->sensitivity() + 1) % 3); break;   // Low -> Medium -> High
    case 15: askHold("Restart the radio?", "It is off the mesh for about ten seconds. Messages and settings are kept.", "restart", reboot_done, nullptr); return;
    case 16: showPage(P_NOTIFY); return;
    case 36: settings_return = P_RADIO; showPage(P_RADIO); return;
    case 37: settings_return = P_WIFI; showPage(P_WIFI); return;
    case 38: settings_return = P_SONAR; showPage(P_SONAR); return;
    case 39: settings_return = P_UPDATE; showPage(P_UPDATE); return;
    case 41: showPage(P_INFO); return;
    case 32: promptText("Region code (3 letters), empty = automatic", MSNetStats::manualRegion(), [](const char* t) {
               MSNetStats::setManualRegion(t);
               region_refresh_all();
               refresh_page(P_SETTINGS, false);
             }); return;
    case 33:
      if (!MSWifi::connected()) { toast("Region data", "Needs Wi-Fi: Settings > Phone and Wi-Fi", -1); return; }
      region_refresh_all();
      toast("Region data", "Updating repeater names, coverage and figures", -1);
      refresh_page(P_SETTINGS, false);
      return;
    case 17: showPage(P_LINK); return;
    case 18: font_large = !font_large; save_settings(); fonts_apply(font_large); request_rebuild(); return;
    case 14: clock_24 = !clock_24; save_settings(); refresh_page(P_SETTINGS, false); return;
    case 42: {   // Distances: Automatic follows the region (Canadian regions use km), like the site's Display menu
      static const char* const UN[3] = { "Automatic (km in Canadian regions)", "Miles and feet", "Kilometers and meters" };
      pickList("Distances", UN, 3, (int)MSUnits::pref(), [](int i) {
        if (i < 0 || i == (int)MSUnits::pref()) return;
        MSUnits::setPref((MSUnits::Pref)i);
        request_rebuild();   // every distance on every page is redrawn in the new unit
      });
      return;
    }
    case 34: {   // colour theme: a list, since the names say what each is for
#ifdef MS_TDECK_UI
      static const char* const TD[5] = { "Dark", "Amber night", "High contrast", "Light", "Red night" };
      pickList("Theme", TD, 5, theme_id, [](int i) { if (i >= 0 && i != theme_id) theme_set(i); });
      return;
#endif
      static const char* const TH[3] = { "Dark", "Amber night (red and amber, no blue)", "High contrast (white on black)" };
      pickList("Theme", TH, 3, theme_id, [](int i) { if (i >= 0 && i != theme_id) theme_set(i); });
      return;
    }
    case 19: {   // what an unused radio shows
      static const char* const L[] = { "Off: the screen turns off", "Tiles", "List" };
      pickList("Lock screen", L, 3, !screensaver_on ? 0 : lock_list ? 2 : 1, [](int i) {
        if (i < 0) return;
        screensaver_on = i > 0; if (i) lock_list = i == 2;
        save_settings(); lock_changed(); refresh_page(P_SETTINGS, false);
      });
      return; }
    case 44: lock_text = !lock_text; lock_changed(); break;
    case 20: {
      char b[24] = "";
      if (clock_set()) { time_t tt = rtc_clock.getCurrentTime(); struct tm lt; localtime_r(&tt, &lt); strftime(b, sizeof(b), "%Y-%m-%d %H:%M", &lt); }   // typed back in: always 24-hour
      promptText("Date and time (YYYY-MM-DD HH:MM, local)", b, clock_manual_done, true);
      return;
    }
    case 21: { char b[8]; snprintf(b, sizeof(b), "%u", batt_empty_mv); promptText("Empty battery voltage, mV (2900-3700)", b, batt_empty_done, true); return; }
    case 22: { char b[8]; snprintf(b, sizeof(b), "%u", batt_full_mv); promptText("Full battery voltage, mV (3800-4450)", b, batt_full_done, true); return; }
    case 23: {
      static char q[120];
      snprintf(q, sizeof(q), "Use the battery reading now (%.2f V) as 100 %%? Charge to full and unplug USB first.", T->board()->getBattMilliVolts() / 1000.0f);
      askYesNo("Battery is full", q, "Calibrate", "Cancel", batt_cal_full, nullptr);
      return;
    }
    case 24: MSCmd::localCli(p->rx_boosted_gain ? "set radio.rxgain off" : "set radio.rxgain on"); toast("RX boosted gain", "Sent to the radio", -1); break;
    case 25:
      if (!fem_adjustable()) { toast("Front-end amplifier", "This radio's front end has no adjustable receive amplifier", -1); return; }
      MSCmd::localCli(fem_on() ? "set radio.fem.rxgain off" : "set radio.fem.rxgain on"); toast("Front-end amplifier", "Sent to the radio", -1); break;
    case 29: {   // 1 -> 2 -> 3 bytes per repeater in the paths this radio's floods collect; repeaters on older firmware
      uint8_t m = (uint8_t)((p->path_hash_mode + 1) % 3);   // only pass on 1-byte paths
      MSCmd::setPathHashMode(m); p->path_hash_mode = m;
      toast("Path hash size", m == 0 ? "1 byte: works with every repeater" : m == 1 ? "2 bytes: fewer mix-ups; needs repeaters on MeshCore 1.14+" : "3 bytes: fewest mix-ups; needs repeaters on MeshCore 1.14+", -1);
      break;
    }
    case 26: btn_double_action = (btn_double_action + 1) & 3; save_settings(); break;
    case 45: word_row_on = !word_row_on; save_settings(); break;
    case 43: wake_button_only = !wake_button_only; person_sure(); save_settings(); break;
#ifdef MS_BOARD_TDECK
    case 46: screen_inverted = !screen_inverted; display()->invertColors(screen_inverted); save_settings(); break;
    case 47: MSKeysTDeck::setBallReversed(!MSKeysTDeck::ballReversed()); break;
#endif
#ifdef MS_HW_CHECK
    case 48: hwcheck_open(); return;
#endif
#ifdef MS_TOUCH_SHARES_LCD_RESET
    case 49: taptest_open(); return;
#endif
    case 27: MSKbd::rescan(); toast("Keyboard", MSKbd::present() ? "CardKB found" : "No CardKB on either I2C bus", -1); break;
  }
  refresh_page(P_SETTINGS, false);
  refresh_soon();
}

// Category pages (0.4 redesign): rows sit in rounded group cards under small-caps grey captions, hairline separators
// between them, 44 px minimum height for touch. Title on the left, value on the right in teal; on/off settings show an
// LVGL switch in the accent colour (the whole row is the touch target, the switch only shows the state). When title
// and value do not fit on one line (long values, Large text, portrait) the row grows to two lines, title above and
// value under it, so nothing ever overlaps.
static lv_obj_t *st_ttl[ST_N], *st_row[ST_N], *st_sw[ST_N];
static int8_t st_two[ST_N];
static int st_rh1 = 44, st_rh2 = 46;
static lv_obj_t* st_grp = nullptr;   // the group card rows are added to (nullptr: the next row starts one)
#ifdef MS_TDECK_UI
static int rw() { return SW; }   // plain rows from edge to edge, as on every other page
#else
static int rw() { return SW - 12 - 2 * BORDER_W; }   // row width inside a group card
#endif

#ifdef MS_TDECK_UI
extern bool st_finding();
#endif
static void section(lv_obj_t* body, const char* t) {
#ifdef MS_TDECK_UI
  if (st_finding()) return;
  st_grp = nullptr;
  if (*t) { char c[40]; snprintf(c, sizeof(c), "%s", t); if (strlen(c) > 3) for (char* q = c + 1; *q; q++) *q = tolower(*q); kit_caption(body, c); }
  return;
#endif
  lv_obj_t* l = label(body, &ms_font_11, C_MUTED, t);
  lv_obj_set_style_text_letter_space(l, 1, 0);
  lv_obj_set_style_pad_top(l, 8, 0);
  lv_obj_set_style_pad_left(l, 4, 0);
  st_grp = nullptr;
}
static lv_obj_t* group(lv_obj_t* body) {
  if (st_grp) return st_grp;
#ifdef MS_TDECK_UI
  st_grp = box(body, SW, LV_SIZE_CONTENT, NONE);
  flex(st_grp, LV_FLEX_FLOW_COLUMN, 0, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  return st_grp;
#endif
  st_grp = card(body, SW - 12, LV_SIZE_CONTENT);
  lv_obj_set_style_radius(st_grp, 10, 0);
  lv_obj_set_style_clip_corner(st_grp, true, 0);   // a pressed first or last row keeps the rounded corners
  flex(st_grp, LV_FLEX_FLOW_COLUMN, 0, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  return st_grp;
}
#ifdef MS_TDECK_UI
static char st_find[24] = "";            // typed on the Settings page: only the settings whose name holds it
static int st_found = 0;
#endif
static void row(lv_obj_t* body, int id, const char* title, bool is_switch = false) {
#ifdef MS_TDECK_UI
  if (st_find[0] && !strcasestr(title, st_find)) {   // "share" also finds "Sharing"
    char f[sizeof(st_find)]; strcpy(f, st_find); size_t n = strlen(f);
    if (n < 4 || (f[n - 1] | 32) != 'e') return;
    f[n - 1] = 0; if (!strcasestr(title, f)) return;
  }
  st_found++;
#endif
  lv_obj_t* g = group(body);
  bool first = lv_obj_get_child_count(g) == 0;
  lv_obj_t* r = box(g, rw(), st_rh1, NONE);
  pressable(r);
#ifdef MS_TDECK_UI
  (void)first; lv_obj_set_style_border_side(r, LV_BORDER_SIDE_BOTTOM, 0); lv_obj_set_style_border_color(r, C(C_SURF_HI), 0); lv_obj_set_style_border_width(r, 1, 0);
  first = true;
#endif
  if (!first) {   // hairline separator above every row but the first of its group
    lv_obj_set_style_border_side(r, LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_style_border_color(r, C(C_OUTLINE_V), 0);
    lv_obj_set_style_border_opa(r, LV_OPA_50, 0);
    lv_obj_set_style_border_width(r, 1, 0);
  }
  lv_obj_add_event_cb(r, st_cb, LV_EVENT_CLICKED, (void*)(intptr_t)id);
  st_ttl[id] = label(r, &ms_font_13, C_TEXT, title);
#ifdef MS_TDECK_UI
  st_val[id] = label(r, &ms_font_11, C_MUTED, "");
#else
  st_val[id] = label(r, &ms_font_13, C_ACCENT, "");
#endif
  lv_obj_align(st_val[id], LV_ALIGN_RIGHT_MID, -10, 0);
  st_row[id] = r; st_two[id] = -1; st_sw[id] = nullptr;
  if (is_switch) {
    lv_obj_t* sw = lv_switch_create(r);
    lv_obj_set_size(sw, KEYSZ(44, 36), KEYSZ(24, 20));
    lv_obj_align(sw, LV_ALIGN_RIGHT_MID, -10, 0);
    lv_obj_remove_flag(sw, LV_OBJ_FLAG_CLICKABLE);   // taps go to the row (st_cb), which changes the setting
    lv_obj_set_style_bg_color(sw, C(C_SURF_HST), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(sw, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(sw, C(C_OUTLINE_V), LV_PART_MAIN);
    lv_obj_set_style_border_width(sw, BORDER_W > 1 ? BORDER_W : 0, LV_PART_MAIN);
    lv_obj_set_style_bg_color(sw, C(C_ACCENT), LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(sw, C(C_TEXT), LV_PART_KNOB);
    lv_obj_set_style_bg_color(sw, C(C_ON_ACCENT), LV_PART_KNOB | LV_STATE_CHECKED);
    lv_obj_set_style_pad_all(sw, -2, LV_PART_KNOB);
    st_sw[id] = sw;
    lv_obj_add_flag(st_val[id], LV_OBJ_FLAG_HIDDEN);
    // the title wraps beside the switch (two lines at most), the row grows with it
    int tw = rw() - 20 - 44 - 10;
    lv_obj_set_width(st_ttl[id], tw); lv_label_set_long_mode(st_ttl[id], LV_LABEL_LONG_WRAP);
    lv_point_t sz; lv_text_get_size(&sz, title, &ms_font_13, 0, 0, tw, LV_TEXT_FLAG_NONE);
    int h = sz.y + KEYSZ(16, 14); if (h < st_rh1) h = st_rh1;
    lv_obj_set_height(r, h);
    st_two[id] = 0;
  }
  lv_obj_align(st_ttl[id], LV_ALIGN_LEFT_MID, 10, 0);
}
// a switch row shows its state; show = false puts the value text back (e.g. "Fixed" when there is nothing to switch)
static void sw_set(int id, bool on, bool show = true) {
  lv_obj_t* sw = st_sw[id];
  if (!sw) return;
  bool was = lv_obj_has_state(sw, LV_STATE_CHECKED);
  if (on != was) { if (on) lv_obj_add_state(sw, LV_STATE_CHECKED); else lv_obj_remove_state(sw, LV_STATE_CHECKED); }
  bool hidden = lv_obj_has_flag(sw, LV_OBJ_FLAG_HIDDEN);
  if (show == hidden) {
    if (show) { lv_obj_remove_flag(sw, LV_OBJ_FLAG_HIDDEN); lv_obj_add_flag(st_val[id], LV_OBJ_FLAG_HIDDEN); }
    else { lv_obj_add_flag(sw, LV_OBJ_FLAG_HIDDEN); lv_obj_remove_flag(st_val[id], LV_OBJ_FLAG_HIDDEN); }
  }
}
static void fit_row(int id) {
  lv_obj_t* r = st_row[id];
  if (!r) return;
#ifdef MS_TDECK_UI
  lv_label_set_long_mode(st_ttl[id], LV_LABEL_LONG_CLIP); lv_label_set_long_mode(st_val[id], LV_LABEL_LONG_CLIP);   // a label that ends in dots holds the dots in its text
  {   // sizes given outright, every time: name and value share the line, or the value goes under the name
    const char *t = lv_label_get_text(st_ttl[id]), *v = lv_label_get_text(st_val[id]);
    int in = rw() - 18, a = lv_font_get_line_height(&ms_font_13), b = lv_font_get_line_height(&ms_font_11), swt = st_sw[id] && !lv_obj_has_flag(st_sw[id], LV_OBJ_FLAG_HIDDEN);
    int tw = lv_text_get_width(t, strlen(t), &ms_font_13, 0) + 1, vw = swt ? 44 : LV_MIN(in, (int)lv_text_get_width(v, strlen(v), &ms_font_11, 0) + 1);
    bool two = !swt && tw + vw + 8 > in; int h = two ? LV_MAX(st_rh1, a + b + 6) : st_rh1;
    lv_obj_set_height(r, h);
    lv_obj_set_size(st_ttl[id], two ? in : in - vw - 8, a);
    lv_obj_set_size(st_val[id], vw, b);
    lv_obj_set_align(st_ttl[id], LV_ALIGN_TOP_LEFT); lv_obj_set_align(st_val[id], LV_ALIGN_TOP_LEFT);
    int y = two ? (h - a - b) / 2 : (h - a) / 2; lv_obj_set_pos(st_ttl[id], 8, y); lv_obj_set_pos(st_val[id], two ? 8 : rw() - 10 - vw, two ? y + a : (h - b) / 2);
    return;
  }
#endif
  if (st_sw[id]) return;   // switch rows were sized when built (the title wraps beside the switch)
  int inner = rw() - 20;
  const char* t = lv_label_get_text(st_ttl[id]); const char* v = lv_label_get_text(st_val[id]);
  int tw = lv_text_get_width(t, strlen(t), &ms_font_13, 0), vw = lv_text_get_width(v, strlen(v), &ms_font_13, 0);
  int two = tw + vw + 12 > inner;
  if (st_two[id] == two) return;
  st_two[id] = two;
  lv_obj_set_height(r, two ? st_rh2 : st_rh1);
  if (two) {
    lv_obj_set_width(st_ttl[id], inner); lv_label_set_long_mode(st_ttl[id], LV_LABEL_LONG_DOT);
    lv_obj_align(st_ttl[id], LV_ALIGN_TOP_LEFT, 10, 5);
    lv_obj_set_width(st_val[id], inner); lv_label_set_long_mode(st_val[id], LV_LABEL_LONG_DOT);
    // one line each: LONG_DOT with a content height wraps instead of ending in "..."
    int lh = lv_font_get_line_height(&ms_font_13);
    lv_obj_set_height(st_ttl[id], lh); lv_obj_set_height(st_val[id], lh);
    lv_obj_align(st_val[id], LV_ALIGN_BOTTOM_LEFT, 10, -5);
  } else {
    lv_obj_set_width(st_ttl[id], LV_SIZE_CONTENT); lv_obj_set_height(st_ttl[id], LV_SIZE_CONTENT);
    lv_obj_align(st_ttl[id], LV_ALIGN_LEFT_MID, 10, 0);
    lv_obj_set_width(st_val[id], LV_SIZE_CONTENT); lv_obj_set_height(st_val[id], LV_SIZE_CONTENT);
    lv_obj_align(st_val[id], LV_ALIGN_RIGHT_MID, -10, 0);
  }
}
#ifdef MS_TDECK_UI
bool st_finding() { return st_find[0]; }
#endif
static lv_obj_t* note(lv_obj_t* body, const char* t) {
#ifdef MS_TDECK_UI
  if (st_find[0]) return nullptr;
#endif
  lv_obj_t* l = label(body, &ms_font_11, C_MUTED, t);
  lv_obj_set_width(l, SW - 20); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_pad_left(l, 4, 0);
  lv_obj_set_style_pad_top(l, 2, 0);
  st_grp = nullptr;
  return l;
}

static lv_obj_t* st_about;
// Settings has seven sections; what almost nobody changes is in Advanced (2.4.4); each opens a page with only its rows. Every setting from earlier builds
// is still here, grouped by what it is about. Row ids are stable (st_cb / refresh_settings use them). Each tile shows the
// group's current values (refresh_settings, st_tile_values), worked out from the same prefs the rows show.
struct StCat { const char* title; const char* short_title; const char* icon; uint32_t* color; };
#ifdef MS_TDECK_UI
static const StCat CATS[] = {
  { "My radio",              "My radio",  MSI_USER,      &C_ACCENT },
  { "Radio",                 "Radio",     MSI_ANTENNA,   &C_ACCENT },
  { "Connections",           "Connect",   MSI_BLUETOOTH, &C_ACCENT },
  { "Messages and contacts", "Messages",  MSI_CHATS,     &C_ACCENT },
  { "Screen and look",       "Look",      MSI_BRIGHT,    &C_ACCENT },
  { "Lock and keys",         "Lock",      MSI_LOCK,      &C_ACCENT },
  { "Maps and MeshSonar",    "Maps",      MSI_MAP,       &C_ACCENT },
  { "Device",                "Device",    MSI_CPU,       &C_ACCENT },
};
#else
static const StCat CATS[] = {
  { "Phone and Wi-Fi",      "Phone",     MSI_BLUETOOTH, &C_ACCENT },
  { "Radio",                "Radio",     MSI_ANTENNA,   &C_ACCENT },
  { "Messages, sounds",     "Messages",  MSI_CHATS,     &C_ACCENT },
  { "Screen",               "Screen",    MSI_BRIGHT,    &C_ACCENT },
  { "MeshSonar",            "MeshSonar", MSI_WORLD_UP,  &C_AREA_DRIVE },
  { "Device",               "Device",    MSI_CPU,       &C_ACCENT },
  { "Advanced",             "Advanced",  MSI_TOOLS,     &C_MUTED },
};
#endif
static const int NCATS = sizeof(CATS) / sizeof(CATS[0]);
static lv_obj_t* st_tv[NCATS];   // each tile's value line
static void st_cat_cb(lv_event_t* e) { st_cat = (int)(intptr_t)lv_event_get_user_data(e); st_fill(); refresh_page(P_SETTINGS, false); }

static int text_w(const char* t, const lv_font_t* f) { return lv_text_get_width(t, strlen(t), f, 0); }
// The tile grid: 3 columns in landscape, 2 in portrait. A tile is a dark card (radius 10): the 22 px icon in its area
// colour and the group name on the first line, the group's current values in grey on the second. In landscape the
// three rows share the page height when they fit, so the whole menu is in view without scrolling.
static void st_tiles(lv_obj_t* body) {
  int iw = SW - 12, gap = 6, cols = 2;   // 2 across in both orientations: 3 across beside the rail cut every name
  int w = (iw - (cols - 1) * gap) / cols;
  int l11 = lv_font_get_line_height(&ms_font_11);
  int ih = lv_font_get_line_height(&ms_icons_22);
  // wide tiles: the name beside the icon, 15 px when every name fits, else 13 px. Narrow tiles (landscape with the nav
  // rail: about 83 px) cannot hold a name beside a 22 px icon, so there the icon sits on its own line and the name
  // (its short form when the full one does not fit) goes under it at 13 px, full width.
  int room = w - 10 - 22 - 6 - 8;
  const lv_font_t* nf = &ms_font_15b;   // a name that does not fit at 15 px uses its short form (per tile)
  bool stacked = w < 130;   // portrait (111 px) too: beside the icon, "Messages" was cut to "Messa..." at the v2 fonts
  if (stacked) { nf = &ms_font_13; room = w - 16; }
  int nl = lv_font_get_line_height(nf);
  int top = stacked ? ih + nl : (ih > nl ? ih : nl);
  int need = (stacked ? 5 : 8) * 2 + top + 3 + 2 * l11;   // the value gets two lines (one line cut most of them)
  int rows = (NCATS + cols - 1) / cols;
  int avail = (CH() - 34 - 12 - (rows - 1) * gap) / rows;
  int h = (!portrait() && avail > need) ? avail : need;
  int pad = (h - (top + 3 + 2 * l11)) / 2;
  lv_obj_t* g = box(body, iw, LV_SIZE_CONTENT, NONE);
  flex(g, LV_FLEX_FLOW_ROW_WRAP, gap, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  for (int i = 0; i < NCATS; i++) {
    lv_obj_t* t = card(g, w, h);
    lv_obj_set_style_radius(t, 10, 0);
    pressable(t);
    lv_obj_add_event_cb(t, st_cat_cb, LV_EVENT_CLICKED, (void*)(intptr_t)i);
    lv_obj_t* ic = label(t, &ms_icons_22, *CATS[i].color, CATS[i].icon);
    const char* name = CATS[i].title;
    const lv_font_t* tf = nf;   // per tile: 15 px, else 13 px, else the short name
    if (text_w(name, tf) > room) tf = &ms_font_13;
    if (text_w(name, tf) > room) name = CATS[i].short_title;
    lv_obj_t* nm = label(t, tf, C_TEXT, name);
    lv_obj_set_size(nm, room, nl);
    lv_label_set_long_mode(nm, LV_LABEL_LONG_DOT);
    if (stacked) {
      lv_obj_set_pos(ic, 8, pad);
      lv_obj_set_pos(nm, 8, pad + ih);
    } else {
      lv_obj_set_pos(ic, 10, pad + (top - ih) / 2);
      lv_obj_set_pos(nm, 10 + 22 + 6, pad + (top - nl) / 2);
    }
    lv_obj_t* v = label(t, &ms_font_11, C_MUTED, "");
    lv_obj_set_size(v, w - (stacked ? 14 : 18), 2 * l11);
    lv_label_set_long_mode(v, LV_LABEL_LONG_DOT);   // wraps over two lines, dots only past the second
    lv_obj_set_pos(v, stacked ? 8 : 10, pad + top + 3);
    st_tv[i] = v;
  }
}

static lv_obj_t* st_back_btn = nullptr;
static void st_build_cat(lv_obj_t* body, int cat);
static void st_fill();
// v2 (Andy, 2026-12-06: "settings page prob needs to be a list too with collapsible headers for each section"): one
// list; each section is a header row (icon, name, a one-line summary, chevron) that opens its settings below it.
// Which sections are open is kept while the radio runs.
static bool st_open[16];
static bool st_open_loaded = false;
static void st_open_load() {   // which sections were open, kept across restarts (2.1.0; key "stopen2" since the seven sections of 2.4.4)
  if (st_open_loaded) return; st_open_loaded = true;
  Preferences p; if (!p.begin("msui", true)) return;
  uint16_t m = p.getUShort("stopen2", 0); p.end();
  for (int i = 0; i < 16; i++) st_open[i] = (m >> i) & 1;
}
static void st_hdr_cb(lv_event_t* e) {
  int i = (int)(intptr_t) lv_event_get_user_data(e);
  st_open[i] = !st_open[i];
  { uint16_t m = 0; for (int k = 0; k < 16; k++) if (st_open[k]) m |= 1 << k; Preferences p; if (p.begin("msui", false)) { p.putUShort("stopen2", m); p.end(); } }
  int32_t y = lv_obj_get_scroll_y(st_body);
  st_fill(); refresh_page(P_SETTINGS, false);
  lv_obj_scroll_to_y(st_body, y, LV_ANIM_OFF);
}
#ifdef MS_TDECK_UI
// Eight groups, each with what it is set to now; a group opens its own page. Typing looks through all of them.
static void st_list(lv_obj_t* body) {
  if (st_find[0]) {
    char b[48]; snprintf(b, sizeof(b), "Looking for \"%s\"", st_find); kit_caption(body, b);
    st_found = 0; for (int i = 0; i < NCATS; i++) st_build_cat(body, i);
    if (!st_found) kit_empty(body, "Nothing by that name", "Backspace clears it.");
    return;
  }
  for (int i = 0; i < NCATS; i++) {
    lv_obj_t* r = kit_row(body, CATS[i].icon, *CATS[i].color, CATS[i].title, " ", LV_SYMBOL_RIGHT, st_cat_cb, (void*)(intptr_t)i);
    st_tv[i] = kit_row_sub(r);
  }
}
bool settings_key(uint8_t c) {
  size_t n = strlen(st_find);
  if (c == 0x08) { if (!n) return false; st_find[n - 1] = 0; }
  else if (c == 0x1B) { if (!n) return false; st_find[0] = 0; }
  else if (c > 0x20 && c < 0x7F || (c == 0x20 && n)) { if (n + 1 >= sizeof(st_find)) return true; st_find[n] = c; st_find[n + 1] = 0; }
  else return false;
  st_cat = -1; st_fill(); refresh_page(P_SETTINGS, false);
  return true;
}
#else
static void st_list(lv_obj_t* body) {
  st_open_load();
  int l11 = lv_font_get_line_height(&ms_font_11), l15 = lv_font_get_line_height(&ms_font_15b);
  const int pad = KEYSZ(8, 4);
  int h = pad + l15 + l11 + pad; if (h < KEYSZ(48, 40)) h = KEYSZ(48, 40);
  const lv_font_t* nf = &ms_font_15b;   // one size for all of them: the smaller one when a name does not fit
  for (const StCat& c : CATS) if (lv_text_get_width(c.title, strlen(c.title), &ms_font_15b, 0) > SW - 12 - 42 - 28) nf = &ms_font_13;
  for (int i = 0; i < NCATS; i++) {
    lv_obj_t* r = card(body, SW - 12, h);
    pressable(r);
    if (st_open[i]) { lv_obj_set_style_border_color(r, C(C_ACCENT), 0); }
    lv_obj_add_event_cb(r, st_hdr_cb, LV_EVENT_CLICKED, (void*)(intptr_t)i);
    lv_obj_t* ic = label(r, &ms_icons_22, *CATS[i].color, CATS[i].icon);
    lv_obj_align(ic, LV_ALIGN_LEFT_MID, 10, 0);
    lv_obj_t* nm = label(r, &ms_font_15b, C_TEXT, CATS[i].title);
    lv_obj_set_size(nm, SW - 12 - 42 - 28, l15); lv_label_set_long_mode(nm, LV_LABEL_LONG_DOT);   // one line, up to the arrow
    lv_obj_set_style_text_font(nm, nf, 0);
    lv_obj_set_pos(nm, 42, pad);
    lv_obj_t* v = label(r, &ms_font_11, C_MUTED, "");
    lv_obj_set_size(v, SW - 12 - 42 - 28, l11); lv_label_set_long_mode(v, LV_LABEL_LONG_DOT);
    lv_obj_set_pos(v, 42, pad + l15);
    st_tv[i] = v;
    lv_obj_t* ch = label(r, &ms_font_13, st_open[i] ? C_ACCENT : C_MUTED, st_open[i] ? LV_SYMBOL_DOWN : LV_SYMBOL_RIGHT);
    lv_obj_align(ch, LV_ALIGN_RIGHT_MID, -12, 0);
    if (st_open[i]) { st_grp = nullptr; st_build_cat(body, i); st_grp = nullptr; }
  }
}
#endif
static void st_fill() {
  if (st_back_btn) { if (st_cat < 0) lv_obj_add_flag(st_back_btn, LV_OBJ_FLAG_HIDDEN); else lv_obj_remove_flag(st_back_btn, LV_OBJ_FLAG_HIDDEN); }   // landscape: Settings is a rail tab
  // the title moves left when there is no back arrow (it stayed indented where the hidden arrow was)
  if (st_title) lv_obj_align(lv_obj_get_parent(st_title), LV_ALIGN_LEFT_MID, st_cat < 0 ? 10 : KEYSZ(46, 38), 0);
  for (int i = 0; i < ST_N; i++) { st_row[i] = st_ttl[i] = st_val[i] = st_sw[i] = nullptr; st_two[i] = -1; }
  for (int i = 0; i < NCATS; i++) st_tv[i] = nullptr;
  st_about = nullptr; st_grp = nullptr;
  lv_obj_clean(st_body);
  lv_obj_scroll_to_y(st_body, 0, LV_ANIM_OFF);
  lv_label_set_text(st_title, st_cat < 0 ? "Settings" : CATS[st_cat].title);
  lv_obj_t* body = st_body;
  if (st_cat < 0) { st_list(body); return; }
  st_build_cat(body, st_cat);
}

// one category's rows (its own page, or opened under its header in the list)
static void st_build_cat(lv_obj_t* body, int cat) {
#ifdef MS_TDECK_UI
  switch (cat) {
    case 0: row(body, 61, "Name"); row(body, 7, "Share position in adverts", true); row(body, 63, "GPS and position"); row(body, 17, "MeshSonar account"); row(body, 59, "Profile"); row(body, 49, "Set up"); break;
    case 1:
      row(body, 36, "Radio settings"); row(body, 31, "Flood scope (region)"); row(body, 29, "Path hash size");
      row(body, 30, "Repeat packets", true); row(body, 12, "Direct message acks"); row(body, 24, "RX boosted gain"); break;
    case 2: row(body, 5, "Bluetooth", true); row(body, 6, "Pairing PIN"); row(body, 37, "Wi-Fi"); note(body, "Any MeshCore app connects over Bluetooth."); break;
    case 3:
      row(body, 16, "Sounds and quiet hours"); row(body, 13, "Channel message banners", true); row(body, 35, "Auto-retry DMs", true); row(body, 45, "Word suggestions", true);
      row(body, 8, "Add new contacts"); row(body, 53, "Manage contacts");
      section(body, "WHO GETS MY TELEMETRY"); row(body, 10, "Position"); row(body, 9, "Battery"); row(body, 11, "Sensors"); break;
    case 4:
      row(body, 50, "Look"); row(body, 34, "Theme"); row(body, 18, "Text size"); row(body, 0, "Brightness"); row(body, 1, "Screen turns off after");
      row(body, 19, "Lock screen"); row(body, 44, "Messages when locked", true); row(body, 42, "Distances"); row(body, 14, "24-hour clock", true); row(body, 46, "Invert colors", true); break;
    case 5:
      section(body, "POCKET LOCK"); row(body, 58, "Lock now"); row(body, 54, "Locks by itself"); row(body, 55, "Opens with"); row(body, 56, "Message lights the clock", true);
      note(body, "Locked: the screen is dark, and touch and the ball do nothing.");
      section(body, "PIN"); row(body, 4, "Lock screen PIN", true);
      section(body, "KEYS"); row(body, 51, "Shortcuts"); row(body, 57, "Keyboard light"); row(body, 47, "Reverse trackball", true); row(body, 28, "Touch sensitivity"); row(body, 62, "Check the keyboard again"); break;
    case 6: row(body, 52, "Map packs"); row(body, 60, "Map layers"); row(body, 32, "Region"); row(body, 33, "Refresh region data"); row(body, 38, "Sharing"); break;
    case 7:
      row(body, 39, "Updates"); row(body, 41, "Device info"); row(body, 20, "Clock"); row(body, 3, "Time zone"); row(body, 48, "Hardware check");
      section(body, "BATTERY SCALE"); row(body, 21, "Battery empty at"); row(body, 22, "Battery full at"); row(body, 23, "Calibrate full");
      section(body, ""); row(body, 15, "Restart the radio");
      if (st_find[0]) break;
      st_about = label(body, &ms_font_11, C_MUTED, ""); lv_obj_set_width(st_about, SW - 20); lv_label_set_long_mode(st_about, LV_LABEL_LONG_WRAP); lv_obj_set_style_pad_top(st_about, 8, 0); lv_obj_set_style_pad_left(st_about, 4, 0);
      break;
  }
#else
  switch (cat) {
    case 0:   // Phone and Wi-Fi
      row(body, 5, "Bluetooth", true); row(body, 6, "Pairing PIN"); row(body, 37, "Wi-Fi");
      note(body, "Backup: Wi-Fi > Phone or computer.");
      break;
    case 1:   // Radio
      row(body, 36, "Radio settings"); row(body, 31, "Flood scope (region)");
      row(body, 7, "Share position in adverts", true); row(body, 8, "Add new contacts");
      break;
    case 2:   // Messages, sounds
      row(body, 35, "Auto-retry DMs", true); row(body, 16, "Sounds and quiet hours"); row(body, 13, "Channel message banners", true);
      row(body, 45, "Word suggestions", true);
      note(body, "To silence one chat, open it and " MS_TAP_L " the bell.");
      break;
    case 3:   // Screen
      row(body, 0, "Brightness"); row(body, 34, "Theme"); row(body, 18, "Text size");
      row(body, 1, "Screen turns off after"); row(body, 19, "Lock screen"); row(body, 44, "Messages on the lock screen", true);
#if defined(MS_BOARD_TDECK)      // the keyboard fixes the screen's direction, and any key or touch wakes it
      row(body, 46, "Invert colors", true);
#elif !defined(MS_BOARD_M9)   // no touch, no button, and the keys fix which way up it is held
      row(body, 43, "Wake the screen with"); row(body, 26, "Press the button twice");
      row(body, 2, "Rotation");
#endif
      row(body, 42, "Distances");   // firmware 2.3: same three choices as the site and app
      break;
    case 4:   // MeshSonar
      row(body, 38, "Sharing"); row(body, 17, "MeshSonar account");
      row(body, 32, "Region"); row(body, 33, "Refresh region data");
      break;
    case 5:   // Device
      row(body, 39, "Updates"); row(body, 41, "Device info");
      row(body, 20, "Clock"); row(body, 14, "24-hour clock", true); row(body, 3, "Time zone");
#ifdef MS_HW_CHECK
      row(body, 48, "Hardware check");
#endif
      row(body, 4, "Lock screen PIN", true); row(body, 15, "Restart the radio");
      st_about = label(body, &ms_font_11, C_MUTED, "");
      lv_obj_set_width(st_about, SW - 20); lv_label_set_long_mode(st_about, LV_LABEL_LONG_WRAP);
      lv_obj_set_style_pad_top(st_about, 8, 0);
      lv_obj_set_style_pad_left(st_about, 4, 0);
      break;
    case 6:   // Advanced: right as they are for almost everyone
      section(body, "RADIO");
      row(body, 29, "Path hash size (outgoing)"); row(body, 30, "Repeat packets (act as a repeater)", true);
      row(body, 12, "Direct message acks"); row(body, 24, "RX boosted gain");
#if !defined(MS_BOARD_M9) && !defined(MS_BOARD_TDECK)
      row(body, 25, "Front-end amplifier", true);
#endif
      section(body, "WHO GETS MY TELEMETRY");
      row(body, 10, "Position"); row(body, 9, "Battery"); row(body, 11, "Sensors");
      section(body, "BATTERY SCALE");
      row(body, 21, "Battery empty at"); row(body, 22, "Battery full at"); row(body, 23, "Calibrate full");
#ifndef MS_BOARD_M9
      section(body, "TOUCH AND KEYS");
      row(body, 28, "Touch sensitivity");
#ifdef MS_TOUCH_SHARES_LCD_RESET
      row(body, 49, "Touch test");
#endif
#ifdef MS_BOARD_TDECK
      row(body, 47, "Reverse trackball", true);
#else
      row(body, 27, "CardKB keyboard");
#endif
#endif
      break;
  }
#endif
}

// A rebuild (rotation, theme, text size, units) made the list new, at its top: whoever turned the screen had to scroll back
// to Rotation for every quarter. Now the setting just pressed comes back in the middle of the glass, the one place that
// stays under the finger however the screen turns. With none pressed lately, the list stays about where it was.
static int st_keep_id = -1; static int32_t st_keep_y = 0;
void settings_keep() {
  st_keep_id = -1; st_keep_y = 0;
  if (cur_page != P_SETTINGS || !pages[P_SETTINGS] || !st_body) return;
  st_keep_y = lv_obj_get_scroll_y(st_body);
  if (st_pressed >= 0 && millis() - st_pressed_at < 120000 && st_row[st_pressed]) st_keep_id = st_pressed;
}
void settings_restore() {
  if (cur_page != P_SETTINGS || !st_body) return;
  lv_obj_update_layout(st_body);
  int32_t y = st_keep_y;
  if (st_keep_id >= 0 && st_row[st_keep_id]) {
    lv_area_t a; lv_obj_get_coords(st_row[st_keep_id], &a);
    y = lv_obj_get_scroll_y(st_body) + (a.y1 + a.y2) / 2 - SH / 2;
  }
  int32_t most = lv_obj_get_scroll_y(st_body) + lv_obj_get_scroll_bottom(st_body);
  if (y > most) y = most;
  if (y < 0) y = 0;
  lv_obj_scroll_to_y(st_body, y, LV_ANIM_OFF);
}

void build_settings() {
  int l13 = lv_font_get_line_height(&ms_font_13);
  st_rh1 = KEYSZ(l13 + 16 < 44 ? 44 : l13 + 16, l13 + 14);
  st_rh2 = KEYSZ(2 * l13 + 14 < 46 ? 46 : 2 * l13 + 14, 2 * l13 + 8);
#ifdef MS_TDECK_UI
  st_rh1 = LV_MAX(kit_row_h(), l13 + 10); st_rh2 = LV_MAX(st_rh1, 2 * l13 + 8);
#endif
  lv_obj_t* p = pages[P_SETTINGS] = make_page(false);   // v2: a tab (the bar stays)
  lv_obj_t* hd = header(p, "Settings", st_back, nullptr, &st_title, nullptr);
  st_back_btn = lv_obj_get_child(hd, 0);
  st_body = scroll_list(p, SW, CH() - 34);
  lv_obj_set_pos(st_body, 0, 34);
#ifndef MS_TDECK_UI
  lv_obj_set_style_pad_all(st_body, 6, 0);
  lv_obj_set_style_pad_row(st_body, 4, 0);
#endif
  st_fill();
}

static void sv(int id, const char* t) { lbl_set(st_val[id], t); }
static void svf(int id, const char* fmt, ...) {
  char b[64]; va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof(b), fmt, ap); va_end(ap);
  lbl_set(st_val[id], b);
}

// The tiles' value lines: the same prefs and modules the category rows read, never a stored copy.
static void st_tile_values() {
  if (!st_tv[0]) return;   // a category page is open
#ifdef MS_TDECK_UI
  lv_obj_t** tv = st_tv; static const uint8_t AT[7] = { 2, 1, 3, 4, 6, 7, 5 };   // the older groups' lines on the T-Deck's
#define st_tv_(i) tv[AT[i]]
  lbl_set(tv[0], T->prefs()->node_name);
#else
#define st_tv_(i) st_tv[i]
#endif
  NodePrefs* p = T->prefs();
  char b[64];
  // Radio: frequency and transmit power
  snprintf(b, sizeof(b), "%.3f · %d dBm", p->freq, p->tx_power_dbm); lbl_set(st_tv_(1), b);
  // Phone and Wi-Fi: Bluetooth link, Wi-Fi state
  snprintf(b, sizeof(b), "%s · %s", !T->bleOn() ? "BT off" : (T->appConnected() ? "BT linked" : "BT on"),
           !MSWifi::enabled() ? "Wi-Fi off" : (MSWifi::connected() ? "Wi-Fi on" : "Wi-Fi joining"));
  lbl_set(st_tv_(0), b);
  // Messages, sounds: auto-retry, then the notification settings (MSUINotify saves them in NVS "msntf"; read at most every 5 s)
  {
    static uint32_t read_at = 0; static bool alerts = true;
    if (!read_at || millis() - read_at > 5000) {
      Preferences np;
      if (np.begin("msntf", true)) {
        bool buz = np.getBool("buz", true), fl = np.getBool("fl", true); uint8_t ev = np.getUChar("ev", 0x3D);
        alerts = ev != 0 && (buz || fl);
        np.end();
      }
      read_at = millis() ? millis() : 1;
    }
    snprintf(b, sizeof(b), "Retry %s · %s", T->autoRetry() ? "on" : "off", !alerts ? "muted" : (notify_quiet_now() ? "quiet hours now" : "alerts on"));
    lbl_set(st_tv_(2), b);
  }
  // Screen: theme and brightness
  snprintf(b, sizeof(b), "%s · %d%% · %s", theme_name(theme_id), brightness_pct(), MSUnits::metric() ? "km" : "mi"); lbl_set(st_tv_(3), b);
  // MeshSonar: region code and whether packets are shared
  if (MSUplink::shareOn()) {
    const MSNetStats::Data& d = MSNetStats::data();
    const char* code = d.code[0] ? d.code : MSUplink::iata();
    uint32_t w = MSUplink::pendingCount();   // what is waiting, and why when it is held (2.1.0)
    if (code && code[0] && !MSUplink::regionKnown() && !MSUplink::mqttConnected()) snprintf(b, sizeof(b), "%s · needs GPS", code);
    else if (code && code[0] && w) snprintf(b, sizeof(b), "%s · %lu waiting", code, (unsigned long)w);
    else if (code && code[0]) snprintf(b, sizeof(b), "%s · sharing", code); else snprintf(b, sizeof(b), "Sharing on");
  } else snprintf(b, sizeof(b), "Sharing off");
  lbl_set(st_tv_(4), b);
  // Device: firmware version and battery
  snprintf(b, sizeof(b), "%s · %d%%", MS_FW_VERSION, batt_pct()); lbl_set(st_tv_(5), b);
#ifdef MS_TDECK_UI
  snprintf(b, sizeof(b), "Pocket lock: %s", pl_auto ? "on" : "by hand, Alt + L"); lbl_set(tv[5], b);
#elif defined(MS_BOARD_M9)
  lbl_set(st_tv_(6), "Telemetry, battery");
#else
  lbl_set(st_tv_(6), "Telemetry, touch");
#endif
}

void refresh_settings() {
  static const char* WHO[3] = { "No one", "Allowed contacts", "Everyone" };
  NodePrefs* p = T->prefs();
  int ti = 0; for (int k = 0; k < 6; k++) if (TIMEOUTS[k] == screen_timeout_ms) ti = k;
  svf(0, "%d %%", brightness_pct());
  sv(1, TIMEOUT_NAMES[ti]);
  { static const char* const RN[4] = { "Landscape", "Portrait", "Landscape, flipped", "Portrait, flipped" };
    if (!imu()->isOk()) svf(2, "%s · " MS_TAP_L " to turn", RN[rotation() & 3]);
    else sv(2, rotationLocked() ? "Locked" : "Auto"); }
  sv(3, TZ_NAMES[tz_idx]);
  sv(4, lock_set ? "On" : "Off");
  sv(5, T->bleOn() ? (T->appConnected() ? "On · connected" : "On") : "Off");
  svf(6, "%06u%s", (unsigned)the_mesh.getBLEPin(), p->ble_pin ? "" : " (default)");
  sv(7, p->advert_loc_policy ? "Shared" : "Hidden");
  if (!(p->manual_add_contacts & 1)) sv(8, "Automatically");
  else switch (p->autoadd_config & 0x1E) { case 0x02: sv(8, "Companions only"); break; case 0x04: sv(8, "Repeaters only"); break;
                                           case 0x0A: sv(8, "Companions and rooms"); break; case 0: sv(8, "Ask me"); break; default: sv(8, "Custom"); }
  sv(30, p->isRepeatEn() ? "On" : "Off");
  { char ds[34]; MSScopes::defaultScope(ds, sizeof(ds)); sv(31, ds[0] ? ds : "None"); }
  sv(35, T->autoRetry() ? "On" : "Off");
  {
    const MSNetStats::Data& d = MSNetStats::data();
    const char* how = MSNetStats::manualRegion()[0] ? "set by you" : "auto";
    if (d.slug[0]) svf(32, MSNetStats::manualRegion()[0] ? "%s (%s) · %s" : "%s (%s)", d.name, d.code, how);
    else if (MSNetStats::manualRegion()[0]) {   // not looked up yet: the code as it is written everywhere else, in capitals
      char up[24]; int k = 0; for (const char* c = MSNetStats::manualRegion(); *c && k < 23; c++) up[k++] = toupper(*c); up[k] = 0;
      svf(32, "%s · %s", up, how);
    }
    else sv(32, "Automatic");
    if (region_refreshing()) sv(33, "Updating...");
    else {
      uint32_t f = MSMapNet::overlayFetchedAt(), t = rtc_clock.getCurrentTime();
      if (!f) sv(33, MSWifi::connected() ? "Not yet · " MS_TAP_L : "Not yet · needs Wi-Fi");
      else {
        uint32_t a = t > f ? t - f : 0; char ago[24];
        if (a < 120) snprintf(ago, sizeof(ago), "just now");
        else if (a < 7200) snprintf(ago, sizeof(ago), "%u min ago", (unsigned)(a / 60));
        else if (a < 172800) snprintf(ago, sizeof(ago), "%u h ago", (unsigned)(a / 3600));
        else snprintf(ago, sizeof(ago), "%u days ago", (unsigned)(a / 86400));
        svf(33, "%d repeaters · %s", MSMapNet::rptCount(), ago);
      }
    }
  }
  sv(9, WHO[p->telemetry_mode_base % 3]);
  sv(10, WHO[p->telemetry_mode_loc % 3]);
  sv(11, WHO[p->telemetry_mode_env % 3]);
  sv(12, p->multi_acks ? "2 acks" : "1 ack");
  sv(13, channel_banners ? "On" : "Off");
  sv(45, word_row_on ? "On" : "Off");
  sv(15, LV_SYMBOL_RIGHT);
  sv(16, LV_SYMBOL_RIGHT);
  sv(17, LV_SYMBOL_RIGHT);
  sv(18, font_large ? "Large" : "Normal");
  sv(34, theme_name(theme_id));
  sv(19, !screensaver_on ? "Off" : lock_list ? "List" : "Tiles"); sw_set(44, lock_text);
  if (clock_set()) {
    char c[12]; fmt_clock_ampm(c, sizeof(c), rtc_clock.getCurrentTime());
    svf(20, "%s · %s", c, clock_source());
    lbl_color(st_val[20], C_ACCENT);
  } else {
    sv(20, LV_SYMBOL_WARNING " Not set");
    lbl_color(st_val[20], C_DANGER);
  }
  svf(21, "%.2f V", batt_empty_mv / 1000.0f);
  svf(22, "%.2f V", batt_full_mv / 1000.0f);
  { int mv = T->battMv(); svf(23, "%.2f V · %d %%", mv / 1000.0f, batt_percent(mv)); }
  sv(24, p->rx_boosted_gain ? "On" : "Off");
  sv(25, fem_adjustable() ? (fem_on() ? "On" : "Off") : "Fixed");
  { static const char* const HS[3] = { "1 byte", "2 bytes", "3 bytes" }; sv(29, HS[p->path_hash_mode % 3]); }
  static const char* DBL[4] = { "Nothing", "Screen off", "Zero-hop advert", "Turn the screen" };
  sv(26, DBL[btn_double_action & 3]);
  sv(43, wake_button_only ? "Button only" : "Touch or button");
  sv(27, MSKbd::present() ? "Connected" : "Not found");
  sv(28, MSTouch::sensitivityName(touch()->sensitivity()));
  svf(36, "%.3f · SF%d · %d dBm", p->freq, p->sf, p->tx_power_dbm);
  sv(37, !MSWifi::enabled() ? "Off" : MSWifi::connected() ? MSWifi::ssid() : "On, not connected");
  sv(38, share_word());
  sv(39, "v" MS_FW_VERSION);
  sv(41, "Radio, battery, memory");
  { const char* un = MSUnits::pref() == MSUnits::AUTO ? (MSUnits::metric() ? "Automatic · km" : "Automatic · miles") : MSUnits::prefName(MSUnits::pref());
    sv(42, un); }
  // switch rows show their state (the value text stays set for the console and for "Fixed")
  sw_set(4, lock_set); sw_set(5, T->bleOn()); sw_set(7, p->advert_loc_policy != 0); sw_set(12, p->multi_acks != 0);
  sw_set(13, channel_banners); sw_set(45, word_row_on); sw_set(14, clock_24); sw_set(30, p->isRepeatEn()); sw_set(35, T->autoRetry());
  sw_set(25, fem_on(), fem_adjustable());
#ifdef MS_BOARD_TDECK
  sw_set(46, screen_inverted); sw_set(47, MSKeysTDeck::ballReversed());
#endif
#ifdef MS_HW_CHECK
  sv(48, LV_SYMBOL_RIGHT);
#endif
#ifdef MS_TOUCH_SHARES_LCD_RESET
  sv(49, LV_SYMBOL_RIGHT);
#endif
#ifdef MS_TDECK_UI
  for (int i : { 49, 50, 51, 52, 53, 58, 59, 60, 62 }) sv(i, LV_SYMBOL_RIGHT);
  sv(54, PL_AUTO[pl_auto % 5]); sv(55, PL_WAKE[pl_wake % 3]); sw_set(56, pl_light); sv(57, KL[kl_now()]); sv(61, p->node_name);
  sv(63, !p->gps_enabled ? "Off" : T->sensors() && T->sensors()->getLocationProvider() && T->sensors()->getLocationProvider()->isValid() ? "Fix" : "On, no fix yet");
#endif
  for (int i = 0; i < ST_N; i++) fit_row(i);
  st_tile_values();
  char key[20]; hex6(the_mesh.self_id.pub_key, key);
  char ab[220];
  snprintf(ab, sizeof(ab), "MeshSonar %s · GPL-3.0\nBuilt on MeshCore %s, MIT\nNode key %s...\n%s",
           MS_FW_VERSION, MS_CORE_VERSION, key, MS_MODEL_NAME);
  lbl_set(st_about, ab);
}

// ------------------------------------------------------------------ GPS
// Facts in two columns, most wanted first: fix and its age, satellites and receiver activity, latitude / longitude,
// altitude, speed and heading, GPS time, what set the clock, whether adverts share the position, the advert position.
// MeshCore's LocationProvider gives position, altitude, satellites, fix and time but no NMEA speed or course, so speed
// and heading are worked out here from successive fixes (while this page is open). Fix age and receiver activity come
// from the provider's diagnostics line (MicroNMEALocationProvider: "fa:" ms since the last valid GGA/RMC, "na:" ms
// since the last good NMEA sentence, "ub:" bytes read); other providers show "-".
static lv_obj_t *gp_sub, *gp_hint, *gp_btn_on, *gp_btn_share;
static lv_obj_t *gp_fix, *gp_age, *gp_sats, *gp_rx, *gp_lat, *gp_lon, *gp_alt, *gp_speed, *gp_head, *gp_time, *gp_clock, *gp_share, *gp_adv;
static double sp_lat = 0, sp_lon = 0; static uint32_t sp_ms = 0; static float sp_kmh = -1, sp_deg = -1;

static void gp_back(lv_event_t* e) { (void)e; nav_back(); }
static void gp_toggle(lv_event_t* e) { (void)e; T->prefs()->gps_enabled = !T->prefs()->gps_enabled; the_mesh.applyGpsPrefs(); the_mesh.savePrefs(); refresh_page(P_GPS, false); }
static void gp_share_cb(lv_event_t* e) {
  (void)e;
  NodePrefs* p = T->prefs(); NodePrefs n = *p;
  n.advert_loc_policy = p->advert_loc_policy ? 0 : 1;
  send_other(&n);
  toast("Position in adverts", n.advert_loc_policy ? "Shared from your next advert on" : "Left out of your adverts", -1);
}

void build_gps() {
  lv_obj_t* p = pages[P_GPS] = make_page(true);
  header(p, "GPS", gp_back, nullptr, nullptr, &gp_sub);
  lv_obj_set_width(gp_sub, SW - 60); lv_label_set_long_mode(gp_sub, LV_LABEL_LONG_DOT);
  lv_obj_t* body = scroll_list(p, SW, FH() - 34);
  lv_obj_set_pos(body, 0, 34);
  lv_obj_set_style_pad_all(body, 6, 0);
  lv_obj_set_style_pad_row(body, 4, 0);
  int iw = SW - 12, bw = (iw - 4) / 2, bh = lv_font_get_line_height(&ms_font_13) + KEYSZ(14, 9);
  // the two actions, compact, side by side (labels say what a tap does now)
  lv_obj_t* br = box(body, iw, bh, NONE);
  flex(br, LV_FLEX_FLOW_ROW, 4);
  gp_btn_on = button(br, bw, bh, C_SURF_HI, C_TEXT, "", gp_toggle, nullptr);
  gp_btn_share = button(br, bw, bh, C_SURF_HI, C_TEXT, "", gp_share_cb, nullptr);
#ifdef MS_BOARD_TDECK   // a T-Deck without GPS stops looking for one after its first start; one can be added later
  if (tdeck_gps_skipped()) button(body, iw, bh, C_SURF_HI, C_ACCENT, "Look for a GPS", [](lv_event_t*) {
    tdeck_gps_look_again(); toast("GPS", "Looking for it at the next start", -1); }, nullptr);
#endif
  lv_obj_t* bl[2] = { lv_obj_get_child(gp_btn_on, 0), lv_obj_get_child(gp_btn_share, 0) };
  for (int i = 0; i < 2; i++) { if (portrait()) lv_obj_set_style_text_font(bl[i], &ms_font_11, 0); lv_obj_set_width(bl[i], bw - 10); lv_label_set_long_mode(bl[i], LV_LABEL_LONG_DOT); lv_obj_set_style_text_align(bl[i], LV_TEXT_ALIGN_CENTER, 0); lv_obj_center(bl[i]); }
  gp_hint = label(body, &ms_font_11, C_BEACON, "Searching. The GPS needs open sky: go outside or near a window.");
  lv_obj_set_width(gp_hint, iw); lv_label_set_long_mode(gp_hint, LV_LABEL_LONG_WRAP);
  lv_obj_add_flag(gp_hint, LV_OBJ_FLAG_HIDDEN);
  lv_obj_t* g = fact_grid(body, iw);
  gp_fix = fact(g, F_HALF, "Fix");                 gp_age = fact(g, F_HALF, "Last fix");
  gp_sats = fact(g, F_HALF, "Satellites");         gp_rx = fact(g, F_HALF, "Receiver");
  gp_lat = fact(g, F_HALF, "Latitude");            gp_lon = fact(g, F_HALF, "Longitude");
  gp_alt = fact(g, F_HALF, "Altitude");            gp_speed = fact(g, F_HALF, "Speed");
  gp_head = fact(g, F_HALF, "Heading");            gp_time = fact(g, F_HALF, "GPS time (UTC)");
  gp_clock = fact(g, F_WIDE, "Radio clock");       gp_share = fact(g, F_WIDE, "In adverts");
  gp_adv = fact(g, F_FULL, "Position to share");
  sp_ms = 0;
}

static bool diag_field(const char* d, const char* key, char* out, size_t n) {
  const char* p = strstr(d, key);
  if (!p || n == 0) return false;
  p += strlen(key);
  size_t i = 0;
  while (p[i] && p[i] != ' ' && i + 1 < n) { out[i] = p[i]; i++; }
  out[i] = 0;
  return i > 0;
}
static void fmt_ms_age(char* out, size_t n, uint32_t ms) {
  uint32_t s = ms / 1000;
  if (s < 2) snprintf(out, n, "just now");
  else if (s < 60) snprintf(out, n, "%u s ago", (unsigned)s);
  else if (s < 3600) snprintf(out, n, "%u min ago", (unsigned)(s / 60));
  else snprintf(out, n, "%u h ago", (unsigned)(s / 3600));
}

void refresh_gps() {
  NodePrefs* np = T->prefs();
  LocationProvider* lp = T->sensors() ? T->sensors()->getLocationProvider() : nullptr;
  bool on = np->gps_enabled && lp, fix = on && lp->isValid();
  char b[96], f[16];
  lbl_set(lv_obj_get_child(gp_btn_on, 0), !lp ? "No GPS" : np->gps_enabled ? "Turn GPS off" : "Turn GPS on");
  lbl_set(lv_obj_get_child(gp_btn_share, 0), np->advert_loc_policy ? (portrait() && font_large ? "Hide" : "Hide position") : (portrait() && font_large ? "Share" : "Share position"));
  // fix, age, receiver
  long sats = on ? lp->satellitesCount() : 0;
  if (!lp) { lbl_set(gp_fix, "No receiver"); lbl_color(gp_fix, C_MUTED); }
  else if (!np->gps_enabled) { lbl_set(gp_fix, "GPS off"); lbl_color(gp_fix, C_MUTED); }
  else if (fix) { lbl_set(gp_fix, "Fix"); lbl_color(gp_fix, C_GOOD); }
  else { lbl_set(gp_fix, "Searching"); lbl_color(gp_fix, C_BEACON); }
  if (on) { snprintf(b, sizeof(b), "%ld", sats); lbl_set(gp_sats, b); } else lbl_set(gp_sats, "-");
  char d[160] = "";
  if (on) lp->formatDiagnostics(d, sizeof(d));
  if (on && diag_field(d, "fa:", f, sizeof(f))) {
    if (!strcmp(f, "never")) lbl_set(gp_age, my_position_source() == POS_LAST_FIX ? "Earlier" : "Never");
    else { fmt_ms_age(b, sizeof(b), strtoul(f, nullptr, 10)); lbl_set(gp_age, b); }
  } else lbl_set(gp_age, fix ? "Now" : "-");
  char ub[16];
  if (on && diag_field(d, "na:", f, sizeof(f))) {
    if (!strcmp(f, "never")) lbl_set(gp_rx, diag_field(d, "ub:", ub, sizeof(ub)) && strtoul(ub, nullptr, 10) ? "Data, no NMEA" : "No data");
    else { uint32_t a = strtoul(f, nullptr, 10); if (a < 3000) lbl_set(gp_rx, "Working"); else { fmt_ms_age(b, sizeof(b), a); char q[40]; snprintf(q, sizeof(q), "Quiet, %s", b); lbl_set(gp_rx, q); } }
  } else lbl_set(gp_rx, "-");
  // position, altitude, speed, heading, time
  if (fix) {
    double la = lp->getLatitude() / 1e6, lo = lp->getLongitude() / 1e6;
    snprintf(b, sizeof(b), "%.6f", la); lbl_set(gp_lat, b);
    snprintf(b, sizeof(b), "%.6f", lo); lbl_set(gp_lon, b);
    long am = lp->getAltitude() / 1000;
    if (MSUnits::metric()) snprintf(b, sizeof(b), "%ld m", am); else snprintf(b, sizeof(b), "%ld ft", (long)lroundf(am * 3.28084f)); lbl_set(gp_alt, b);
    uint32_t now = millis();
    if (!sp_ms || now - sp_ms > 30000) { sp_lat = la; sp_lon = lo; sp_ms = now; sp_kmh = -1; sp_deg = -1; }
    else if (now - sp_ms >= 4000) {
      double dy = (la - sp_lat) * 111320.0, dx = (lo - sp_lon) * 111320.0 * cos(la * M_PI / 180.0);
      double dist = sqrt(dx * dx + dy * dy), dt = (now - sp_ms) / 1000.0;
      sp_kmh = dist / dt * 3.6f;
      if (sp_kmh < 2) sp_kmh = 0;                  // GPS jitter while standing still
      sp_deg = dist >= 8 ? fmod(atan2(dx, dy) * 180.0 / M_PI + 360.0, 360.0) : -1;
      sp_lat = la; sp_lon = lo; sp_ms = now;
    }
    if (sp_kmh < 0) lbl_set(gp_speed, "Measuring...");
    else if (sp_kmh == 0) lbl_set(gp_speed, "Not moving");
    else { if (MSUnits::metric()) snprintf(b, sizeof(b), "%.0f km/h", sp_kmh); else snprintf(b, sizeof(b), "%.0f mph", sp_kmh / 1.609344f); lbl_set(gp_speed, b); }
    if (sp_deg < 0) lbl_set(gp_head, "-");
    else {
      static const char* DIR[8] = { "N", "NE", "E", "SE", "S", "SW", "W", "NW" };
      snprintf(b, sizeof(b), "%.0f° %s", sp_deg, DIR[((int)((sp_deg + 22.5f) / 45)) & 7]); lbl_set(gp_head, b);
    }
    time_t t = lp->getTimestamp(); struct tm u; gmtime_r(&t, &u);
    snprintf(b, sizeof(b), "%02d:%02d:%02d", u.tm_hour, u.tm_min, u.tm_sec); lbl_set(gp_time, b);
  } else {
    sp_ms = 0;
    lbl_set(gp_lat, "-"); lbl_set(gp_lon, "-"); lbl_set(gp_alt, "-"); lbl_set(gp_speed, "-"); lbl_set(gp_head, "-"); lbl_set(gp_time, "-");
  }
  if (clock_set()) { char c[12]; fmt_clock_ampm(c, sizeof(c), rtc_clock.getCurrentTime()); snprintf(b, sizeof(b), "%s · %s", c, clock_source()); lbl_set(gp_clock, b); lbl_color(gp_clock, C_TEXT); }
  else { lbl_set(gp_clock, "Not set"); lbl_color(gp_clock, C_DANGER); }
  lbl_set(gp_share, np->advert_loc_policy ? "Shared" : "Hidden");
  lbl_color(gp_share, np->advert_loc_policy ? C_ACCENT : C_TEXT);
  double la = T->sensors() ? T->sensors()->node_lat : 0, lo = T->sensors() ? T->sensors()->node_lon : 0;
  if (la != 0 || lo != 0) snprintf(b, sizeof(b), "%.5f, %.5f", la, lo); else snprintf(b, sizeof(b), "None yet");
  lbl_set(gp_adv, b);
  // header line and the indoor hint
  if (!lp) snprintf(b, sizeof(b), "No GPS receiver on this board");
  else if (!np->gps_enabled) snprintf(b, sizeof(b), "Off");
  else if (fix) snprintf(b, sizeof(b), "Fix · %ld satellites", sats);
  else snprintf(b, sizeof(b), "Searching · %ld satellites", sats);
  lbl_set(gp_sub, b);
  if (on && !fix) lv_obj_remove_flag(gp_hint, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(gp_hint, LV_OBJ_FLAG_HIDDEN);
}

// ------------------------------------------------------------------ own sensors
// One row per reading: name on the left, value with its unit on the right (portrait: name above, value under it).
// Battery first (volts and percent on the Settings > Battery scale), then every reading MeshCore's sensor manager gives
// (the same ones others can request as telemetry; position as latitude / longitude / altitude rows), then, when the
// radio has no temperature sensor, the ESP32-S3 chip temperature, labelled as such (the chip runs warmer than the air).
// Read when the page opens and every 10 s; the rows are made once and only their text changes.
static const int SN_ROWS = 16;
static lv_obj_t *sn_sub, *sn_foot;
static lv_obj_t *sn_row[SN_ROWS], *sn_name[SN_ROWS], *sn_val[SN_ROWS];
static uint32_t sn_read_ms = 0;
static void sn_back(lv_event_t* e) { (void)e; nav_back(); }

void build_sensors() {
  lv_obj_t* p = pages[P_SENSORS] = make_page(true);
  header(p, "Sensors", sn_back, nullptr, nullptr, &sn_sub);
  lv_obj_t* body = scroll_list(p, SW, FH() - 34);
  lv_obj_set_pos(body, 0, 34);
  lv_obj_set_style_pad_all(body, 6, 0);
  lv_obj_set_style_pad_row(body, 4, 0);
  int iw = SW - 12, l11 = lv_font_get_line_height(&ms_font_11), l13 = lv_font_get_line_height(&ms_font_13);
  bool pt = portrait();
  for (int i = 0; i < SN_ROWS; i++) {
    lv_obj_t* r = sn_row[i] = box(body, iw, pt ? 3 + l11 + l13 + 3 : l13 + 12, C_SURF, 6);
    if (pt) {
      sn_name[i] = label(r, &ms_font_11, C_MUTED, "");
      lv_obj_set_size(sn_name[i], iw - 16, l11); lv_obj_set_pos(sn_name[i], 8, 2);
      sn_val[i] = label(r, &ms_font_13, C_TEXT, "");
      lv_obj_set_size(sn_val[i], iw - 16, l13); lv_obj_set_pos(sn_val[i], 8, 2 + l11);
    } else {
      int nw = (iw - 16) * 11 / 20;
      sn_name[i] = label(r, &ms_font_13, C_MUTED, "");
      lv_obj_set_size(sn_name[i], nw, l13); lv_obj_align(sn_name[i], LV_ALIGN_LEFT_MID, 8, 0);
      sn_val[i] = label(r, &ms_font_13, C_TEXT, "");
      lv_obj_set_size(sn_val[i], iw - 16 - nw - 6, l13); lv_obj_align(sn_val[i], LV_ALIGN_RIGHT_MID, -8, 0);
      lv_obj_set_style_text_align(sn_val[i], LV_TEXT_ALIGN_RIGHT, 0);
    }
    lv_label_set_long_mode(sn_name[i], LV_LABEL_LONG_DOT);
    lv_label_set_long_mode(sn_val[i], LV_LABEL_LONG_DOT);
    lv_obj_add_flag(r, LV_OBJ_FLAG_HIDDEN);
  }
  sn_foot = label(body, &ms_font_11, C_MUTED, "");
  lv_obj_set_width(sn_foot, iw); lv_label_set_long_mode(sn_foot, LV_LABEL_LONG_WRAP);
  sn_read_ms = 0;
}

static int sn_n;
static void sn_put(const char* name, const char* val) {
  if (sn_n >= SN_ROWS) return;
  lbl_set(sn_name[sn_n], name); lbl_set(sn_val[sn_n], val);
  lv_obj_remove_flag(sn_row[sn_n], LV_OBJ_FLAG_HIDDEN);
  sn_n++;
}
// one unit, the one chosen under Distances (the row cut both)
static void sn_temp(char* v, size_t n, float c) { bool m = MSUnits::metric(); snprintf(v, n, "%.1f %s", m ? c : c * 9 / 5 + 32, m ? "°C" : "°F"); }
static void sn_alt(char* v, size_t n, float a) { bool m = MSUnits::metric(); snprintf(v, n, "%.0f %s", m ? a : a * 3.28084f, m ? "m" : "ft"); }
static void sn_name_ch(char* out, size_t n, const char* what, uint8_t ch) {
  if (ch <= 1) snprintf(out, n, "%s", what); else snprintf(out, n, "%s (ch %u)", what, ch);
}

void refresh_sensors() {
  static uint32_t last_call = 0;
  uint32_t now = millis();
  bool opened = !last_call || now - last_call > 5000;   // refreshes come every 2 s while the page is open
  last_call = now;
  if (opened || !sn_read_ms || now - sn_read_ms >= 10000) {
    sn_read_ms = now ? now : 1;
    sn_n = 0;
    char nm[40], v[48];
    int mv = T->board()->getBattMilliVolts();
    snprintf(v, sizeof(v), "%.2f V · %d %%", mv / 1000.0f, batt_percent(mv));
#ifdef MS_USB_ABOVE_MV
    if (on_usb()) strcpy(v, "On USB");   // the reading is the USB voltage then
#endif
    sn_put("Battery", v);
    bool have_temp = false;
    CayenneLPP lpp(160);
    if (T->sensors() && T->sensors()->querySensors(0xFF, lpp)) {
      LPPReader rd(lpp.getBuffer(), lpp.getSize());
      uint8_t ch, type;
      while (rd.readHeader(ch, type) && sn_n < SN_ROWS) {
        float x = 0;
        switch (type) {
          case LPP_VOLTAGE: rd.readVoltage(x); sn_name_ch(nm, sizeof(nm), "Voltage", ch); snprintf(v, sizeof(v), "%.2f V", x); sn_put(nm, v); break;
          case LPP_CURRENT: rd.readCurrent(x); sn_name_ch(nm, sizeof(nm), "Current", ch); snprintf(v, sizeof(v), "%.0f mA", x * 1000); sn_put(nm, v); break;
          case LPP_POWER: rd.readPower(x); sn_name_ch(nm, sizeof(nm), "Power", ch); snprintf(v, sizeof(v), "%.2f W", x); sn_put(nm, v); break;
          case LPP_TEMPERATURE: rd.readTemperature(x); have_temp = true; sn_name_ch(nm, sizeof(nm), "Temperature", ch);
            sn_temp(v, sizeof(v), x); sn_put(nm, v); break;
          case LPP_RELATIVE_HUMIDITY: rd.readRelativeHumidity(x); sn_name_ch(nm, sizeof(nm), "Humidity", ch); snprintf(v, sizeof(v), "%.0f %%", x); sn_put(nm, v); break;
          case LPP_BAROMETRIC_PRESSURE: rd.readPressure(x); sn_name_ch(nm, sizeof(nm), "Pressure", ch); snprintf(v, sizeof(v), "%.1f hPa", x); sn_put(nm, v); break;
          case LPP_ALTITUDE: rd.readAltitude(x); sn_name_ch(nm, sizeof(nm), "Altitude", ch); sn_alt(v, sizeof(v), x); sn_put(nm, v); break;
          case LPP_GPS: { float la, lo, al; rd.readGPS(la, lo, al);
            if (la == 0 && lo == 0) { sn_name_ch(nm, sizeof(nm), "Position", ch); sn_put(nm, "No GPS fix yet"); break; }
            sn_name_ch(nm, sizeof(nm), "Latitude", ch); snprintf(v, sizeof(v), "%.5f", la); sn_put(nm, v);
            sn_name_ch(nm, sizeof(nm), "Longitude", ch); snprintf(v, sizeof(v), "%.5f", lo); sn_put(nm, v);
            if (al == 0) break;   // no fix since the start: the saved position has no altitude
            sn_name_ch(nm, sizeof(nm), "GPS altitude", ch); sn_alt(v, sizeof(v), al); sn_put(nm, v);
            break; }
          default: rd.skipData(type); sn_name_ch(nm, sizeof(nm), "Reading", ch); snprintf(v, sizeof(v), "type %u", type); sn_put(nm, v); break;
        }
      }
    }
    if (!have_temp) {
      float t = temperatureRead();
      if (!isnan(t) && t > -40 && t < 125) { sn_temp(v, sizeof(v), t); sn_put("Chip temp", v); }
    }
    for (int i = sn_n; i < SN_ROWS; i++) lv_obj_add_flag(sn_row[i], LV_OBJ_FLAG_HIDDEN);
    snprintf(nm, sizeof(nm), "%d reading%s", sn_n, sn_n == 1 ? "" : "s");
    lbl_set(sn_sub, nm);
  }
  char f[200], ag[16];
  uint32_t a = (now - sn_read_ms) / 1000;
  if (a < 1) snprintf(ag, sizeof(ag), "just now"); else snprintf(ag, sizeof(ag), "%u s ago", (unsigned)a);
  snprintf(f, sizeof(f), "Read %s, every 10 s. Who may request these: Settings, Advanced.", ag);
  lbl_set(sn_foot, f);
}

}  // namespace MSUI

// ================================================================== app API accessors (src/net/MSAppApi.cpp, UI loop)
#include "MSAppHooks.h"
namespace MSUI {

bool lock_is_set() { return lock_set; }
void lock_now() { if (lock_set) { locked = true; lock_show(); } }

bool lock_set_pin(const char* t) {
  if (lock_set || !t) return false;
  int n = strlen(t); bool digits = n >= 4 && n <= 8;
  for (int i = 0; i < n; i++) if (t[i] < '0' || t[i] > '9') digits = false;
  if (!digits) return false;
  pin_hash(t, lock_hash); lock_set = true; save_settings();
  refresh_page(P_SETTINGS, false);
  return true;
}

int lock_clear(const char* t) {
  if (!lock_set) return -2;
  uint8_t h[8]; pin_hash(t ? t : "", h);
  if (memcmp(h, lock_hash, 8) != 0) return -1;
  lock_set = false; save_settings();
  if (locked) { locked = false; if (lk_ov) { lv_obj_delete(lk_ov); lk_ov = nullptr; } }
  refresh_page(P_SETTINGS, false);
  return 0;
}

}  // namespace MSUI
