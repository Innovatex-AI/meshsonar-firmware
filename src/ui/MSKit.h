// MeshSonar Firmware (GPL-3.0). T-Deck screens: the one set of parts every page is built from (MSKit.cpp). A page never
// picks its own colors, radii or heights: it takes them from here, so Settings > Look changes all of them at once.
#pragma once
#ifdef MS_TDECK_UI
#include "MSUIPriv.h"
#include "MSIcons.h"

namespace MSUI {
// ---- Settings > Look
struct Look {
  uint8_t ver;
  uint8_t row;          // 0 compact, 1 normal, 2 large
  uint8_t accent;       // 0 = the theme's own, else LOOK_ACCENTS[accent]
  uint8_t bubble;       // 0 round, 1 square, 2 plain (no bubble, a line at the side)
  uint8_t mine;         // color of my messages: 0 accent, 1 gray, 2 green, 3 blue
  uint8_t dense;        // messages: 0 normal, 1 closer together
  uint8_t rail_names;   // 1 = icon and name, 0 = icon only
  uint8_t rail_right;   // rail on the right side
  uint8_t first_tab;    // tab shown after start (index in TAB order)
  uint8_t order[7];     // tab order
  uint8_t sb_hide;      // status bar: bit 0 battery percent, 1 GPS, 2 Wi-Fi, 3 unread, 4 Bluetooth
  uint8_t map_rail_s;   // seconds until the tabs slide away on map pages, 0 = stay
  uint8_t spare[8];
};
extern Look look_;
void look_load(); void look_save();
void look_colors();                       // accent on top of the theme's colors (theme_apply)
static const int LOOK_ACCENT_N = 7;
const char* look_accent_name(int i); uint32_t look_accent(int i);

// ---- sizes
int kit_row_h();                          // 28 / 34 / 42
void kit_row_fit(int h);                  // rows made from now on have this height (long lists of people); 0 = the one from Look
static const int KIT_R = 7;               // every button and card
static const int KIT_BTN_H = 30;
static const int KIT_CHIP_H = 24;

// ---- parts
enum KStyle : uint8_t { K_NORMAL, K_MAIN, K_DANGER, K_PLAIN };
// 30 px button, one radius. icon from MSIcons.h (14 px) or nullptr
lv_obj_t* kit_btn(lv_obj_t* parent, int w, const char* icon, const char* text, KStyle st, lv_event_cb_t cb, void* ud = nullptr);
lv_obj_t* kit_icon_btn(lv_obj_t* parent, const char* icon, KStyle st, lv_event_cb_t cb, void* ud = nullptr);   // 30 x 28
void kit_btn_style(lv_obj_t* b, KStyle st);
void kit_btn_text(lv_obj_t* b, const char* t);
// one list row: icon (MSI_* 14 px, or 1-3 letters), title, one gray line, value at the right. Any of sub/right may be nullptr.
lv_obj_t* kit_row(lv_obj_t* list, const char* icon, uint32_t icon_color, const char* title, const char* sub, const char* right, lv_event_cb_t cb, void* ud = nullptr);
lv_obj_t* kit_row_title(lv_obj_t* r); lv_obj_t* kit_row_sub(lv_obj_t* r); lv_obj_t* kit_row_right(lv_obj_t* r);   // labels (never nullptr)
lv_obj_t* kit_switch_row(lv_obj_t* list, const char* icon, const char* title, const char* sub, bool on, lv_event_cb_t cb, void* ud = nullptr);   // the whole row toggles; call kit_switch_set after
void kit_switch_set(lv_obj_t* r, bool on);
lv_obj_t* kit_caption(lv_obj_t* list, const char* text);          // small section name inside a list
lv_obj_t* kit_empty(lv_obj_t* list, const char* title, const char* text, const char* btn = nullptr, lv_event_cb_t cb = nullptr);
// page bar, 30 px: title left, room for kit_icon_btn at the right (kit_bar_btn puts them there, right to left). back = an arrow.
lv_obj_t* kit_bar(lv_obj_t* page, int w, const char* title, bool back, lv_obj_t** title_out = nullptr);
lv_obj_t* kit_bar_btn(lv_obj_t* bar, const char* icon, KStyle st, lv_event_cb_t cb, void* ud = nullptr);
// chips in one line that scrolls sideways; cb gets the chip's number
typedef void (*KPick)(int);
lv_obj_t* kit_chips(lv_obj_t* parent, int w, const char* const* names, int n, int sel, KPick cb);
void kit_chips_set(lv_obj_t* chips, int sel);
void kit_chips_text(lv_obj_t* chips, int i, const char* t);
// number with its name under it
lv_obj_t* kit_stat(lv_obj_t* parent, int w, const char* name, const lv_font_t* f = nullptr);   // returns the value label
// a thin bar for progress or a share, 0..100
lv_obj_t* kit_progress(lv_obj_t* parent, int w, int pct, uint32_t color); void kit_progress_set(lv_obj_t* p, int pct);

// ---- the one sheet that slides up from the bottom. One at a time; Back, a tap beside it or the arrow closes it.
struct KAct { int id; const char* icon; const char* text; KStyle st; };
void kit_sheet(const char* title, const char* sub, const KAct* acts, int n, KPick cb);   // actions in two columns; closes, then cb(id)
lv_obj_t* kit_sheet_open(const char* title, const char* sub, int body_h, void (*closed)() = nullptr);   // returns a scrolling column to fill (width kit_sheet_w())
int kit_sheet_w();
void kit_sheet_close(); bool kit_sheet_is_open();
// "Deleted ... Undo": nothing happens for secs, then commit(ud); undo(ud) when Undo is pressed. A new one commits the one before.
void kit_undo(const char* text, int secs, void (*commit)(void*), void (*undo)(void*), void* ud);
void kit_undo_loop(uint32_t now);
void kit_undo_flush();
// message bubble in the chosen look
void kit_bubble(lv_obj_t* b, bool mine); uint32_t kit_bubble_text(bool mine);

// ---- pages and map pages (MSUI.cpp, MSUIMap.cpp)
bool map_page(Page p);                    // P_MAP, P_DRIVE, P_ANALYZE: 320 px wide, the tabs slide over them and away
void map_attach(Page p);                  // the one map view moves to that page (map pages call it from their refresh)
void rail_show(bool stay = false); bool rail_shown();
void status_hide(bool on); bool status_hidden();      // full screen map
// ---- Alt + letter (MSUIShortcuts.cpp); a page adds its own with page_shortcut()
bool shortcut(char c);                    // true when used
void shortcuts_help();
void pocket_lock(); bool pocket_locked();
void setup_sheet(); void setup_first();   // the first-start sheet
bool settings_key(uint8_t c);             // typing on Settings looks for a setting
}
#endif
