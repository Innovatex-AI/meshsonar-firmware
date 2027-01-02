// MeshSonar Firmware (GPL-3.0). T-Deck screens: rows, buttons, chips, bubbles and the bottom sheet (MSKit.h).
#include "MSKit.h"
#include "MSUIFocus.h"
#include "MSThemePal.h"
#include <Preferences.h>

namespace MSUI {

// ------------------------------------------------------------------ look
static const Look LOOK0 = { 1, 1, 0, 0, 0, 0, 1, 0, 0, { 0, 1, 2, 3, 4, 5, 6 }, 0, 4, { 0 } };
Look look_ = LOOK0;
static const struct { const char* name; uint32_t c, on, ct, on_ct; } ACC[LOOK_ACCENT_N] = {
  { "Theme", 0, 0, 0, 0 },
  { "Orange", 0xFF7A00, 0x1A0B00, 0x4A2400, 0xFFD0A8 },
  { "Amber", 0xF2B705, 0x1A1300, 0x473600, 0xFFE9A0 },
  { "Green", 0x3FC07A, 0x00190C, 0x0E3F26, 0xBDF2D4 },
  { "Blue", 0x5AA9F0, 0x00131F, 0x12395C, 0xCBE6FF },
  { "Red", 0xFF6464, 0x200000, 0x541A1A, 0xFFD3D3 },
  { "White", 0xE8EDF2, 0x0A0E13, 0x38424E, 0xFFFFFF },
};
const char* look_accent_name(int i) { return i >= 0 && i < LOOK_ACCENT_N ? ACC[i].name : ""; }
uint32_t look_accent(int i) { return i > 0 && i < LOOK_ACCENT_N ? ACC[i].c : MSTheme::PALS[theme_id].accent; }
void look_load() {
  Preferences p; Look l;
  if (p.begin("msui", true)) { if (p.getBytesLength("look") == sizeof(l)) { p.getBytes("look", &l, sizeof(l)); if (l.ver == 1) look_ = l; } p.end(); }
  uint8_t seen = 0; for (uint8_t o : look_.order) if (o < 7) seen |= 1 << o;
  if (seen != 0x7F) memcpy(look_.order, LOOK0.order, 7);
  if (look_.accent >= LOOK_ACCENT_N) look_.accent = 0;
  if (look_.row > 2) look_.row = 1;
  if (look_.first_tab > 6) look_.first_tab = 0;
}
void look_save() { Preferences p; if (p.begin("msui", false)) { p.putBytes("look", &look_, sizeof(look_)); p.end(); } }
void look_colors() {
  if (!look_.accent || look_.accent >= LOOK_ACCENT_N) return;
  C_ACCENT = ACC[look_.accent].c; C_ON_ACCENT = ACC[look_.accent].on; C_ACCENT_CT = ACC[look_.accent].ct; C_ON_ACCENT_CT = ACC[look_.accent].on_ct;
}

int kit_row_h() {
  static const uint8_t H[3] = { 28, 34, 42 };
  int need = lv_font_get_line_height(&ms_font_13) + lv_font_get_line_height(&ms_font_11) + 2, h = H[look_.row];
  return look_.row == 0 ? LV_MAX(h, lv_font_get_line_height(&ms_font_13) + 8) : LV_MAX(h, need);
}
static int row_fit = 0;
void kit_row_fit(int h) { row_fit = h; }
static int lh(const lv_font_t* f) { return lv_font_get_line_height(f); }
static bool is_icon(const char* s) { return s && ((uint8_t)s[0] == 0xEE || (uint8_t)s[0] == 0xEF); }
static bool in_tabler(const char* s) { if (!s || strlen(s) != 3) return false; const uint8_t* u = (const uint8_t*)s; uint32_t cp = (u[0] & 15) << 12 | (u[1] & 63) << 6 | (u[2] & 63); lv_font_glyph_dsc_t g; return lv_font_get_glyph_dsc(&ms_icons_14, &g, cp, 0) && !g.is_placeholder && g.resolved_font == &ms_icons_14; }
static const lv_font_t* icon_font(const char* s, const lv_font_t* other) { return is_icon(s) && in_tabler(s) ? &ms_icons_14 : other; }

// ------------------------------------------------------------------ buttons
void kit_btn_style(lv_obj_t* b, KStyle st) {
  uint32_t bg = st == K_MAIN ? C_ACCENT : st == K_PLAIN ? NONE : C_SURF_HI, fg = st == K_MAIN ? C_ON_ACCENT : st == K_DANGER ? C_DANGER : C_TEXT;
  if (bg == NONE) lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, 0);
  else { lv_obj_set_style_bg_color(b, C(bg), 0); lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0); }
  lv_obj_set_style_border_color(b, C(st == K_DANGER ? C_DANGER : C_OUTLINE_V), 0);
  lv_obj_set_style_border_width(b, st == K_MAIN || st == K_PLAIN ? 0 : BORDER_W, 0);
  for (uint32_t i = 0; i < lv_obj_get_child_count(b); i++) lv_obj_set_style_text_color(lv_obj_get_child(b, i), C(fg), 0);
}
lv_obj_t* kit_btn(lv_obj_t* parent, int w, const char* icon, const char* text, KStyle st, lv_event_cb_t cb, void* ud) {
  lv_obj_t* b = box(parent, w, KIT_BTN_H, C_SURF_HI, KIT_R);
  pressable(b);
  int iw = icon ? 14 + (text ? 6 : 0) : 0, tw = text ? lv_text_get_width(text, strlen(text), &ms_font_13, 0) : 0;
  if (w <= 0) { w = iw + tw + 20; lv_obj_set_width(b, w); }
  const lv_font_t* f = &ms_font_13;
  if (iw + tw > w - 8 && text) { f = &ms_font_11; tw = lv_text_get_width(text, strlen(text), f, 0); }
  if (iw + tw > w - 6 && icon && text) { icon = nullptr; iw = 0; }
  if (tw > w - 6 - iw) tw = w - 6 - iw;
  int x = (w - iw - tw) / 2;
  if (icon) { lv_obj_t* i = label(b, icon_font(icon, &ms_font_13), C_TEXT, icon); lv_obj_align(i, LV_ALIGN_LEFT_MID, x, 0); }
  if (text) { lv_obj_t* l = label(b, f, C_TEXT, text); lv_obj_set_size(l, tw + 1, lh(f)); lv_label_set_long_mode(l, LV_LABEL_LONG_DOT); lv_obj_align(l, LV_ALIGN_LEFT_MID, x + iw, 0); }
  kit_btn_style(b, st);
  if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
  return b;
}
void kit_btn_text(lv_obj_t* b, const char* t) {
  int n = lv_obj_get_child_count(b); if (!n) return;
  lv_obj_t* l = lv_obj_get_child(b, n - 1); if (!lbl_set(l, t)) return;
  lv_obj_set_width(l, LV_MIN((int)lv_text_get_width(t, strlen(t), lv_obj_get_style_text_font(l, 0), 0) + 1, lv_obj_get_style_width(b, 0) - 6));
  if (n == 1) lv_obj_align(l, LV_ALIGN_CENTER, 0, 0);
}
lv_obj_t* kit_icon_btn(lv_obj_t* parent, const char* icon, KStyle st, lv_event_cb_t cb, void* ud) {
  lv_obj_t* b = kit_btn(parent, 30, icon, nullptr, st, cb, ud);
  lv_obj_set_height(b, 28);
  return b;
}

