// Settings (display, lock, time zone, Bluetooth, sharing, notifications, about), GPS, own sensors, the radio's own
// terminal, the lock screen and per-chat mute. Mesh settings go through MeshCore's companion commands (MSCmd), so
// MeshCore saves them itself; display, lock and notification settings are ours and live in NVS "msui".
#include "MSUIPriv.h"
void ble_apply_pin(uint32_t pin);   // UITask.cpp: set the pairing PIN now (BLE builds)
#include "MSCmd.h"
#include "MSKeyboard.h"
#include "MSTouch.h"
#include "MSWifi.h"
#include <Preferences.h>
#include <SHA256.h>
#include <helpers/sensors/LPPDataHelpers.h>
#include <time.h>

LV_FONT_DECLARE(ms_font_11_l);   // Large text set (Settings > Text size), global like the other fonts
LV_FONT_DECLARE(ms_font_13_l);
LV_FONT_DECLARE(ms_font_15b_l);

namespace MSUI {

uint32_t screen_timeout_ms = 120000;
bool channel_banners = true;
uint16_t batt_empty_mv = 3300, batt_full_mv = 4150;
bool screensaver_on = false;
uint8_t btn_double_action = 0;
bool font_large = false;
static int tz_idx = 0;
static uint8_t lock_hash[8]; static bool lock_set = false; static bool locked = false;

static const uint32_t TIMEOUTS[6] = { 30000, 60000, 120000, 300000, 600000, 0 };
static const char* TIMEOUT_NAMES[6] = { "30 s", "1 min", "2 min", "5 min", "10 min", "Never" };
static const char* TZ_NAMES[8] = { "Eastern", "Central", "Mountain", "Arizona", "Pacific", "Alaska", "Hawaii", "UTC" };
static const char* TZ_RULES[8] = { "EST5EDT,M3.2.0,M11.1.0", "CST6CDT,M3.2.0,M11.1.0", "MST7MDT,M3.2.0,M11.1.0", "MST7",
                                   "PST8PDT,M3.2.0,M11.1.0", "AKST9AKDT,M3.2.0,M11.1.0", "HST10", "UTC0" };

// ------------------------------------------------------------------ stored settings
static void save_settings() {
  Preferences p;
  if (!p.begin("msui", false)) return;
  p.putUInt("scrto", screen_timeout_ms); p.putBool("chbn", channel_banners); p.putUChar("tz", tz_idx);
  p.putBool("lset", lock_set); p.putBytes("lhash", lock_hash, 8);
  p.putUShort("bempty", batt_empty_mv); p.putUShort("bfull", batt_full_mv);
  p.putBool("saver", screensaver_on); p.putUChar("btn2", btn_double_action); p.putBool("fontl", font_large);
  p.end();
}

// ------------------------------------------------------------------ font size
// The Large set is the same Barlow faces two or three pixels bigger (lv_font_conv, see src/fonts headers). Every screen
// uses &ms_font_11 / 13 / 15b, so the glyph sets are swapped inside those font objects and the screens rebuilt.
void fonts_apply(bool large) {
  static lv_font_t n11, n13, n15; static bool saved = false;
  if (!saved) { n11 = ms_font_11; n13 = ms_font_13; n15 = ms_font_15b; saved = true; }
  lv_font_t* f11 = (lv_font_t*)&ms_font_11; lv_font_t* f13 = (lv_font_t*)&ms_font_13; lv_font_t* f15 = (lv_font_t*)&ms_font_15b;
  *f11 = large ? ms_font_11_l : n11;
  *f13 = large ? ms_font_13_l : n13;
  *f15 = large ? ms_font_15b_l : n15;
  // emoji (Noto Emoji, OFL: the ~55 most used on the mesh) behind the text fonts, sized to match; they in turn fall back
  // to Montserrat for the LVGL symbols. Before this, received 👍 and 👋 (the top two replies on the mesh) were boxes.
  f11->fallback = large ? &ms_emoji_13 : &ms_emoji_13;
  f13->fallback = large ? &ms_emoji_16 : &ms_emoji_13;
  f15->fallback = large ? &ms_emoji_18 : &ms_emoji_16;
}

// ------------------------------------------------------------------ battery scale
int batt_percent(int mv) {
  int lo = batt_empty_mv, hi = batt_full_mv;
  if (hi <= lo + 100) { lo = 3300; hi = 4150; }
  int p = (mv - lo) * 100 / (hi - lo);
  return p < 0 ? 0 : (p > 100 ? 100 : p);
}

// ------------------------------------------------------------------ clock: is it set, and what set it
// MeshCore and our Wi-Fi code set the RTC directly, so the source is worked out from what changed when the clock moved:
// a jump while internet time just synced = NTP, a GPS fix held for 10 s = GPS (MeshCore's GPS code syncs the clock
// once the fix is valid), a jump while the phone app is connected = phone app (CMD_SET_DEVICE_TIME). A clock already
// valid at start is an estimate (kept across a restart, or MeshCore's guess from the newest contact).
static const uint32_t T2025 = 1735689600UL;   // 2025-01-01 00:00 UTC
enum { CS_NONE, CS_EST, CS_GPS, CS_NTP, CS_APP, CS_MESH };
static uint8_t clk_src = CS_NONE;
bool clock_set() { return rtc_clock.getCurrentTime() >= T2025; }
const char* clock_source() {
  if (!clock_set()) return "Not set";
  switch (clk_src) {
    case CS_GPS: return "GPS"; case CS_NTP: return "Internet (NTP)"; case CS_APP: return "Phone app";
    case CS_MESH: return "Mesh"; default: return "Estimated";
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
  if (!last_ms) { if (t >= T2025) clk_src = CS_EST; }
  else {
    int32_t drift = (int32_t)(t - (last_t + (now - last_ms) / 1000));
    if (drift > 5 || drift < -5) {
      if (ntp && !ntp_was) clk_src = CS_NTP;
      else if (gps) clk_src = CS_GPS;
      else if (T && T->appConnected()) clk_src = CS_APP;
      else clk_src = CS_MESH;
      Serial.printf("CLOCK set by %s (moved %ld s)\n", clock_source(), (long)drift);
    } else if (ntp && !ntp_was && t >= T2025) clk_src = CS_NTP;
  }
  if (gps_since && now - gps_since > 10000 && t >= T2025 && clk_src != CS_GPS) clk_src = CS_GPS;
  ntp_was = ntp; last_ms = now ? now : 1; last_t = t;
}
void set_screen_timeout(uint32_t ms) { screen_timeout_ms = ms; save_settings(); }

void apply_time_zone() { setenv("TZ", TZ_RULES[tz_idx], 1); tzset(); }

void settings_load() {
  Preferences p;
  if (p.begin("msui", true)) {
    screen_timeout_ms = p.getUInt("scrto", 120000);
    channel_banners = p.getBool("chbn", true);
    tz_idx = p.getUChar("tz", 0) % 8;
    lock_set = p.getBool("lset", false);
    if (p.getBytesLength("lhash") == 8) p.getBytes("lhash", lock_hash, 8);
    batt_empty_mv = p.getUShort("bempty", 3300); batt_full_mv = p.getUShort("bfull", 4150);
    screensaver_on = p.getBool("saver", false);
    btn_double_action = p.getUChar("btn2", 0) % 3;
    font_large = p.getBool("fontl", false);
    p.end();
  }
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
  lk_ov = box(lv_layer_top(), SW, SH, C_BG);
  lv_obj_add_flag(lk_ov, LV_OBJ_FLAG_CLICKABLE);   // swallows touches meant for the screens underneath
  bool land = SW > SH;
  int padw = land ? SW / 2 - 8 : SW - 16, padh = land ? SH - 16 : SH - 110;
  lv_obj_t* info = box(lk_ov, land ? SW / 2 - 8 : SW, land ? SH : 100, NONE);
  lv_obj_set_pos(info, 0, 0);
  lv_obj_t* t = label(info, &ms_font_15b, C_TEXT, LV_SYMBOL_EYE_CLOSE "  Locked");
  lv_obj_align(t, LV_ALIGN_CENTER, 0, -26);
  lk_dots = label(info, &ms_font_22c, C_ACCENT, " ");
  lv_obj_align(lk_dots, LV_ALIGN_CENTER, 0, 4);
  lk_msg = label(info, &ms_font_11, C_MUTED, "Enter your PIN");
  lv_obj_align(lk_msg, LV_ALIGN_CENTER, 0, 30);
  lv_obj_t* pad = box(lk_ov, padw, padh, NONE);
  if (land) lv_obj_set_pos(pad, SW / 2, 8); else lv_obj_set_pos(pad, 8, 102);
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
static lv_obj_t* st_val[32];
static void st_back(lv_event_t* e) { (void)e; showPage(P_MORE); }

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
  MSCmd::setBlePin(pin);
#ifdef BLE_PIN_CODE
  ::ble_apply_pin(pin ? pin : (uint32_t)BLE_PIN_CODE);
#endif
  char m[48]; snprintf(m, sizeof(m), "PIN %06u. New pairings use it now.", (unsigned)(pin ? pin : (uint32_t)BLE_PIN_CODE));
  toast("Bluetooth PIN", m, -1);
  refresh_page(P_SETTINGS, false);
}
static void reboot_done(const char* t) { if (strcmp(t, "reboot") == 0) MSCmd::reboot(); }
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
static bool fem_adjustable() {
#ifdef HELTEC_LORA_V4
  return board.loRaFEMControl.isLnaCanControl();
#else
  return false;
#endif
}
static bool fem_on() {
#ifdef HELTEC_LORA_V4
  return board.loRaFEMControl.isLNAEnabled();
#else
  return false;
#endif
}

static uint8_t next_mode(uint8_t m) { return m == 2 ? 0 : (m == 0 ? 1 : 2); }   // allowed contacts -> everyone -> no one
static void send_other(NodePrefs* p) {
  MSCmd::setOther(p->manual_add_contacts, p->telemetry_mode_base, p->telemetry_mode_loc, p->telemetry_mode_env, p->advert_loc_policy, p->multi_acks);
}

static void st_cb(lv_event_t* e) {
  int id = (int)(intptr_t) lv_event_get_user_data(e);
  NodePrefs* p = T->prefs();
  NodePrefs n = *p;   // changed copy; MeshCore applies and saves it when the command runs
  switch (id) {
    case 0: { uint8_t b = D->getBrightness(); b = b >= 250 ? 64 : (b < 100 ? 128 : (b < 170 ? 192 : 255)); D->setBrightness(b); break; }
    case 1: { int i = 0; for (int k = 0; k < 6; k++) if (TIMEOUTS[k] == screen_timeout_ms) i = k; screen_timeout_ms = TIMEOUTS[(i + 1) % 6]; save_settings(); break; }
    case 2: if (rotationLocked()) setAutoRotate(); else setRotation(rotation(), true); break;
    case 3: tz_idx = (tz_idx + 1) % 8; apply_time_zone(); save_settings(); break;
    case 4: if (lock_set) promptText("Type your PIN to turn the lock off", "", pin_off_done); else promptText("Choose a lock PIN (4 to 8 digits)", "", pin_new_done); return;
    case 5: T->setBle(!T->bleOn()); break;
    case 6: promptText("Bluetooth PIN: 6 digits, or 0 for the default 000000", "", ble_pin_done); return;
    case 7: n.advert_loc_policy = p->advert_loc_policy ? 0 : 1; send_other(&n); break;
    case 8: n.manual_add_contacts = p->manual_add_contacts ? 0 : 1; send_other(&n); break;
    case 9: n.telemetry_mode_base = next_mode(p->telemetry_mode_base); send_other(&n); break;
    case 10: n.telemetry_mode_loc = next_mode(p->telemetry_mode_loc); send_other(&n); break;
    case 11: n.telemetry_mode_env = next_mode(p->telemetry_mode_env); send_other(&n); break;
    case 12: n.multi_acks = p->multi_acks ? 0 : 1; send_other(&n); break;
    case 13: channel_banners = !channel_banners; save_settings(); break;
    case 14: startCalibration(); return;
    case 28: touch()->setSensitivity((touch()->sensitivity() + 1) % 3); break;   // Low -> Medium -> High
    case 15: promptText("Type reboot to restart the radio", "", reboot_done); return;
    case 16: showPage(P_NOTIFY); return;
    case 17: showPage(P_LINK); return;
    case 18: font_large = !font_large; save_settings(); fonts_apply(font_large); request_rebuild(); return;
    case 19: screensaver_on = !screensaver_on; save_settings(); break;
    case 20:
      if (clock_set()) { char b[64]; snprintf(b, sizeof(b), "Set by: %s", clock_source()); toast("Clock", b, -1); }
      else toast("Clock not set", "Join Wi-Fi, get a GPS fix, or connect the phone app", -1);
      return;
    case 21: { char b[8]; snprintf(b, sizeof(b), "%u", batt_empty_mv); promptText("Empty battery voltage, mV (2900-3700)", b, batt_empty_done); return; }
    case 22: { char b[8]; snprintf(b, sizeof(b), "%u", batt_full_mv); promptText("Full battery voltage, mV (3800-4450)", b, batt_full_done); return; }
    case 23: {
      static char q[120];
      snprintf(q, sizeof(q), "Use the battery reading now (%.2f V) as 100 %%? Charge to full and unplug USB first.", T->board()->getBattMilliVolts() / 1000.0f);
      askYesNo("Battery is full", q, "Calibrate", "Cancel", batt_cal_full, nullptr);
      return;
    }
    case 24: MSCmd::localCli(p->rx_boosted_gain ? "set radio.rxgain off" : "set radio.rxgain on"); toast("Receive gain", "Sent to the radio", -1); break;
    case 25:
      if (!fem_adjustable()) { toast("Front-end amplifier", "This radio's front end has no adjustable receive amplifier", -1); return; }
      MSCmd::localCli(fem_on() ? "set radio.fem.rxgain off" : "set radio.fem.rxgain on"); toast("Front-end amplifier", "Sent to the radio", -1); break;
    case 26: btn_double_action = (btn_double_action + 1) % 3; save_settings(); break;
    case 27: MSKbd::rescan(); toast("Keyboard", MSKbd::present() ? "CardKB found" : "No CardKB on either I2C bus", -1); break;
  }
  refresh_page(P_SETTINGS, false);
}

static void section(lv_obj_t* body, const char* t) {
  lv_obj_t* l = label(body, &ms_font_11, C_ACCENT, t);
  lv_obj_set_style_pad_top(l, 6, 0);
}
static void row(lv_obj_t* body, int id, const char* title) {
  lv_obj_t* r = card(body, SW - 12, 36);
  pressable(r);
  lv_obj_add_event_cb(r, st_cb, LV_EVENT_CLICKED, (void*)(intptr_t)id);
  lv_obj_t* l = label(r, &ms_font_13, C_TEXT, title);
  lv_obj_align(l, LV_ALIGN_LEFT_MID, 10, 0);
  st_val[id] = label(r, &ms_font_13, C_ACCENT, "");
  lv_obj_align(st_val[id], LV_ALIGN_RIGHT_MID, -10, 0);
}

static lv_obj_t* st_about;
void build_settings() {
  lv_obj_t* p = pages[P_SETTINGS] = make_page(true);
  header(p, "Settings", st_back, nullptr, nullptr, nullptr);
  lv_obj_t* body = scroll_list(p, SW, FH() - 34);
  lv_obj_set_pos(body, 0, 34);
  lv_obj_set_style_pad_all(body, 6, 0);
  lv_obj_set_style_pad_row(body, 4, 0);
  section(body, "SCREEN");
  row(body, 0, "Brightness"); row(body, 1, "Screen turns off after"); row(body, 2, "Rotation");
  row(body, 3, "Time zone"); row(body, 20, "Clock"); row(body, 4, "Lock screen PIN"); row(body, 28, "Touch sensitivity");
  row(body, 18, "Text size"); row(body, 19, "Idle screen");
  section(body, "BLUETOOTH");
  row(body, 5, "Bluetooth"); row(body, 6, "Pairing PIN");
  section(body, "SHARING AND CONTACTS");
  row(body, 7, "Position in my adverts"); row(body, 8, "Add new contacts");
  row(body, 9, "Who can read my battery"); row(body, 10, "Who can read my position"); row(body, 11, "Who can read my sensors");
  row(body, 12, "Extra ACKs for DMs");
  section(body, "NOTIFICATIONS");
  row(body, 13, "Channel message banners");
  row(body, 16, "Sounds and quiet hours");
  lv_obj_t* mn = label(body, &ms_font_11, C_MUTED, "To silence one chat, open it and tap the bell.");
  lv_obj_set_width(mn, SW - 12); lv_label_set_long_mode(mn, LV_LABEL_LONG_WRAP);
  section(body, "BATTERY");
  row(body, 21, "Empty at"); row(body, 22, "Full at"); row(body, 23, "Calibrate full");
  section(body, "RADIO RECEIVE");
  row(body, 24, "Receive gain"); row(body, 25, "Front-end amplifier");
  section(body, "BUTTONS AND KEYBOARDS");
  row(body, 26, "IO button double tap"); row(body, 27, "CardKB keyboard");
  lv_obj_t* bk = label(body, &ms_font_11, C_MUTED, LV_SYMBOL_KEYBOARD "  Bluetooth keyboard: not supported with the phone link");
  lv_obj_set_width(bk, SW - 12); lv_label_set_long_mode(bk, LV_LABEL_LONG_WRAP);
  section(body, "MESHSONAR");
  row(body, 17, "MeshSonar account");
  section(body, "SYSTEM");
  row(body, 15, "Restart the radio");
  st_about = label(body, &ms_font_11, C_MUTED, "");
  lv_obj_set_width(st_about, SW - 12); lv_label_set_long_mode(st_about, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_pad_top(st_about, 6, 0);
}

void refresh_settings() {
  static const char* WHO[3] = { "No one", "Allowed contacts", "Everyone" };
  NodePrefs* p = T->prefs();
  int ti = 0; for (int k = 0; k < 6; k++) if (TIMEOUTS[k] == screen_timeout_ms) ti = k;
  lv_label_set_text_fmt(st_val[0], "%d %%", D->getBrightness() * 100 / 255);
  lv_label_set_text(st_val[1], TIMEOUT_NAMES[ti]);
  lv_label_set_text(st_val[2], rotationLocked() ? "Locked" : "Auto");
  lv_label_set_text(st_val[3], TZ_NAMES[tz_idx]);
  lv_label_set_text(st_val[4], lock_set ? "On" : "Off");
  lv_label_set_text(st_val[5], T->bleOn() ? (T->appConnected() ? "On · connected" : "On") : "Off");
  lv_label_set_text_fmt(st_val[6], "%06u%s", (unsigned)the_mesh.getBLEPin(), p->ble_pin ? "" : " (default)");
  lv_label_set_text(st_val[7], p->advert_loc_policy ? "Shared" : "Hidden");
  lv_label_set_text(st_val[8], p->manual_add_contacts ? "Ask me" : "Automatically");
  lv_label_set_text(st_val[9], WHO[p->telemetry_mode_base % 3]);
  lv_label_set_text(st_val[10], WHO[p->telemetry_mode_loc % 3]);
  lv_label_set_text(st_val[11], WHO[p->telemetry_mode_env % 3]);
  lv_label_set_text(st_val[12], p->multi_acks ? "On" : "Off");
  lv_label_set_text(st_val[13], channel_banners ? "On" : "Off");
  lv_label_set_text(st_val[15], LV_SYMBOL_RIGHT);
  lv_label_set_text(st_val[16], LV_SYMBOL_RIGHT);
  lv_label_set_text(st_val[17], LV_SYMBOL_RIGHT);
  lv_label_set_text(st_val[18], font_large ? "Large" : "Normal");
  lv_label_set_text(st_val[19], screensaver_on ? "Dim clock" : "Turns off");
  if (clock_set()) {
    char c[8]; fmt_clock(c, sizeof(c), rtc_clock.getCurrentTime());
    lv_label_set_text_fmt(st_val[20], "%s · %s", c, clock_source());
    lv_obj_set_style_text_color(st_val[20], C(C_ACCENT), 0);
  } else {
    lv_label_set_text(st_val[20], LV_SYMBOL_WARNING " Not set");
    lv_obj_set_style_text_color(st_val[20], C(C_DANGER), 0);
  }
  lv_label_set_text_fmt(st_val[21], "%.2f V", batt_empty_mv / 1000.0f);
  lv_label_set_text_fmt(st_val[22], "%.2f V", batt_full_mv / 1000.0f);
  { int mv = T->board()->getBattMilliVolts(); lv_label_set_text_fmt(st_val[23], "%.2f V · %d %%", mv / 1000.0f, batt_percent(mv)); }
  lv_label_set_text(st_val[24], p->rx_boosted_gain ? "Boosted" : "Power saving");
  lv_label_set_text(st_val[25], fem_adjustable() ? (fem_on() ? "On" : "Off") : "Fixed");
  static const char* DBL[3] = { "Nothing", "Screen off", "Send advert" };
  lv_label_set_text(st_val[26], DBL[btn_double_action % 3]);
  lv_label_set_text(st_val[27], MSKbd::present() ? "Connected" : "Not found");
  lv_label_set_text(st_val[28], MSTouch::sensitivityName(touch()->sensitivity()));
  char key[20]; hex6(the_mesh.self_id.pub_key, key);
  lv_label_set_text_fmt(st_about, "MeshSonar firmware %s · built on MeshCore %s (MIT licence)\nNode key %s...\n%s",
                        MS_FW_VERSION, FIRMWARE_VERSION, key,
#ifdef MS_MODEL_NAME
                        MS_MODEL_NAME
#else
                        "Heltec V4 + Expansion Kit (touch)"
#endif
                        );
}

// ------------------------------------------------------------------ GPS
static lv_obj_t* gp_info;
static void gp_back(lv_event_t* e) { (void)e; showPage(P_TOOLS); }
static void gp_toggle(lv_event_t* e) { (void)e; T->prefs()->gps_enabled = !T->prefs()->gps_enabled; the_mesh.applyGpsPrefs(); the_mesh.savePrefs(); refresh_page(P_GPS, false); }
static void gp_share(lv_event_t* e) { (void)e; st_cb(e); }

void build_gps() {
  lv_obj_t* p = pages[P_GPS] = make_page(true);
  header(p, "GPS", gp_back, nullptr, nullptr, nullptr);
  lv_obj_t* body = scroll_list(p, SW, FH() - 34);
  lv_obj_set_pos(body, 0, 34);
  lv_obj_set_style_pad_all(body, 6, 0);
  lv_obj_set_style_pad_row(body, 6, 0);
  gp_info = label(body, &ms_font_13, C_TEXT, "");
  lv_obj_set_width(gp_info, SW - 12); lv_label_set_long_mode(gp_info, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_bg_color(gp_info, C(C_SURF), 0); lv_obj_set_style_bg_opa(gp_info, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(gp_info, 8, 0); lv_obj_set_style_pad_all(gp_info, 8, 0);
  button(body, SW - 12, 36, C_SURF_HI, C_TEXT, LV_SYMBOL_GPS "  Turn GPS on or off", gp_toggle, nullptr);
  lv_obj_t* sb = button(body, SW - 12, 36, C_SURF_HI, C_TEXT, LV_SYMBOL_EYE_OPEN "  Show or hide my position in adverts", gp_share, (void*)7);
  (void)sb;
}

void refresh_gps() {
  NodePrefs* np = T->prefs();
  LocationProvider* lp = T->sensors() ? T->sensors()->getLocationProvider() : nullptr;
  char buf[400]; int o = 0;
  o += snprintf(buf + o, sizeof(buf) - o, "GPS: %s", np->gps_enabled ? "on" : "off");
  if (!lp) o += snprintf(buf + o, sizeof(buf) - o, "\nNo GPS receiver found on this board.");
  else if (np->gps_enabled) {
    bool fix = lp->isValid();
    o += snprintf(buf + o, sizeof(buf) - o, "\nFix: %s · satellites %ld", fix ? "yes" : "searching", lp->satellitesCount());
    if (fix) o += snprintf(buf + o, sizeof(buf) - o, "\nPosition %.6f, %.6f\nAltitude %ld m", lp->getLatitude() / 1e6, lp->getLongitude() / 1e6, lp->getAltitude() / 1000);
  }
  double la = T->sensors() ? T->sensors()->node_lat : 0, lo = T->sensors() ? T->sensors()->node_lon : 0;
  if (la != 0 || lo != 0) o += snprintf(buf + o, sizeof(buf) - o, "\nAdvert position %.5f, %.5f", la, lo);
  else o += snprintf(buf + o, sizeof(buf) - o, "\nNo advert position yet");
  o += snprintf(buf + o, sizeof(buf) - o, "\nPosition in adverts: %s", np->advert_loc_policy ? "shared" : "hidden");
  lv_label_set_text(gp_info, buf);
}

// ------------------------------------------------------------------ own sensors
static lv_obj_t* sn_info;
static void sn_back(lv_event_t* e) { (void)e; showPage(P_TOOLS); }
void build_sensors() {
  lv_obj_t* p = pages[P_SENSORS] = make_page(true);
  header(p, "Sensors", sn_back, nullptr, nullptr, nullptr);
  lv_obj_t* body = scroll_list(p, SW, FH() - 34);
  lv_obj_set_pos(body, 0, 34);
  lv_obj_set_style_pad_all(body, 6, 0);
  sn_info = label(body, &ms_font_13, C_TEXT, "");
  lv_obj_set_width(sn_info, SW - 12); lv_label_set_long_mode(sn_info, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_bg_color(sn_info, C(C_SURF), 0); lv_obj_set_style_bg_opa(sn_info, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(sn_info, 8, 0); lv_obj_set_style_pad_all(sn_info, 8, 0);
}

void refresh_sensors() {
  char buf[600]; int o = 0;
  o += snprintf(buf + o, sizeof(buf) - o, "Battery %.2f V", T->board()->getBattMilliVolts() / 1000.0f);
  CayenneLPP lpp(160);
  int found = 0;
  if (T->sensors() && T->sensors()->querySensors(0xFF, lpp)) {
    LPPReader rd(lpp.getBuffer(), lpp.getSize());
    uint8_t ch, type;
    while (rd.readHeader(ch, type) && o < (int)sizeof(buf) - 70) {
      float v = 0;
      found++;
      switch (type) {
        case LPP_VOLTAGE: rd.readVoltage(v); o += snprintf(buf + o, sizeof(buf) - o, "\n[%u] Voltage %.2f V", ch, v); break;
        case LPP_CURRENT: rd.readCurrent(v); o += snprintf(buf + o, sizeof(buf) - o, "\n[%u] Current %.3f A", ch, v); break;
        case LPP_POWER: rd.readPower(v); o += snprintf(buf + o, sizeof(buf) - o, "\n[%u] Power %.2f W", ch, v); break;
        case LPP_TEMPERATURE: rd.readTemperature(v); o += snprintf(buf + o, sizeof(buf) - o, "\n[%u] Temperature %.1f C (%.1f F)", ch, v, v * 9 / 5 + 32); break;
        case LPP_RELATIVE_HUMIDITY: rd.readRelativeHumidity(v); o += snprintf(buf + o, sizeof(buf) - o, "\n[%u] Humidity %.0f %%", ch, v); break;
        case LPP_BAROMETRIC_PRESSURE: rd.readPressure(v); o += snprintf(buf + o, sizeof(buf) - o, "\n[%u] Pressure %.1f hPa", ch, v); break;
        case LPP_ALTITUDE: rd.readAltitude(v); o += snprintf(buf + o, sizeof(buf) - o, "\n[%u] Altitude %.0f m", ch, v); break;
        case LPP_GPS: { float la, lo, al; rd.readGPS(la, lo, al);
          if (la == 0 && lo == 0) o += snprintf(buf + o, sizeof(buf) - o, "\n[%u] Position: no GPS fix yet", ch);
          else o += snprintf(buf + o, sizeof(buf) - o, "\n[%u] Position %.5f, %.5f · altitude %.0f m", ch, la, lo, al);
          break; }
        default: rd.skipData(type); o += snprintf(buf + o, sizeof(buf) - o, "\n[%u] Type %u", ch, type); break;
      }
    }
  }
  if (!found) o += snprintf(buf + o, sizeof(buf) - o, "\nNo other sensors found.");
  o += snprintf(buf + o, sizeof(buf) - o, "\n\nOthers can request these readings as telemetry; Settings sets who may.");
  lv_label_set_text(sn_info, buf);
}

// ------------------------------------------------------------------ terminal (this radio's own CLI)
static lv_obj_t *tm_list;
static int tm_shown = -1;
static void tm_back(lv_event_t* e) { (void)e; showPage(P_TOOLS); }
static void tm_done(const char* t) { if (*t) { MSCmd::localCli(t); tm_shown = -1; } }
static void tm_type(lv_event_t* e) { (void)e; promptText("Command for this radio", "", tm_done); }
static void tm_chip(lv_event_t* e) { MSCmd::localCli((const char*) lv_event_get_user_data(e)); tm_shown = -1; }

void build_terminal() {
  lv_obj_t* p = pages[P_TERMINAL] = make_page(true);
  header(p, "Terminal", tm_back, nullptr, nullptr, nullptr);
  tm_list = scroll_list(p, SW, FH() - 34 - 80);
  lv_obj_set_pos(tm_list, 0, 34);
  lv_obj_set_style_pad_all(tm_list, 6, 0);
  lv_obj_set_style_pad_row(tm_list, 2, 0);
  lv_obj_t* bar = box(p, SW, 80, C_SURF);
  lv_obj_set_pos(bar, 0, FH() - 80);
  lv_obj_remove_flag(bar, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_t* chips = box(bar, SW - 8, 34, NONE);
  lv_obj_set_pos(chips, 4, 4);
  flex(chips, LV_FLEX_FLOW_ROW, 4, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
  lv_obj_add_flag(chips, LV_OBJ_FLAG_SCROLLABLE); lv_obj_set_scroll_dir(chips, LV_DIR_HOR);
  static const char* CMDS[5] = { "ver", "board", "get name", "get tz.offset", "get wifi.status" };
  for (int i = 0; i < 5; i++) {
    lv_obj_t* b = button(chips, LV_SIZE_CONTENT, 30, C_SURF_HI, C_ACCENT, CMDS[i], tm_chip, (void*)CMDS[i]);
    lv_obj_set_style_pad_hor(b, 10, 0);
  }
  button(bar, SW - 12, 36, C_ACCENT, C_ON_ACCENT, LV_SYMBOL_KEYBOARD "  Type a command", tm_type, nullptr);
  lv_obj_set_pos(lv_obj_get_child(bar, 1), 6, 40);
}

void refresh_terminal() {
  int n = MSCmd::cliLines();
  if (n == tm_shown && n) return;
  tm_shown = n;
  lv_obj_clean(tm_list);
  if (!n) {
    lv_obj_t* l = label(tm_list, &ms_font_13, C_MUTED, "This radio's own command line. Tap a command or type one; replies show here.");
    lv_obj_set_width(l, SW - 12); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    return;
  }
  for (int i = 0; i < n; i++) {
    const char* s = MSCmd::cliLine(i);
    lv_obj_t* l = label(tm_list, &ms_font_13, s[0] == '$' ? C_ACCENT : C_TEXT, s);
    lv_obj_set_width(l, SW - 12); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
  }
  lv_obj_update_layout(tm_list);
  lv_obj_scroll_to_y(tm_list, LV_COORD_MAX, LV_ANIM_OFF);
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
