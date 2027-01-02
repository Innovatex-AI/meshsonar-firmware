// MeshSonar Firmware (GPL-3.0). T-Deck: Settings > Look. Everything here changes the shared parts (MSKit), so one choice shows on
// every page; the sample at the top and the page itself are drawn with them.
#include "MSKit.h"
#include "MSThemePal.h"

namespace MSUI {
static lv_obj_t* list = nullptr; static int keep_y = 0;
static const char* const TABS[7] = { "Chats", "Contacts", "Map", "Drive", "Analyze", "Tools", "Settings" };
enum { K_THEME, K_ACC, K_TEXT, K_ROW, K_BUB, K_MINE, K_DENSE, K_NAMES, K_SIDE, K_FIRST, K_ORDER, K_AWAY, K_PCT, K_RESET };
static void apply() { look_save(); keep_y = list ? lv_obj_get_scroll_y(list) : 0; theme_apply(theme_id); request_rebuild(); }
static int mv = -1;
static void order_pick() {
  static char t[7][24]; static const char* r[7];
  for (int i = 0; i < 7; i++) { snprintf(t[i], sizeof(t[i]), "%d  %s", i + 1, TABS[look_.order[i]]); r[i] = t[i]; }
  pickList("Which tab moves?", r, 7, -1, [](int i) {
    if (i < 0) return; mv = i;
    static const char* const P[7] = { "1, at the top", "2", "3", "4", "5", "6", "7, at the bottom" };
    pickList(TABS[look_.order[i]], P, 7, i, [](int to) {
      if (to < 0 || mv < 0) return;
      uint8_t v = look_.order[mv]; if (to > mv) memmove(look_.order + mv, look_.order + mv + 1, to - mv); else memmove(look_.order + to + 1, look_.order + to, mv - to);
      look_.order[to] = v; apply();
    });
  });
}
static void cb(lv_event_t* e) {
  switch ((int)(intptr_t)lv_event_get_user_data(e)) {
    case K_THEME: { static const char* N[MSTheme::COUNT]; for (int i = 0; i < MSTheme::COUNT; i++) N[i] = theme_name(i); pickList("Theme", N, MSTheme::COUNT, theme_id, [](int i) { if (i >= 0) { keep_y = 0; theme_set(i); } }); break; }
    case K_TEXT: { static const char* const N[2] = { "Normal", "Large" }; pickList("Text size", N, 2, font_large, [](int i) { if (i >= 0) { font_large = i; settings_save_now(); fonts_apply(font_large); apply(); } }); break; }
    case K_ROW: { static const char* const N[3] = { "Compact: one line", "Normal", "Large" }; pickList("Row height", N, 3, look_.row, [](int i) { if (i >= 0) { look_.row = i; apply(); } }); break; }
    case K_BUB: { static const char* const N[3] = { "Round", "Square", "Plain, a line at the side" }; pickList("Message shape", N, 3, look_.bubble, [](int i) { if (i >= 0) { look_.bubble = i; apply(); } }); break; }
    case K_MINE: { static const char* const N[4] = { "Accent", "Gray", "Green", "Blue" }; pickList("My messages", N, 4, look_.mine, [](int i) { if (i >= 0) { look_.mine = i; apply(); } }); break; }
    case K_DENSE: look_.dense = !look_.dense; apply(); break;
    case K_NAMES: look_.rail_names = !look_.rail_names; apply(); break;
    case K_SIDE: look_.rail_right = !look_.rail_right; apply(); break;
    case K_FIRST: pickList("First tab after start", TABS, 7, look_.first_tab, [](int i) { if (i >= 0) { look_.first_tab = i; look_save(); refresh_look(); } }); break;
    case K_ORDER: order_pick(); break;
    case K_AWAY: { static const char* const N[4] = { "Stay", "After 2 seconds", "After 4 seconds", "After 10 seconds" }; static const uint8_t V[4] = { 0, 2, 4, 10 }; int c = 0; for (int i = 0; i < 4; i++) if (V[i] == look_.map_rail_s) c = i;
      pickList("Tabs on a map", N, 4, c, [](int i) { if (i >= 0) { look_.map_rail_s = V[i]; apply(); } }); break; }
    case K_PCT: look_.sb_hide ^= 1; apply(); break;
    case K_RESET: askYesNo("Back to the first look?", "Colors, rows, messages and tabs go back to how they came.", "Reset", "Keep", [](bool y, void*) { if (y) { Look l = { 1, 1, 0, 0, 0, 0, 1, 0, 0, { 0, 1, 2, 3, 4, 5, 6 }, 0, 4, { 0 } }; look_ = l; keep_y = 0; theme_set(0); look_save(); } }, nullptr); break;
  }
}
static void fill() {
  lv_obj_clean(list);
  // a sample: two messages and the accent, in the look as it is now
  lv_obj_t* s = box(list, SW, 62, NONE);
  auto bub = [&](bool mine, const char* t, int y) { int w = lv_text_get_width(t, strlen(t), &ms_font_13, 0) + 20; lv_obj_t* b = box(s, w, 24, C_SURF_HI, KIT_R); kit_bubble(b, mine); lv_obj_t* l = label(b, &ms_font_13, kit_bubble_text(mine), t); lv_obj_center(l); lv_obj_set_pos(b, mine ? SW - w - 8 : 8, y); };
  bub(false, "Anyone on the ridge?", 5); bub(true, "Loud and clear", 33);
  kit_caption(list, "Colors");
  auto R = [](int id, const char* t, const char* v) { kit_row(list, nullptr, NONE, t, nullptr, v, cb, (void*)(intptr_t)id); };
  R(K_THEME, "Theme", theme_name(theme_id));
  lv_obj_t* a = box(list, SW, 38, NONE);   // accent colors, side by side
  for (int i = 0; i < LOOK_ACCENT_N; i++) {
    lv_obj_t* d = box(a, 26, 26, look_accent(i), 13); lv_obj_set_pos(d, 10 + i * 37, 6); pressable(d);
    if (i == look_.accent) { lv_obj_set_style_border_width(d, 3, 0); lv_obj_set_style_border_color(d, C(C_TEXT), 0); }
    if (!i) { lv_obj_t* l = label(d, &ms_font_11, 0x000000, "T"); lv_obj_center(l); }
    lv_obj_add_event_cb(d, [](lv_event_t* e) { look_.accent = (uint8_t)(intptr_t)lv_event_get_user_data(e); apply(); }, LV_EVENT_CLICKED, (void*)(intptr_t)i);
  }
  kit_caption(list, "Text and rows");
  R(K_TEXT, "Text size", font_large ? "Large" : "Normal");
  R(K_ROW, "Row height", look_.row == 0 ? "Compact" : look_.row == 1 ? "Normal" : "Large");
  kit_caption(list, "Messages");
  R(K_BUB, "Shape", look_.bubble == 0 ? "Round" : look_.bubble == 1 ? "Square" : "Plain");
  R(K_MINE, "My messages", look_.mine == 0 ? "Accent" : look_.mine == 1 ? "Gray" : look_.mine == 2 ? "Green" : "Blue");
  kit_switch_row(list, nullptr, "Closer together", nullptr, look_.dense, cb, (void*)K_DENSE);
  kit_caption(list, "Tabs");
  kit_switch_row(list, nullptr, "Names under the icons", nullptr, look_.rail_names, cb, (void*)K_NAMES);
  kit_switch_row(list, nullptr, "On the right side", nullptr, look_.rail_right, cb, (void*)K_SIDE);
  R(K_ORDER, "Order", TABS[look_.order[0]]);
  R(K_FIRST, "First after start", TABS[look_.first_tab]);
  char b[24]; if (look_.map_rail_s) snprintf(b, sizeof(b), "Away after %u s", look_.map_rail_s); else strcpy(b, "Stay");
  R(K_AWAY, "On a map", b);
  kit_caption(list, "Status bar");
  kit_switch_row(list, nullptr, "Battery percent", nullptr, !(look_.sb_hide & 1), cb, (void*)K_PCT);
  R(K_RESET, "Back to the first look", nullptr);
  lv_obj_update_layout(list); lv_obj_scroll_to_y(list, LV_MIN(keep_y, (int)lv_obj_get_scroll_bottom(list)), LV_ANIM_OFF);
}
void build_look() {
  lv_obj_t* p = pages[P_LOOK] = make_page(false);
  kit_bar(p, SW, "Look", true);
  list = scroll_list(p, SW, CH() - 30); lv_obj_set_pos(list, 0, 30);
}
void look_release() { if (cur_page != P_LOOK && list && lv_obj_get_child_count(list)) { keep_y = lv_obj_get_scroll_y(list); lv_obj_clean(list); } }
void refresh_look() { static uint32_t sig = 1; uint32_t s = theme_id * 7 + look_.first_tab * 31 + 2; if (lv_obj_get_child_count(list) && s == sig) return; if (lv_obj_get_child_count(list)) keep_y = lv_obj_get_scroll_y(list); sig = s; fill(); }
}