// ------------------------------------------------------------------ rows: children are icon box, title, sub, right
lv_obj_t* kit_row(lv_obj_t* list, const char* icon, uint32_t color, const char* title, const char* sub, const char* right, lv_event_cb_t cb, void* ud) {
  int w = lv_obj_get_style_width(list, 0) - lv_obj_get_style_pad_left(list, 0) - lv_obj_get_style_pad_right(list, 0), h = row_fit ? row_fit : kit_row_h();
  if (w < 60 || w > 320) w = SW;
  bool one = !sub || !*sub || (row_fit ? h < lh(&ms_font_13) + lh(&ms_font_11) : look_.row == 0);
  lv_obj_t* r = box(list, w, h, NONE);
  if (cb) { pressable(r); lv_obj_add_event_cb(r, cb, LV_EVENT_CLICKED, ud); }
  lv_obj_set_style_border_side(r, LV_BORDER_SIDE_BOTTOM, 0); lv_obj_set_style_border_color(r, C(C_SURF_HI), 0); lv_obj_set_style_border_width(r, 1, 0);
  int s = LV_MIN(24, h - 6), x = icon ? s + 13 : 8;
  lv_obj_t* ib = box(r, icon ? s : 0, s, C_SURF_HI, KIT_R); lv_obj_align(ib, LV_ALIGN_LEFT_MID, 6, 0);
  if (icon) { lv_obj_t* i = label(ib, icon_font(icon, &ms_font_11), color == NONE ? C_MUTED : color, icon); lv_obj_center(i); }
  int rw = right && *right ? LV_MIN((int)lv_text_get_width(right, strlen(right), &ms_font_11, 0) + 1, w / 2) : 0;
  lv_obj_t* t = label(r, &ms_font_13, C_TEXT, title ? title : "");
  lv_obj_set_size(t, w - x - 8 - (rw ? rw + 6 : 0), lh(&ms_font_13)); lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
  lv_obj_t* u = label(r, &ms_font_11, C_MUTED, sub ? sub : "");
  lv_obj_set_size(u, w - x - 8, lh(&ms_font_11)); lv_label_set_long_mode(u, LV_LABEL_LONG_DOT);
  int gap = (h - lh(&ms_font_13) - lh(&ms_font_11)) / 2;
  if (one) { lv_obj_align(t, LV_ALIGN_LEFT_MID, x, 0); lv_obj_add_flag(u, LV_OBJ_FLAG_HIDDEN); }
  else { lv_obj_set_pos(t, x, gap); lv_obj_set_pos(u, x, gap + lh(&ms_font_13)); }
  lv_obj_t* v = label(r, &ms_font_11, C_MUTED, right ? right : "");
  if (rw) { lv_obj_set_size(v, rw, lh(&ms_font_11)); lv_label_set_long_mode(v, LV_LABEL_LONG_DOT); }
  if (one) lv_obj_align(v, LV_ALIGN_RIGHT_MID, -8, 0); else lv_obj_align(v, LV_ALIGN_TOP_RIGHT, -8, gap + 1);
  return r;
}
lv_obj_t* kit_row_title(lv_obj_t* r) { return lv_obj_get_child(r, 1); }
lv_obj_t* kit_row_sub(lv_obj_t* r) { return lv_obj_get_child(r, 2); }
lv_obj_t* kit_row_right(lv_obj_t* r) { return lv_obj_get_child(r, 3); }
lv_obj_t* kit_switch_row(lv_obj_t* list, const char* icon, const char* title, const char* sub, bool on, lv_event_cb_t cb, void* ud) {
  lv_obj_t* r = kit_row(list, icon, C_MUTED, title, sub, nullptr, cb, ud);
  lv_obj_t* t = box(r, 32, 18, C_SURF_HST, 9); lv_obj_align(t, LV_ALIGN_RIGHT_MID, -8, 0);
  box(t, 14, 14, C_TEXT, 7);
  for (int i = 1; i <= 2; i++) { lv_obj_t* l = lv_obj_get_child(r, i); lv_obj_set_width(l, lv_obj_get_style_width(l, 0) - 38); }
  kit_switch_set(r, on);
  return r;
}
void kit_switch_set(lv_obj_t* r, bool on) {
  lv_obj_t* t = lv_obj_get_child(r, 4); if (!t) return;
  lv_obj_set_style_bg_color(t, C(on ? C_ACCENT : C_SURF_HST), 0);
  lv_obj_t* k = lv_obj_get_child(t, 0); lv_obj_set_style_bg_color(k, C(on ? C_ON_ACCENT : C_MUTED), 0); lv_obj_set_pos(k, on ? 16 : 2, 2);
}
lv_obj_t* kit_caption(lv_obj_t* list, const char* text) {
  lv_obj_t* l = label(list, &ms_font_11, C_ACCENT, text); lv_obj_set_width(l, LV_PCT(100)); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);   // upright with Large text takes two lines
  lv_obj_set_style_pad_left(l, 8, 0); lv_obj_set_style_pad_top(l, 7, 0); lv_obj_set_style_pad_bottom(l, 2, 0);
  return l;
}
lv_obj_t* kit_empty(lv_obj_t* list, const char* title, const char* text, const char* btn, lv_event_cb_t cb) {
  int w = lv_obj_get_style_width(list, 0); if (w < 60 || w > 320) w = SW;
  lv_obj_t* c = box(list, w, LV_SIZE_CONTENT, NONE);
  lv_obj_set_style_pad_all(c, 16, 0); flex(c, LV_FLEX_FLOW_COLUMN, 6, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
  label(c, &ms_font_15b, C_TEXT, title);
  if (text) { lv_obj_t* t = label(c, &ms_font_11, C_MUTED, text); lv_obj_set_width(t, w - 40); lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP); lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0); }
  if (btn) kit_btn(c, 0, nullptr, btn, K_MAIN, cb);
  return c;
}

