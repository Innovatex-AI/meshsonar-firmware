// Console "uiaudit": walks the visible objects of the current screen and prints
//   CUT   a label whose text does not fit its box (shown with "..." or clipped), and
//   SMALL a clickable object whose touch area (with its extended click area) is under 40 px on a side.
// "uitext" prints every text on the current screen, also what is scrolled away. "press TEXT" scrolls the control with that
// text into view and touches its middle, so a test never touches something else by position.
// Used to find layout faults on every page in both orientations (2026-12-06, v2 with the 14 px fonts).
#include "MSUIPriv.h"
#include <Arduino.h>
#include "src/core/lv_obj_private.h"

namespace MSUI {

static int n_cut = 0, n_small = 0;

static const char* first_text(lv_obj_t* o) {
  if (lv_obj_check_type(o, &lv_label_class)) return lv_label_get_text(o);
  uint32_t n = lv_obj_get_child_count(o);
  for (uint32_t i = 0; i < n; i++) { const char* t = first_text(lv_obj_get_child(o, i)); if (t && *t) return t; }
  return "";
}

static void walk(lv_obj_t* o, int depth) {
  if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return;
  lv_area_t a; lv_obj_get_coords(o, &a);
  int w = lv_area_get_width(&a), h = lv_area_get_height(&a);
  if (a.x2 < 0 || a.y2 < 0 || a.x1 >= 320 || a.y1 >= 320) return;   // off screen (scrolled away still counts if on screen)
  if (lv_obj_check_type(o, &lv_label_class)) {
    const char* t = lv_label_get_text(o);
    if (t && *t) {
      lv_label_long_mode_t m = lv_label_get_long_mode(o);
      const lv_font_t* f = lv_obj_get_style_text_font(o, LV_PART_MAIN);
      int32_t ls = lv_obj_get_style_text_letter_space(o, LV_PART_MAIN);
      lv_point_t sz; lv_text_get_size(&sz, t, f, ls, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
      int cw = lv_obj_get_content_width(o);
      bool one_line = !strchr(t, '\n');
      lv_point_t wz; lv_text_get_size(&wz, t, f, ls, lv_obj_get_style_text_line_space(o, LV_PART_MAIN), cw > 0 ? cw : LV_COORD_MAX, LV_TEXT_FLAG_NONE);
      int chh = lv_obj_get_content_height(o);
      lv_obj_t* par = lv_obj_get_parent(o);
      lv_area_t pa; if (par) lv_obj_get_coords(par, &pa);
      bool spill = par && !lv_obj_has_flag(par, LV_OBJ_FLAG_OVERFLOW_VISIBLE) && !lv_obj_has_flag(par, LV_OBJ_FLAG_SCROLLABLE) &&
                   (a.x2 > pa.x2 + 1 || a.x1 < pa.x1 - 1 || a.y2 > pa.y2 + 1);
      bool multi = chh >= 2 * lv_font_get_line_height(f) - 2;   // a box of two or more lines wraps (DOT only past the last)
      if ((m == LV_LABEL_LONG_WRAP || (m == LV_LABEL_LONG_DOT && multi)) && cw > 0 && chh > 0 && wz.y > chh + 2) {
        n_cut++;
        Serial.printf("CUT   x=%d y=%d w=%d lines need h=%d have %d \"%.40s\"\n", (int)a.x1, (int)a.y1, cw, (int)wz.y, chh, t);
      } else if (spill) {
        n_cut++;
        Serial.printf("CUT   x=%d y=%d w=%d outside its box \"%.40s\"\n", (int)a.x1, (int)a.y1, cw, t);
      } else if (!multi && (m == LV_LABEL_LONG_DOT || m == LV_LABEL_LONG_CLIP) && one_line && sz.x > cw + 1 && cw > 0) {
        n_cut++;
        Serial.printf("CUT   x=%d y=%d w=%d need=%d \"%.40s\"\n", (int)a.x1, (int)a.y1, cw, (int)sz.x, t);
      }
    }
  }
  if (lv_obj_has_flag(o, LV_OBJ_FLAG_CLICKABLE) && w > 0 && h > 0 && o != lv_screen_active() && depth > 1) {
    int ext = o->spec_attr ? o->spec_attr->ext_click_pad : 0;
    if (w + 2 * ext < 40 || h + 2 * ext < 40) {
      n_small++;
      Serial.printf("SMALL x=%d y=%d %dx%d ext=%d \"%.30s\"\n", (int)a.x1, (int)a.y1, w, h, ext, first_text(o));
    }
  }
  uint32_t n = lv_obj_get_child_count(o);
  for (uint32_t i = 0; i < n; i++) walk(lv_obj_get_child(o, i), depth + 1);
}

static void texts(lv_obj_t* o) {
  if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return;
  if (lv_obj_check_type(o, &lv_label_class)) { const char* t = lv_label_get_text(o); if (t && *t) Serial.printf("TEXT %.120s\n", t); }
  if (lv_obj_check_type(o, &lv_switch_class)) Serial.printf("TEXT <%s>\n", lv_obj_has_state(o, LV_STATE_CHECKED) ? "on" : "off");
  uint32_t n = lv_obj_get_child_count(o);
  for (uint32_t i = 0; i < n; i++) texts(lv_obj_get_child(o, i));
}
static lv_obj_t* find_text(lv_obj_t* o, const char* want, bool whole) {   // what is drawn last lies on top: look there first
  if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return nullptr;
  if (lv_obj_check_type(o, &lv_label_class)) {
    const char* t = lv_label_get_text(o);
    return (whole ? strcmp(t, want) : strncmp(t, want, strlen(want))) == 0 ? o : nullptr;
  }
  for (int i = (int) lv_obj_get_child_count(o) - 1; i >= 0; i--) if (lv_obj_t* r = find_text(lv_obj_get_child(o, i), want, whole)) return r;
  return nullptr;
}
static void press_text(const char* want) {
  lv_obj_t* o = nullptr;   // the whole text first: "Lock screen" is not "Lock screen PIN"
  for (int whole = 1; whole >= 0 && !o; whole--) {
    o = find_text(lv_layer_top(), want, whole);
    if (!o) o = find_text(lv_screen_active(), want, whole);
  }
  while (o && !lv_obj_has_flag(o, LV_OBJ_FLAG_CLICKABLE)) o = lv_obj_get_parent(o);
  if (!o) { Serial.println("ERR no such text"); return; }
  lv_obj_scroll_to_view_recursive(o, LV_ANIM_OFF);
  lv_obj_update_layout(o);
  lv_area_t a; lv_obj_get_coords(o, &a);
  lv_point_t p = { (a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2 };
  lv_obj_t* hit = lv_indev_search_obj(lv_layer_top(), &p);
  if (!hit) hit = lv_indev_search_obj(lv_screen_active(), &p);
  while (hit && hit != o) hit = lv_obj_get_parent(hit);
  if (!hit) { Serial.println("ERR covered"); return; }
  injectTap(p.x, p.y, 120);
  Serial.printf("OK press %d %d\n", (int)p.x, (int)p.y);
}

bool audit_console(const char* cmd, const char* arg) {
  if (strcmp(cmd, "uitext") == 0) { texts(lv_layer_top()); texts(lv_screen_active()); Serial.println("TEXT end"); return true; }
  if (strcmp(cmd, "press") == 0) { if (arg && *arg) press_text(arg); else Serial.println("ERR press TEXT"); return true; }
  if (strcmp(cmd, "uiaudit") != 0) return false;
  n_cut = n_small = 0;
  walk(lv_screen_active(), 0);
  walk(lv_layer_top(), 1);
  Serial.printf("UIAUDIT page=%s cut=%d small=%d\n", page_name(cur_page), n_cut, n_small);
  return true;
}

}  // namespace MSUI
