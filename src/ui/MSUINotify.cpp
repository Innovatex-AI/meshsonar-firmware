// Notifications: buzzer patterns per event, screen flash, quiet hours, low battery warning, and the
// "Sounds and quiet hours" page (P_NOTIFY, from Settings). Settings live in NVS "msntf".
// Hardware: the Expansion Kit's buzzer is an optional plug-in module on GPIO6 (see src/board/MSBuzzer.h). It cannot be
// detected electrically, so "Buzzer: fitted / not fitted" is a setting; without one, events flash the screen instead.
// Per-chat mute (Settings, the bell in a chat) is checked by the caller: muted chats make no sound and no flash.
#include "MSUIPriv.h"
#include "MSKit.h"
#include "MSBuzzer.h"
#include <Preferences.h>
#include <time.h>

namespace MSUI {

typedef MSBuzzer::Step St;
static const St P_DM[] = { { 1760, 80 }, { 0, 60 }, { 2349, 140 } };
static const St P_CH[] = { { 1568, 70 } };
static const St P_MEN[] = { { 2093, 70 }, { 0, 50 }, { 2093, 70 }, { 0, 50 }, { 2637, 160 } };
static const St P_ACK[] = { { 2637, 40 } };
static const St P_FAIL[] = { { 784, 180 }, { 0, 60 }, { 523, 280 } };
static const St P_LOW[] = { { 1000, 150 }, { 0, 150 }, { 1000, 150 }, { 0, 150 }, { 1000, 150 } };
static const St* const PATS[NE_COUNT] = { P_DM, P_CH, P_MEN, P_ACK, P_FAIL, P_LOW };
static const uint8_t PAT_N[NE_COUNT] = { 3, 1, 5, 1, 3, 5 };
static const uint8_t FLASHES[NE_COUNT] = { 2, 1, 3, 1, 2, 3 };
static uint32_t flash_color(int ev) {   // read when the flash starts, so it follows the theme
  const uint32_t c[NE_COUNT] = { C_ACCENT, C_ACCENT, C_BEACON, C_ACCENT, C_DANGER, C_BEACON };
  return c[ev];
}
static const char* const EV_NAMES[NE_COUNT] = { "Direct messages", "Channel messages", "Mentions of me", "Delivered", "Not delivered", "Low battery" };

// settings
static bool buzz_fitted = true;          // Heltec: the touch kit's buzzer is on by default once it is installed
static uint8_t volume = 2;               // 1..3
static bool flash_on = true;
static uint8_t ev_mask = 0x3D;           // all but channel messages (mentions still sound)
static bool quiet_on = false;
static uint16_t quiet_start = 22 * 60, quiet_end = 7 * 60;   // minutes after local midnight

static void save() {
  Preferences p;
  if (!p.begin("msntf", false)) return;
  p.putBool("buz", buzz_fitted); p.putUChar("vol", volume); p.putBool("fl", flash_on); p.putUChar("ev", ev_mask);
  p.putBool("qon", quiet_on); p.putUShort("qs", quiet_start); p.putUShort("qe", quiet_end);
  p.end();
}

void notify_load() {
  Preferences p;
  if (p.begin("msntf", true)) {
    buzz_fitted = p.getBool("buz", true); volume = p.getUChar("vol", 2); flash_on = p.getBool("fl", true);
    ev_mask = p.getUChar("ev", 0x3D); quiet_on = p.getBool("qon", false);
    quiet_start = p.getUShort("qs", 22 * 60) % 1440; quiet_end = p.getUShort("qe", 7 * 60) % 1440;
    p.end();
  }
  if (volume < 1 || volume > 3) volume = 2;
  MSBuzzer::begin();
}

const char* notify_event_name(int ev) { return ev >= 0 && ev < NE_COUNT ? EV_NAMES[ev] : "?"; }

#ifdef MS_I2S_SPEAKER
  #define NT_SOURCE "Speaker"
  #define NT_NONE "\nSpeaker off"
#else
  #define NT_SOURCE "Buzzer"
  #define NT_NONE "\nNo buzzer"
#endif
static bool buzzer_usable() { return MSBuzzer::available() && buzz_fitted; }

#ifdef MS_TDECK_UI
void quiet_toggle() {   // Alt + Q
  quiet_on = !quiet_on; save();
  char b[40]; snprintf(b, sizeof(b), "Every day, %02u:%02u to %02u:%02u", quiet_start / 60, quiet_start % 60, quiet_end / 60, quiet_end % 60);
  toast(quiet_on ? "Quiet hours on" : "Quiet hours off", quiet_on ? b : "", -1); refresh_page(P_NOTIFY, false);
}
#endif
bool notify_quiet_now() {
  if (!quiet_on || !clock_set() || quiet_start == quiet_end) return false;
  time_t t = rtc_clock.getCurrentTime(); struct tm lt; localtime_r(&t, &lt);
  int m = lt.tm_hour * 60 + lt.tm_min;
  if (quiet_start < quiet_end) return m >= quiet_start && m < quiet_end;
  return m >= quiet_start || m < quiet_end;   // over midnight
}

bool notify_is_mention(const char* text) {
  if (!text || !T || !T->prefs()->node_name[0]) return false;
  char tag[40]; snprintf(tag, sizeof(tag), "@[%s]", T->prefs()->node_name);
  return strstr(text, tag) != nullptr;
}

// ------------------------------------------------------------------ screen flash (top layer, not clickable)
static lv_obj_t* fl_obj = nullptr;
static uint8_t fl_left = 0; static uint32_t fl_next = 0; static bool fl_lit = false; static uint32_t fl_color = C_ACCENT;

static void flash_start(int ev) {
  ui_light();
  if (!fl_obj) {
    fl_obj = box(lv_layer_top(), DW, SH, C_ACCENT);
    lv_obj_add_flag(fl_obj, LV_OBJ_FLAG_HIDDEN);
  }
  fl_color = flash_color(ev);
  fl_left = FLASHES[ev]; fl_lit = false; fl_next = millis();
}

static void flash_step(uint32_t now) {
  if (!fl_obj || (!fl_left && !fl_lit) || (int32_t)(now - fl_next) < 0) return;
  if (!fl_lit) {
    lv_obj_set_size(fl_obj, SW, SH);
    lv_obj_set_style_bg_color(fl_obj, C(fl_color), 0);
    lv_obj_set_style_bg_opa(fl_obj, LV_OPA_60, 0);
    lv_obj_remove_flag(fl_obj, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(fl_obj);
    fl_lit = true; fl_left--; fl_next = now + 140;
  } else {
    lv_obj_add_flag(fl_obj, LV_OBJ_FLAG_HIDDEN);
    fl_lit = false; fl_next = now + 160;
  }
}

static void play(int ev) {
  if (buzzer_usable()) MSBuzzer::play(PATS[ev], PAT_N[ev], volume);
  if (flash_on || !buzzer_usable()) flash_start(ev);
}

void notify_event(NotifyEvent ev) {
  if (ev < 0 || ev >= NE_COUNT || !(ev_mask & (1 << ev))) return;
  if (notify_quiet_now()) return;
  play(ev);
}

void notify_test(int ev) { if (ev >= 0 && ev < NE_COUNT) play(ev); }

// ------------------------------------------------------------------ low battery (15 % and again at 5 %)
void notify_loop(uint32_t now) {
  flash_step(now);
  static uint32_t next = 30000; static uint8_t warned = 0;   // 0 none, 1 at 15 %, 2 at 5 %
  if ((int32_t)(now - next) < 0) return;
  next = now + 30000;
  int mv = T->battMv();
  if (mv < 2500) return;                     // no battery (USB only) or no reading
  int pct = batt_percent(mv);
  if (pct >= 25) { warned = 0; return; }
  uint8_t lvl = pct <= 5 ? 2 : (pct <= 15 ? 1 : 0);
  if (lvl > warned) {
    warned = lvl;
    char b[48]; snprintf(b, sizeof(b), "%d %% (%.2f V): charge the radio soon", pct, mv / 1000.0f);
    notify_event(NE_LOWBATT);
    toast("Low battery", b, -1);
  }
}

// ------------------------------------------------------------------ page
static lv_obj_t* nv[24];
static lv_obj_t* nt_note;
static void notify_back(lv_event_t* e) { (void)e; nav_back(); }

static bool parse_hhmm(const char* t, uint16_t& out) {
  int h = -1, m = 0;
  if (sscanf(t, "%d:%d", &h, &m) < 1 && sscanf(t, "%d.%d", &h, &m) < 1) return false;
  if (h < 0 || h > 23 || m < 0 || m > 59) return false;
  out = h * 60 + m; return true;
}
static void qs_done(const char* t) { if (!parse_hhmm(t, quiet_start)) { toast("Quiet hours", "Type a time like 22:00", -1); return; } save(); refresh_page(P_NOTIFY, false); }
static void qe_done(const char* t) { if (!parse_hhmm(t, quiet_end)) { toast("Quiet hours", "Type a time like 07:00", -1); return; } save(); refresh_page(P_NOTIFY, false); }

static void day_time(lv_obj_t* l, uint16_t m) {   // minutes after midnight, on the clock chosen in Settings
  unsigned h = m / 60;
  if (clock_24) lv_label_set_text_fmt(l, "%02u:%02u", h, m % 60);
  else lv_label_set_text_fmt(l, "%u:%02u %s", h % 12 ? h % 12 : 12, m % 60, h < 12 ? "AM" : "PM");
}
static void nt_cb(lv_event_t* e) {
  int id = (int)(intptr_t) lv_event_get_user_data(e);
  char b[8];
  switch (id) {
    case 0:
      if (!MSBuzzer::available()) { toast("Buzzer", "This build has no buzzer pin: events flash the screen", -1); return; }
      buzz_fitted = !buzz_fitted; break;
    case 1: volume = volume >= 3 ? 1 : volume + 1; if (buzzer_usable()) MSBuzzer::play(P_CH, 1, volume); break;
    case 2: flash_on = !flash_on; break;
    case 3: case 4: case 5: case 6: case 7: case 8: ev_mask ^= 1 << (id - 3); break;
    case 9: quiet_on = !quiet_on; break;
    case 10: snprintf(b, sizeof(b), "%02u:%02u", quiet_start / 60, quiet_start % 60); promptText("Quiet hours start, like 22:00", b, qs_done, true); return;
    case 11: snprintf(b, sizeof(b), "%02u:%02u", quiet_end / 60, quiet_end % 60); promptText("Quiet hours end, like 07:00", b, qe_done, true); return;
  }
  save();
  refresh_page(P_NOTIFY, false);
}
static void nt_test(lv_event_t* e) { notify_test((int)(intptr_t) lv_event_get_user_data(e)); }

static void nt_section(lv_obj_t* body, const char* t) {
#ifdef MS_TDECK_UI
  char c[32]; snprintf(c, sizeof(c), "%s", t); for (char* q = c + 1; *q; q++) *q = tolower(*q); kit_caption(body, c);
#else
  lv_obj_t* l = label(body, &ms_font_11, C_ACCENT, t);
  lv_obj_set_style_pad_top(l, 6, 0);
#endif
}
static void nt_row(lv_obj_t* body, int id, const char* title, int test_ev = -1) {
#ifdef MS_TDECK_UI
  lv_obj_t* r = box(body, SW, kit_row_h(), NONE);
  lv_obj_set_style_border_side(r, LV_BORDER_SIDE_BOTTOM, 0); lv_obj_set_style_border_color(r, C(C_SURF_HI), 0); lv_obj_set_style_border_width(r, 1, 0);
#else
  lv_obj_t* r = card(body, SW - 12, KEYSZ(36, 30));
#endif
  pressable(r);
  lv_obj_add_event_cb(r, nt_cb, LV_EVENT_CLICKED, (void*)(intptr_t)id);
  lv_obj_t* l = label(r, &ms_font_13, C_TEXT, title);
  int room = SW - 12 - 10 - (test_ev >= 0 ? 50 : 10) - lv_text_get_width("Off", 3, &ms_font_13, 0) - 8;
  if (lv_text_get_width(title, strlen(title), &ms_font_13, 0) > room) lv_obj_set_style_text_font(l, &ms_font_11, 0);   // Large text
  lv_obj_align(l, LV_ALIGN_LEFT_MID, 10, 0);
#ifdef MS_TDECK_UI
  lv_obj_align(l, LV_ALIGN_LEFT_MID, 8, 0); nv[id] = label(r, &ms_font_11, C_MUTED, "");
#else
  nv[id] = label(r, &ms_font_13, C_ACCENT, "");
#endif
  if (test_ev >= 0) {
    lv_obj_t* tb = button(r, KEYSZ(40, 32), KEYSZ(30, 22), C_SURF_HI, C_ACCENT, LV_SYMBOL_PLAY, nt_test, (void*)(intptr_t)test_ev);
    lv_obj_align(tb, LV_ALIGN_RIGHT_MID, -3, 0);
    lv_obj_align(nv[id], LV_ALIGN_RIGHT_MID, -50, 0);
  } else lv_obj_align(nv[id], LV_ALIGN_RIGHT_MID, -10, 0);
}

void build_notify() {
  lv_obj_t* p = pages[P_NOTIFY] = make_page(true);
  header(p, "Sounds", notify_back, nullptr, nullptr, nullptr);
  lv_obj_t* body = scroll_list(p, SW, FH() - 34);
  lv_obj_set_pos(body, 0, 34);
#ifndef MS_TDECK_UI
  lv_obj_set_style_pad_all(body, 6, 0);
  lv_obj_set_style_pad_row(body, 4, 0);
#endif
  nt_section(body, "SOUND");
  nt_row(body, 0, NT_SOURCE); nt_row(body, 1, "Volume"); nt_row(body, 2, "Flash the screen");
  nt_section(body, "SOUND FOR");
  for (int i = 0; i < NE_COUNT; i++) nt_row(body, 3 + i, EV_NAMES[i], i);
  nt_section(body, "QUIET HOURS");
  nt_row(body, 9, "Quiet hours"); nt_row(body, 10, "Start"); nt_row(body, 11, "End");
  nt_note = label(body, &ms_font_11, C_MUTED, "");
#ifdef MS_TDECK_UI
  lv_obj_set_style_pad_left(nt_note, 8, 0); lv_obj_set_style_pad_top(nt_note, 4, 0);
#endif
  lv_obj_set_width(nt_note, SW - 12); lv_label_set_long_mode(nt_note, LV_LABEL_LONG_WRAP);
}

void refresh_notify(bool lists) {
  (void)lists;
  static const char* VOL[4] = { "", "Quiet", "Medium", "Loud" };
  if (!MSBuzzer::available()) lv_label_set_text(nv[0], "Not in this build");
#ifdef MS_I2S_SPEAKER
  else lv_label_set_text(nv[0], buzz_fitted ? "On" : "Off");
#else
  else if (buzz_fitted) lv_label_set_text_fmt(nv[0], "Fitted (GPIO %d)", MSBuzzer::pin());
  else lv_label_set_text(nv[0], "Not fitted");
#endif
  lv_label_set_text(nv[1], buzzer_usable() ? VOL[volume & 3] : "-");
  lv_label_set_text(nv[2], buzzer_usable() ? (flash_on ? "On" : "Off") : "On");   // no buzzer: always on
  for (int i = 0; i < NE_COUNT; i++) lv_label_set_text(nv[3 + i], (ev_mask & (1 << i)) ? "On" : "Off");
  lv_label_set_text(nv[9], quiet_on ? "On" : "Off");
  day_time(nv[10], quiet_start);
  day_time(nv[11], quiet_end);
  const char* st = !quiet_on ? "" : (!clock_set() ? "\nThe clock is not set, so quiet hours cannot start yet." :
                                     (notify_quiet_now() ? "\nQuiet now." : "\nNot quiet now."));
  lv_label_set_text_fmt(nt_note, "Quiet hours: no sounds, flashes or screen for new messages.%s\n%s plays the sound.%s", st, LV_SYMBOL_PLAY,
                        buzzer_usable() ? "" : NT_NONE ": events flash the screen instead.");
}

}  // namespace MSUI

// ================================================================== app API accessors (src/net/MSAppApi.cpp, UI loop)
#include "MSAppHooks.h"
namespace MSUI {

void notify_get(NotifySettings& s) {
  s.buzzer_fitted = buzz_fitted; s.buzzer_built = MSBuzzer::available(); s.volume = volume; s.flash = flash_on;
  s.events = ev_mask; s.quiet_on = quiet_on; s.quiet_start = quiet_start; s.quiet_end = quiet_end;
}

bool notify_set(const NotifySettings& s) {
  if (s.volume < 1 || s.volume > 3 || s.quiet_start >= 1440 || s.quiet_end >= 1440 || (s.events & ~((1 << NE_COUNT) - 1))) return false;
  buzz_fitted = s.buzzer_fitted; volume = s.volume; flash_on = s.flash; ev_mask = s.events;
  quiet_on = s.quiet_on; quiet_start = s.quiet_start; quiet_end = s.quiet_end;
  save();
  refresh_page(P_NOTIFY, true);
  return true;
}

}  // namespace MSUI