// ------------------------------------------------------------------ bar and chips
lv_obj_t* kit_bar(lv_obj_t* page, int w, const char* title, bool back, lv_obj_t** out) {
  lv_obj_t* h = box(page, w, 30, C_SURF);
  lv_obj_set_style_border_side(h, LV_BORDER_SIDE_BOTTOM, 0); lv_obj_set_style_border_color(h, C(C_OUTLINE_V), 0); lv_obj_set_style_border_width(h, 1, 0);
  lv_obj_t* t = label(h, &ms_font_15b, C_TEXT, title);
  lv_obj_set_size(t, w - (back ? 40 : 10) - 8, lh(&ms_font_15b)); lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
  lv_obj_align(t, LV_ALIGN_LEFT_MID, back ? 36 : 8, 0);
  if (back) { lv_obj_t* b = kit_icon_btn(h, LV_SYMBOL_LEFT, K_PLAIN, [](lv_event_t*) { nav_back(); }); lv_obj_align(b, LV_ALIGN_LEFT_MID, 2, 0); }
  lv_obj_set_user_data(h, (void*)(intptr_t)4);   // the next button's distance from the right edge
  if (out) *out = t;
  return h;
}
lv_obj_t* kit_bar_btn(lv_obj_t* bar, const char* icon, KStyle st, lv_event_cb_t cb, void* ud) {
  int x = (int)(intptr_t)lv_obj_get_user_data(bar);
  lv_obj_t* b = kit_icon_btn(bar, icon, st, cb, ud); lv_obj_set_size(b, 30, 24);
  lv_obj_align(b, LV_ALIGN_RIGHT_MID, -x, 0);
  lv_obj_set_user_data(bar, (void*)(intptr_t)(x + 34));
  lv_obj_t* t = lv_obj_get_child(bar, 0); lv_obj_set_width(t, lv_obj_get_style_width(t, 0) - 34);
  return b;
}
static void chip_look(lv_obj_t* c, bool on) {
  lv_obj_set_style_bg_color(c, C(on ? C_ACCENT : C_SURF_HI), 0);
  lv_obj_set_style_text_color(lv_obj_get_child(c, 0), C(on ? C_ON_ACCENT : C_TEXT), 0);
}
lv_obj_t* kit_chips(lv_obj_t* parent, int w, const char* const* names, int n, int sel, KPick cb) {
  lv_obj_t* row = box(parent, w, KIT_CHIP_H + 6, NONE);
  lv_obj_add_flag(row, (lv_obj_flag_t)(LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE));
  lv_obj_set_scroll_dir(row, LV_DIR_HOR); lv_obj_set_scrollbar_mode(row, LV_SCROLLBAR_MODE_OFF);
  lv_obj_set_style_pad_hor(row, 6, 0);
  flex(row, LV_FLEX_FLOW_ROW, 5, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_user_data(row, (void*)cb);
  for (int i = 0; i < n; i++) {
    lv_obj_t* c = box(row, lv_text_get_width(names[i], strlen(names[i]), &ms_font_11, 0) + 18, KIT_CHIP_H, C_SURF_HI, KIT_CHIP_H / 2);
    pressable(c);
    lv_obj_t* l = label(c, &ms_font_11, C_TEXT, names[i]); lv_obj_center(l);
    chip_look(c, i == sel);
    lv_obj_add_event_cb(c, [](lv_event_t* e) {
      lv_obj_t* c = (lv_obj_t*)lv_event_get_current_target(e); lv_obj_t* row = lv_obj_get_parent(c); int k = lv_obj_get_index(c);
      kit_chips_set(row, k);
      if (KPick cb = (KPick)lv_obj_get_user_data(row)) cb(k);
    }, LV_EVENT_CLICKED, nullptr);
  }
  return row;
}
void kit_chips_set(lv_obj_t* row, int sel) {
  for (uint32_t i = 0; i < lv_obj_get_child_count(row); i++) chip_look(lv_obj_get_child(row, i), (int)i == sel);
  if (sel >= 0 && sel < (int)lv_obj_get_child_count(row)) lv_obj_scroll_to_view(lv_obj_get_child(row, sel), LV_ANIM_OFF);
}
void kit_chips_text(lv_obj_t* row, int i, const char* t) {
  lv_obj_t* c = lv_obj_get_child(row, i); if (!c || !lbl_set(lv_obj_get_child(c, 0), t)) return;
  lv_obj_set_width(c, lv_text_get_width(t, strlen(t), &ms_font_11, 0) + 18);
}
lv_obj_t* kit_stat(lv_obj_t* parent, int w, const char* name, const lv_font_t* f) {
  if (!f) f = &ms_font_15b;
  lv_obj_t* c = box(parent, w, lh(f) + lh(&ms_font_11), NONE);
  lv_obj_t* v = label(c, f, C_TEXT, "-"); lv_obj_set_size(v, w, lh(f)); lv_label_set_long_mode(v, LV_LABEL_LONG_DOT); lv_obj_set_pos(v, 0, 0);
  lv_obj_t* n = label(c, &ms_font_11, C_MUTED, name); lv_obj_set_size(n, w, lh(&ms_font_11)); lv_label_set_long_mode(n, LV_LABEL_LONG_DOT); lv_obj_set_pos(n, 0, lh(f));
  return v;
}
lv_obj_t* kit_progress(lv_obj_t* parent, int w, int pct, uint32_t color) { lv_obj_t* p = box(parent, w, 5, C_SURF_HST, 2); box(p, 1, 5, color, 2); kit_progress_set(p, pct); return p; }
void kit_progress_set(lv_obj_t* p, int pct) { pct = LV_CLAMP(0, pct, 100); lv_obj_set_width(lv_obj_get_child(p, 0), LV_MAX(1, (int)lv_obj_get_style_width(p, 0) * pct / 100)); }

// ------------------------------------------------------------------ bubbles
static uint32_t mine_bg() { static const uint32_t B[4] = { 0, 0x2A3542, 0x12402A, 0x12395C }; return look_.mine && look_.mine < 4 && theme_id == MSTheme::DARK ? B[look_.mine] : look_.mine == 1 ? C_SURF_HST : C_ACCENT_CT; }
void kit_bubble(lv_obj_t* b, bool mine) {
  lv_obj_set_style_radius(b, look_.bubble == 0 ? 10 : look_.bubble == 1 ? 3 : 0, 0);
  if (look_.bubble == 2) {
    lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_side(b, mine ? LV_BORDER_SIDE_RIGHT : LV_BORDER_SIDE_LEFT, 0); lv_obj_set_style_border_width(b, 2, 0); lv_obj_set_style_border_color(b, C(mine ? C_ACCENT : C_OUTLINE_V), 0);
  } else { lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0); lv_obj_set_style_bg_color(b, C(mine ? mine_bg() : C_SURF_HI), 0); if (BORDER_W > 1) { lv_obj_set_style_border_width(b, 1, 0); lv_obj_set_style_border_color(b, C(C_OUTLINE_V), 0); } }
}
uint32_t kit_bubble_text(bool mine) { return !mine || look_.bubble == 2 ? C_TEXT : look_.mine && theme_id == MSTheme::DARK ? 0xF0F4F7 : look_.mine == 1 ? C_TEXT : C_ON_ACCENT_CT; }

