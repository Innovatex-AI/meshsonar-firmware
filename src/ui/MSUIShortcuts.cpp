// MeshSonar Firmware (GPL-3.0). Shortcuts: a modifier and a letter. T-Deck: Alt + letter; Alt alone shows the tabs on a map, Alt held
// shows the list. ThinkNode M9: Ctrl shows the list, the next letter runs it, Ctrl twice opens the Quick panel. Every letter can be given
// another action in Settings > Shortcuts (NVS msui/alt).
#include "MSKit.h"
#include "MSCmd.h"
#include "MSDrive.h"
#include "MSWifi.h"
#include "MSUIFocus.h"
#include "MSKeyboard.h"
#include <Preferences.h>

namespace MSUI {
#ifdef MS_KEY_NAV
static const uint8_t PL_AUTO_FIRST = 3;   // 5 min after the screen went off
#else
static const uint8_t PL_AUTO_FIRST = 0;   // no keyboard: a touch wakes the screen until its owner asks for the lock
#endif
uint8_t pl_wake = 0, pl_auto = PL_AUTO_FIRST; bool pl_light = false;   // pocket lock: key that opens, when it locks by itself, a message lights the clock
enum Act : uint8_t { A_NONE, A_CHATS, A_CONTACTS, A_MAP, A_DRIVE, A_ANALYZE, A_TOOLS, A_SETTINGS, A_LOCK, A_NEW, A_UNREAD, A_FIND, A_RUN, A_ADVERT, A_QUIET, A_QUICK, A_ME,
  A_GPS, A_SHOT, A_LAYERS, A_WIFI, A_HELP, A_IN, A_OUT, A_FULL, A_LIGHT, A_HOME, A_SOS, A_COUNT };
static const char* const AN[A_COUNT] = { "Nothing", "Chats", "Contacts", "Map", "Drive", "Analyze", "Tools", "Settings", "Pocket lock", "Message", "Next unread", "Find", "Start drive",
  "Send advert", "Quiet hours", "Quick panel", "My position", "GPS", "Screenshot", "Map layers", "Wi-Fi", "This list", "Zoom in", "Zoom out", "Full-screen map", "Key light", "Clock", "SOS page" };
//                                    a          b        c        d        e       f       g      h       i     j     k       l       m      n      o         p           q
static const uint8_t DEF[26] = { A_ANALYZE, A_LIGHT, A_CHATS, A_DRIVE, A_NONE, A_FIND, A_GPS, A_HELP, A_IN, A_ME, A_HOME, A_LOCK, A_MAP, A_NEW, A_LAYERS, A_CONTACTS, A_QUIET,
//   r      s           t        u         v         w       x        y       z
  A_RUN, A_SETTINGS, A_TOOLS, A_UNREAD, A_ADVERT, A_WIFI, A_QUICK, A_SHOT, A_NONE };
static uint8_t keys[26]; static bool loaded = false;
static uint8_t light = 0;
static void load() {
  if (loaded) return; loaded = true; memcpy(keys, DEF, 26);
  Preferences p; if (!p.begin("msui", true)) return;
  if (p.getBytesLength("alt") == 26) p.getBytes("alt", keys, 26);
  for (auto& k : keys) if (k >= A_COUNT) k = A_NONE;
  p.end();
}
void pl_load() {
  Preferences p; if (p.begin("msui", true)) { pl_wake = p.getUChar("plwake", 0); pl_auto = p.getUChar("plauto", PL_AUTO_FIRST); pl_light = p.getBool("pllight", false); light = p.getUChar("kblight", 0); p.end(); }
  MSKbd::light(light);
}
void pl_save() { Preferences p; if (p.begin("msui", false)) { p.putUChar("plwake", pl_wake); p.putUChar("plauto", pl_auto); p.putBool("pllight", pl_light); p.putUChar("kblight", light); p.end(); } }
uint8_t key_light() { return light; }
void key_light_set(uint8_t v) { light = v; MSKbd::light(v); pl_save(); }
__attribute__((weak)) void chats_next_unread() { showPage(P_CHATS); }
__attribute__((weak)) void contacts_find() { showPage(P_NODES); }
__attribute__((weak)) void drive_start_stop() { showPage(P_DRIVE); }
__attribute__((weak)) void quiet_toggle() { showPage(P_NOTIFY); }
__attribute__((weak)) void screenshot_card() { toast("Screenshot", "Needs a card", -1); }

#ifdef MS_SHORTCUTS
static void run(uint8_t a) {
  auto go = [](Page p) { quick_close(); kit_sheet_close(); nav_root(p); showPage(p); };
  switch (a) {
    case A_CHATS: go(P_CHATS); break;      case A_CONTACTS: go(P_NODES); break;  case A_MAP: go(P_MAP); break;
    case A_DRIVE: go(P_DRIVE); break;      case A_ANALYZE: go(P_ANALYZE); break; case A_TOOLS: go(P_TOOLS); break;
    case A_SETTINGS: go(P_SETTINGS); break; case A_LOCK: pocket_lock(); break;   case A_NEW: showPage(P_NEWCHAT); break;
    case A_UNREAD: chats_next_unread(); break; case A_FIND: contacts_find(); break; case A_RUN: drive_start_stop(); break;
    case A_ADVERT: MSCmd::advert(false); toast("Advert", "Sent to radios in direct range", -1); break;
    case A_QUIET: quiet_toggle(); break;   case A_QUICK: if (quick_is_open()) quick_close(); else quick_open(); break;
    case A_ME: if (!map_page(cur_page)) go(P_MAP); map_follow_me(); break;
    case A_GPS: showPage(P_GPS); break;    case A_SHOT: screenshot_card(); break;
    case A_LAYERS: if (!map_page(cur_page)) go(P_MAP); map_opts_open(); break;
    case A_WIFI: showPage(P_WIFI); break;  case A_HELP: shortcuts_help(); break;
    case A_IN: if (map_page(cur_page)) map_key('+'); break;  case A_OUT: if (map_page(cur_page)) map_key('-'); break;
    case A_FULL: if (map_page(cur_page)) status_hide(!status_hidden()); break;
    case A_LIGHT: key_light_set(light ? 0 : 160); break;
    case A_HOME: showPage(P_HOME); break;  case A_SOS: showPage(P_HOME); break;
    default: break;
  }
}
bool shortcut(char c) {
  load(); if (c < 'a' || c > 'z') return false;
  uint8_t a = keys[c - 'a'];
  if (c == 'f' && map_page(cur_page)) a = A_FULL;   // on a map F is the full screen
  if (!a) return false;
  run(a); return true;
}
static lv_obj_t* sheet = nullptr;
bool ctrl_list() { return sheet && kit_sheet_is_open(); }
void shortcuts_help() {
  load();
  lv_obj_t* l = sheet = kit_sheet_open(MS_MOD_TITLE, MSKbd::rawKeys() ? "Change them in Settings > Shortcuts" : "This keyboard: only Alt + C, to lock", 190, [] { sheet = nullptr; });
  lv_obj_t* g = box(l, kit_sheet_w(), LV_SIZE_CONTENT, NONE); flex(g, LV_FLEX_FLOW_ROW_WRAP, 3, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
  int w = (kit_sheet_w() - 6) / 3;
  for (int i = 0; i < 26; i++) {
    if (!keys[i]) continue;
    lv_obj_t* r = box(g, w, 20, NONE);
    lv_obj_t* k = box(r, 17, 17, C_SURF_HST, 4); lv_obj_align(k, LV_ALIGN_LEFT_MID, 0, 0);
    char t[2] = { (char)('A' + i), 0 }; lv_obj_t* kl = label(k, &ms_font_11, C_ACCENT, t); lv_obj_center(kl);
    lv_obj_t* n = label(r, &ms_font_11, C_TEXT, AN[keys[i]]); lv_obj_set_size(n, w - 22, lv_font_get_line_height(&ms_font_11)); lv_label_set_long_mode(n, LV_LABEL_LONG_DOT); lv_obj_align(n, LV_ALIGN_LEFT_MID, 21, 0);
  }
}

// ------------------------------------------------------------------ Settings > Shortcuts
static lv_obj_t* list = nullptr; static int pick_k = 0;
static void fill() {
  load(); if (!list) return;
  int y = lv_obj_get_scroll_y(list); lv_obj_clean(list);
  kit_row(list, LV_SYMBOL_KEYBOARD, C_MUTED, "Keyboard", MSKbd::kind(), nullptr, nullptr);
  for (int i = 0; i < 26; i++) {
    char t[2] = { (char)('A' + i), 0 };
    kit_row(list, t, keys[i] ? C_ACCENT : C_MUTED, AN[keys[i]], nullptr, nullptr, [](lv_event_t* e) {
      pick_k = (int)(intptr_t)lv_event_get_user_data(e); char t[24]; snprintf(t, sizeof(t), MS_MOD_PLUS "%c", 'A' + pick_k);
      pickList(t, AN, A_COUNT, keys[pick_k], [](int a) { if (a < 0) return; keys[pick_k] = a; Preferences p; if (p.begin("msui", false)) { p.putBytes("alt", keys, 26); p.end(); } fill(); });
    }, (void*)(intptr_t)i);
  }
  kit_row(list, LV_SYMBOL_REFRESH, C_MUTED, "Back to the first set", nullptr, nullptr, [](lv_event_t*) { memcpy(keys, DEF, 26); Preferences p; if (p.begin("msui", false)) { p.remove("alt"); p.end(); } fill(); });
  lv_obj_update_layout(list); lv_obj_scroll_to_y(list, y, LV_ANIM_OFF);
}
void build_keys() {
  lv_obj_t* p = pages[P_KEYS] = make_page(false);
  kit_bar(p, SW, "Shortcuts", true);
  list = scroll_list(p, SW, CH() - 30); lv_obj_set_pos(list, 0, 30);
}
void keys_release() { if (cur_page != P_KEYS && list) lv_obj_clean(list); }
void refresh_keys() { if (list && !lv_obj_get_child_count(list)) fill(); }
#else   // no keyboard of its own: no letters to press
void build_keys() { }
void refresh_keys() { }
void keys_release() { }
void shortcuts_help() { }
bool shortcut(char) { return false; }
#endif
}
