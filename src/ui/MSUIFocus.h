// Using the screens with keys (MSUIFocus.cpp): boards built with MS_KEY_NAV. The names of the keys are there for every board, because a
// plug-in keyboard types on the V4 too.
#pragma once
#include <lvgl.h>
namespace MSUI {
// Keys as the screens know them. Letters, digits and signs are plain ASCII.
enum : uint8_t { K_OK = 0x0D, K_BACK = 0x1B, K_DEL = 0x08, K_TAB = 0x09, K_LEFT = 0xB4, K_UP = 0xB5, K_DOWN = 0xB6, K_RIGHT = 0xB7,
                 K_CHATS = 0x81, K_HOME = 0x82, K_MENU = 0x83, K_PLACE = 0x84, K_MAP = 0x85, K_GPS = 0x87, K_CLEAR = 0x89, K_CTRL = 0x90, K_SLEEP = 0xA3,
                 K_HELD = 0xB8, K_CLICK = 0xB9,
                 K_ALT0 = 0xC0, K_ALTL = 0xCB, K_RAIL = 0xDA, K_HINTS = 0xDB, K_HINTS_OFF = 0xDC };   // T-Deck: Alt + a..z, Alt alone, Alt held, let go
//   // T-Deck trackball (MSKeysTDeck.h): held = menu key, click = OK
static const lv_obj_flag_t KEY_SKIP = LV_OBJ_FLAG_USER_2;   // answers a finger, but the arrows pass it by
lv_obj_t* compose_object();       // the writing screen, when open
lv_obj_t* compose_text();         // its text field
#ifndef MS_KEY_NAV
inline bool focus_on() { return false; }
#else

bool focus_key(uint8_t c);        // arrows, OK, menu key
void focus_loop();
void focus_show();                // the outline shows before the first key
void focus_touch();               // a finger is used: the outline goes
bool focus_on();
bool focus_busy();                // the tap for the last OK is still on its way
lv_obj_t* focus_object();
void focus_set(lv_obj_t* o);
void focus_first(lv_obj_t* in);   // the first thing in a card that just opened
void focus_restart();
bool sheet_back(bool page);       // Back: closes the sheet on top, or presses the page's own arrow
lv_obj_t* focus_at(int x, int y);
bool focus_can(lv_obj_t* o);      // the arrows can stand on it now (tests)
bool focus_pointer(int& x, int& y, bool& down);   // for the touch driver: the tap a key made

// what it needs of the screens (MSUI.cpp, MSUIMap.cpp)
lv_obj_t* toast_object();
void toast_away(int x, int y);
lv_obj_t* nav_object();
lv_obj_t* pick_current();         // the chosen row of an open list
bool hold_key(lv_obj_t* o);       // OK on a "hold to confirm" button
bool map_key(uint8_t c);          // the map: arrows move it
bool map_key_view();              // the arrows move the map now
#endif
}