// ------------------------------------------------------------------ the sheet
static lv_obj_t* k_sh = nullptr; static void (*k_closed)() = nullptr; static KPick k_pick = nullptr;
bool kit_sheet_is_open() { return k_sh != nullptr; }
int kit_sheet_w() { return DW - 20; }
void kit_sheet_close() {
  if (!k_sh) return;
  lv_obj_t* o = k_sh; k_sh = nullptr; lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN); lv_obj_delete_async(o);
  void (*c)() = k_closed; k_closed = nullptr; if (c) c();
}
lv_obj_t* kit_sheet_open(const char* title, const char* sub, int body_h, void (*closed)()) {
  kit_sheet_close(); k_closed = closed;
  k_sh = box(lv_layer_top(), DW, SH, NONE);
  lv_obj_set_style_bg_color(k_sh, lv_color_black(), 0); lv_obj_set_style_bg_opa(k_sh, LV_OPA_50, 0);
  lv_obj_add_flag(k_sh, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(k_sh, [](lv_event_t* e) { if (lv_event_get_target_obj(e) == k_sh) kit_sheet_close(); }, LV_EVENT_CLICKED, nullptr);
  int top = 32 + (sub && *sub ? lh(&ms_font_11) : 0), h = LV_MIN(body_h + top + 8, SH - 24);
  lv_obj_t* p = box(k_sh, DW, h, C_SURF, 0);
  lv_obj_add_flag(p, LV_OBJ_FLAG_CLICKABLE); lv_obj_add_event_cb(p, [](lv_event_t*) {}, LV_EVENT_SCROLL, nullptr);   // a tap on the sheet stays on it
  lv_obj_align(p, LV_ALIGN_BOTTOM_MID, 0, 0);
  lv_obj_set_style_border_side(p, LV_BORDER_SIDE_TOP, 0); lv_obj_set_style_border_width(p, 2, 0); lv_obj_set_style_border_color(p, C(C_ACCENT), 0);
  lv_obj_t* t = label(p, &ms_font_15b, C_TEXT, title ? title : ""); lv_obj_set_size(t, DW - 60, lh(&ms_font_15b)); lv_label_set_long_mode(t, LV_LABEL_LONG_DOT); lv_obj_set_pos(t, 10, 6);
  if (sub && *sub) { lv_obj_t* s = label(p, &ms_font_11, C_MUTED, sub); lv_obj_set_size(s, DW - 60, lh(&ms_font_11)); lv_label_set_long_mode(s, LV_LABEL_LONG_DOT); lv_obj_set_pos(s, 10, 6 + lh(&ms_font_15b)); }
  lv_obj_t* x = kit_icon_btn(p, LV_SYMBOL_CLOSE, K_PLAIN, [](lv_event_t*) { kit_sheet_close(); }); lv_obj_align(x, LV_ALIGN_TOP_RIGHT, -4, 2);
  lv_obj_t* l = scroll_list(p, kit_sheet_w(), h - top - 8); lv_obj_set_pos(l, 10, top);
  lv_obj_set_style_pad_row(l, 4, 0);
  return l;
}
void kit_sheet(const char* title, const char* sub, const KAct* a, int n, KPick cb) {
  lv_obj_t* l = kit_sheet_open(title, sub, (n + 1) / 2 * (KIT_BTN_H + 6));
  k_pick = cb;
  int w = (kit_sheet_w() - 6) / 2;
  lv_obj_t* g = box(l, kit_sheet_w(), LV_SIZE_CONTENT, NONE); flex(g, LV_FLEX_FLOW_ROW_WRAP, 6, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
  for (int i = 0; i < n; i++) kit_btn(g, w, a[i].icon, a[i].text, a[i].st, [](lv_event_t* e) {
    int id = (int)(intptr_t)lv_event_get_user_data(e); KPick c = k_pick; k_pick = nullptr;
    kit_sheet_close(); if (c) c(id);
  }, (void*)(intptr_t)a[i].id);
}

// ------------------------------------------------------------------ undo
static lv_obj_t* un_o = nullptr; static uint32_t un_at = 0, un_ms = 0; static void (*un_commit)(void*) = nullptr; static void (*un_undo)(void*) = nullptr; static void* un_ud = nullptr;
static void un_hide() { if (un_o) { lv_obj_add_flag(un_o, LV_OBJ_FLAG_HIDDEN); lv_obj_delete_async(un_o); un_o = nullptr; } }
void kit_undo_flush() { if (!un_ms) return; un_ms = 0; un_hide(); auto c = un_commit; un_commit = nullptr; if (c) c(un_ud); }
void kit_undo(const char* text, int secs, void (*commit)(void*), void (*undo)(void*), void* ud) {
  kit_undo_flush();
  un_commit = commit; un_undo = undo; un_ud = ud; un_at = millis(); un_ms = secs * 1000;
  un_o = box(lv_layer_top(), SW - 16, 36, C_SURF_HST, KIT_R);
  lv_obj_set_pos(un_o, DW - SW + 8, SH - 42);
  lv_obj_set_style_border_width(un_o, 1, 0); lv_obj_set_style_border_color(un_o, C(C_ACCENT), 0);
  lv_obj_t* l = label(un_o, &ms_font_13, C_TEXT, text); lv_obj_set_size(l, SW - 100, lh(&ms_font_13)); lv_label_set_long_mode(l, LV_LABEL_LONG_DOT); lv_obj_align(l, LV_ALIGN_LEFT_MID, 10, 0);
  lv_obj_t* b = kit_btn(un_o, 60, nullptr, "Undo", K_MAIN, [](lv_event_t*) { un_ms = 0; un_hide(); auto u = un_undo; if (u) u(un_ud); });
  lv_obj_set_height(b, 26); lv_obj_align(b, LV_ALIGN_RIGHT_MID, -4, 0);
}
void kit_undo_loop(uint32_t now) { if (un_ms && now - un_at > un_ms) kit_undo_flush(); }

}  // namespace MSUI
