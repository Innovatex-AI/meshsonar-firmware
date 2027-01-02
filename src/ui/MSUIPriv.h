// Shared internals of the MeshSonar UI (MSUI.cpp and the screen modules MSUIChat, MSUINodes, MSUITools).
#pragma once
#include "MSUtf8.h"
#include "MSUI.h"
#include "UITask.h"
#include "MSPathCore.h"
#include "MSDisplay.h"
#include <lvgl.h>
#include <target.h>

extern MyMesh the_mesh;

LV_FONT_DECLARE(ms_font_11);
LV_FONT_DECLARE(ms_font_13)
LV_FONT_DECLARE(ms_emoji);
LV_FONT_DECLARE(ms_font_15b);
LV_FONT_DECLARE(ms_font_22c);
LV_FONT_DECLARE(ms_font_52c);
LV_FONT_DECLARE(ms_font_64c);

// what a person does to press something: a radio with only keys has no tap
#ifdef MS_NO_TOUCH
#define MS_TAP "Select"
#define MS_TAP_L "select"
#define MS_TOUCH "Press"
#else
#define MS_TAP "Tap"
#define MS_TAP_L "tap"
#define MS_TOUCH "Touch"
#endif

// A size in pixels: the first for a finger, the second for a radio with only keys. A control under a finger has to be 40 px
// or more; one that the arrows stand on only has to be read, and on a 320 x 240 screen big ones leave no room for the page
// (first M9 tester, 2026-12-27: "zoom buttons and such are way too big").
#ifdef MS_NO_TOUCH
#define KEYSZ(touch, keys) (keys)
#else
#define KEYSZ(touch, keys) (touch)
#endif

namespace MSCliCore { struct Offer; }
namespace MSCliCore { struct Offer; }
namespace MSUI {

// MeshSonar palette: the colours of the current theme (Settings > Theme, MSTheme.cpp / MSThemePal.h). Dark is the app's
// palette (theme.dart); Amber night and High contrast swap these values and rebuild every screen.
extern uint32_t C_BG, C_SURF, C_SURF_HI, C_SURF_HST;
extern uint32_t C_OUTLINE_V, C_TEXT, C_MUTED;
extern uint32_t C_ACCENT, C_ON_ACCENT, C_ACCENT_CT, C_ON_ACCENT_CT;
extern uint32_t C_DANGER, C_BEACON;
extern uint32_t C_HEARD;            // a drive ping heard (Map trail, Drive tab)
extern uint32_t C_GOOD, C_DIM;      // fresh (heard < 1 h) / old (heard > 3 days)
extern uint32_t C_M_CHAT, C_M_ROOM, C_M_SENSOR, C_M_ACK, C_M_CHAN;   // map marker / pulse kinds
extern uint32_t C_CHART_BAR;        // Sonar chart: bars before the current hour
extern int BORDER_W;                // card and button outline width (2 in High contrast)
extern uint8_t theme_id;            // MSTheme::Id
void theme_load();                  // from NVS (msui/theme); called by settings_load before the UI is built
void theme_apply(int t);            // copy that palette into the colour variables (no save, no rebuild)
void theme_set(int t);              // apply, save and rebuild every screen
const char* theme_name(int t);
const uint16_t* theme_map_pal(const uint16_t* pal16);   // the offline map's 16 RGB565 colours in this theme
uint16_t theme_map_bg565();
static const uint32_t NONE = 0xFFFFFFFF;

extern UITask* T;
extern MSDisplay* D;
extern int SW, SH;   // SW = content width (landscape: the display width minus the nav rail)
extern int DW, RAIL; // display width; nav rail width (34, or 52 with names; 0 held upright)
const int NAV_H = 40; // portrait bottom bar height
extern int BAR;      // height of the tabs at the bottom: NAV_H held upright, 0 with the rail and on the map pages, where the tabs slide away
inline int CH() { return SH - 18 - BAR; }   // page height with the nav (rail: full height)
inline int FH() { return SH - 18; }        // full page height
inline bool portrait() { return SH > SW; }
extern lv_obj_t* scr;
// people: nicknames, notes, blocks, the heard list (MSUIPeople.cpp, MSPeople.h)
const char* person_name(const uint8_t* key6, const char* real);   // the nickname, else real
const char* sender_shown(const char* real);      // the same for a channel message, which carries only a name
bool msg_blocked(const MSMessage* m);
void heard_add(const ContactInfo& c, uint8_t path_len);
void people_loop(uint32_t now);
bool nodes_key(uint8_t c); bool newchat_key(uint8_t c);
// T-Deck pages of their own: each module gives build_x() (makes pages[P_X] with make_page) and refresh_x() (every 2 s and when shown)
void build_drive(); void refresh_drive();        // MSUIDrive.cpp: the cockpit
void build_analyze(); void refresh_analyze(); void analyze_release();    // MSUIAnalyze.cpp
void build_packs(); void refresh_packs();        // MSUIPacks.cpp: map packs
void build_tool2(); void refresh_tool2();        // MSUITools2.cpp: link test, waypoints, backup, files...
void build_look(); void refresh_look();          // MSUILook.cpp
void build_keys(); void refresh_keys();          // MSUIShortcuts.cpp
void map_cache_release(); void packs_release(); void tool2_release(); void look_release(); void keys_release(); void people_release();   // rows of pages not shown
void build_people(); void refresh_people();      // MSUIPeople.cpp: heard people, block list, clean-up
extern lv_obj_t* pages[P_COUNT];
extern Page cur_page;
extern bool list_dirty;
extern uint32_t last_activity;

lv_color_t C(uint32_t hex);
lv_obj_t* box(lv_obj_t* parent, int w, int h, uint32_t bg, int radius = 0);
lv_obj_t* card(lv_obj_t* parent, int w, int h);
// 0.4 redesign: one colour per area, used for card headers, row icons and accents everywhere
#define C_AREA_CHATS  C_ACCENT     // orange: one main colour (Andy, 2026-12-06: "make orange the main color")
#define C_AREA_NODES  C_ACCENT     // orange (contacts)
#define C_AREA_RADIO  C_BEACON     // amber (radio, repeaters)
#define C_AREA_DRIVE  C_GOOD       // green (drive, good signal)
#define C_AREA_SONAR  C_ACCENT     // orange (MeshSonar, your own messages)
uint32_t tab_color(int i);
void fmt_dist_m(char* out, size_t n, double meters);   // in Settings > Display > Distances (MSUnits.h)
void map_follow_me();   // centre on the radio and follow it (MSUIMap)   // the five tabs' colours
// a dashboard card: dark card with a coloured header (14 px icon + small caps title); children go below y = dash_top()
lv_obj_t* dash_card(lv_obj_t* parent, int w, int h, const char* icon, const char* title, uint32_t color, lv_obj_t** title_out = nullptr);
int dash_top();
// a round coloured icon badge (rows: chats, nodes); size 26 by default
lv_obj_t* icon_badge(lv_obj_t* parent, const char* icon, uint32_t color, int size = 26);
lv_obj_t* label(lv_obj_t* parent, const lv_font_t* f, uint32_t color, const char* txt);
void flex(lv_obj_t* o, lv_flex_flow_t flow, int gap, lv_flex_align_t main = LV_FLEX_ALIGN_START, lv_flex_align_t cross = LV_FLEX_ALIGN_CENTER);
void pressable(lv_obj_t* o);
lv_obj_t* corner_reach(lv_obj_t* parent, lv_obj_t* b, int h = 46);   // a bigger touch area for the close or back button in the top left corner
void reach_later(lv_obj_t* parent, lv_obj_t* b);   // the same while the screens are being built
void settings_keep();                          // before a rebuild: which setting was pressed, or where the list stood
void settings_restore();                       // after it: that setting in the middle of the screen again
lv_obj_t* button(lv_obj_t* parent, int w, int h, uint32_t bg, uint32_t fg, const char* txt, lv_event_cb_t cb, void* ud);
void fmt_age(char* out, size_t n, uint32_t then);
void fmt_clock(char* out, size_t n, uint32_t t);
lv_obj_t* make_page(bool full);
lv_obj_t* header(lv_obj_t* page, const char* title, lv_event_cb_t back_cb, void* back_ud, lv_obj_t** title_out, lv_obj_t** sub_out);
lv_obj_t* scroll_list(lv_obj_t* parent, int w, int h);
lv_obj_t* list_row(lv_obj_t* list, const char* tag, uint32_t tag_bg, uint32_t tag_fg, const char* title, const char* sub, const char* right);
void nav_cb(lv_event_t* e);
// v2 navigation (MSUI.cpp): back to the page you came from (the back stack); a tab root with nothing behind it stays
void nav_back();
// v2 Quick panel (MSUIQuick.cpp): opened by a tap on the status strip
void nav_root(Page tab);   // before showPage: the tab the page belongs to
void quick_open();
void quick_close();
bool quick_is_open();
bool quick_console(const char* cmd, const char* arg);   // serial "quick", "quick close"
// Settings (MSUISettings.cpp): a group page is open / back to the group tiles
bool settings_in_category();
void settings_root();
void settings_open(int category);   // Settings on one of its sections: 0 = Phone and Wi-Fi
// Contacts (MSUINodes.cpp): 0 = People (chat contacts), 1 = Nodes (repeaters, rooms, sensors)
void nodes_segment(int seg);
// dense fact grids (GPS, Device info, Radio stats): a wrapping grid of cells, each a small muted key over a one-line
// value (LONG_DOT, fixed height from the font line heights, so Large text never overlaps). Two cells per row; F_FULL
// spans the row, F_WIDE is half in landscape and full width in portrait (values that need the room).
const char* share_word();   // Off / On / Live: how packets are shared (MSUI.cpp)
enum FactSpan { F_HALF = 1, F_FULL = 2, F_WIDE = 3 };
lv_obj_t* fact_grid(lv_obj_t* parent, int w);
lv_obj_t* fact(lv_obj_t* grid, int span, const char* key);   // returns the value label
lv_obj_t* fact_caption(lv_obj_t* parent, const char* t);     // section caption (accent)
bool lbl_set(lv_obj_t* l, const char* t);                   // changes the label only when the text differs
bool lbl_fits(lv_obj_t* l, const lv_font_t* f, const char* t);   // t in font f fits the width the label was given
void fmt_clock_ampm(char* out, size_t n, uint32_t t);   // "4:15 AM", or "04:15" with the 24-hour clock
const lv_font_t* font11_normal();   // the 11 px face at its normal size, also with Large text
void lbl_set_first_fit(lv_obj_t* l, const char* const* texts, int nt, const lv_font_t* const* fonts, int nf);   // the first text and font that fit, texts before fonts
void lbl_set_fit(lv_obj_t* l, const lv_font_t* f, const lv_font_t* small, const char* t);   // the smaller font when f is too wide
void lbl_color(lv_obj_t* l, uint32_t c);
// launcher tiles (MSUI.cpp): one look for the Home, Tools and More grids. A tile is a card with a big icon, its name
// and a small live status line; 4 columns in landscape, 3 in portrait.
static const int TILE_GAP = 6;
int  tile_cols();
int  tile_w(int grid_w);
int  tile_h();
lv_obj_t* tile_grid(lv_obj_t* parent, int w);
lv_obj_t* tile(lv_obj_t* grid, int w, const char* icon, const char* name, lv_event_cb_t cb, void* ud,
               lv_obj_t** status_out = nullptr, const lv_font_t* icon_font = nullptr, uint32_t icon_color = C_ACCENT);
void tile_set_status(lv_obj_t* st, const char* txt, bool hot = false);
extern bool tiles_as_rows;   // v2 Tools list view: tile() makes a full-width 44 px row (icon, name, status) instead   // touches the label only when it changed
bool tile_console(const char* cmd, const char* arg);   // serial: "tiles", "tile <n|name> [show]"
const char* page_name(Page p);
// launcher entries (MSUITools.cpp): every screen, shared by the Home and Tools grids
enum Launch { L_CHATS, L_NODES, L_MAP, L_DISCOVER, L_RFMON, L_RADIO, L_STATS, L_GPS,
              L_SENSORS, L_SONAR, L_WIFI, L_UPDATE, L_SETTINGS, L_ADVERT, L_FLOOD, L_SCREEN_OFF, L_COUNT };
const char* launch_icon(int id);
const char* launch_name(int id);
void launch_go(int id);
void launch_cb(lv_event_t* e);                               // user data = Launch id
void launch_status(int id, char* out, size_t n, bool* hot);  // the tile's live line
void open_discover(Page back_to);                            // starts a discovery and opens it (MSUINodes.cpp)
extern Page discover_back;                                   // where Discover's back arrow goes
void refresh_page(Page p, bool lists);
void refresh_soon();   // the open page again shortly, once MeshCore has taken a command sent just now
bool my_position(double& lat, double& lon);
enum { POS_NONE, POS_GPS, POS_LAST_FIX, POS_SETTINGS, POS_MAP_PACK };
int my_position_source();   // where the last my_position() came from
// MeshSonar region data (Settings > Refresh region data): Home figures, then repeater names / positions and coverage
void region_refresh_all();
bool region_refreshing();
const char* type_name(uint8_t t);
void name_tag(char out[4], const char* name);
void hex6(const uint8_t* k, char* out);   // "A1B2C3D4E5F6"
void hop_name(const uint8_t* h, int sz, char* out, size_t n, const char* note = "(not in your contacts)");   // one hop of a path: "3D44 Example Hill" (MSUIChat.cpp)

// text entry on the screen keyboard; done() gets the text (never called on cancel)
// digits: the keyboard opens on its number keys (PINs, times, voltages, frequency)
void promptText(const char* title, const char* initial, void (*done)(const char* text), bool digits = false);
// password entry on the screen keyboard: masked, an eye to show it, Join; note = a line under the title (red when an error)
void promptPassword(const char* title, const char* note, bool note_is_error, const char* initial, void (*done)(const char* text));
// a MeshCore command for a node: what fits is offered while it is typed (type = one MSCliCore::For bit)
void promptCommand(const char* to_name, uint8_t type, const char* initial, void (*done)(const char* text));
// a short banner at the top of the screen; tap opens the conversation when kind >= 0
void toast(const char* title, const char* text, int kind = -1, const uint8_t* key = nullptr, const char* name = nullptr);

// screens in the modules
void build_chats(); void refresh_chats();
void build_thread(); void refresh_thread(); void chat_console(const char* arg);
void release_pages();   // frees the rows of every page and sheet that is not shown (each one is up to 140 KB of a 690 KB heap); runs after the event
bool ui_mem_low();      // under 90 KB of PSRAM left: lists stop adding rows
void chats_release(); void nodes_release(); void discover_release(); void map_release(); void drive_release();
void build_newchat(); void refresh_newchat();
void open_thread(int kind, const uint8_t* key, const char* name);
void thread_compose_open();
void build_nodes(); void refresh_nodes();
void build_map(); void refresh_map();
void map_loop(uint32_t now);   // every UI loop: pack reload, map downloads, traffic pulses, follow mode
// open the Map tab centred (zoom >= 14) on a contact with its card open; toast "No position shared" when it has none
void map_show_node(const uint8_t* key6);
// open the Map tab on a point (a Discover or Drive result) with a pin and a card titled label
void map_show_point(double lat, double lon, const char* label);
// every path a message took (MSUIPaths.cpp): the list for Details, and the paths on the map
void paths_list(lv_obj_t* parent, const MSPathCore::Rec& r, bool sent, void (*close)());   // close: puts the sheet away once the map opens
bool paths_open(const MSPathCore::Rec& r, int sel, bool sent);   // sel -1 = all; false = nothing to show (said on the screen)
void paths_close(); void paths_drop();
void paths_build();                              // after the Map page was made again
void paths_loop();
void paths_draw(lv_layer_t* layer, const lv_area_t& map);
bool paths_tap(int x, int y);
bool paths_on();
int  paths_panel_h();
// what they need of the map (MSUIMap.cpp)
bool my_position(double& lat, double& lon);
lv_obj_t* map_host();
void map_norm(double lat, double lon, float& nx, float& ny);
void map_px(float nx, float ny, double& x, double& y);
int  map_w();
int  map_h();
int  map_things(lv_area_t* out, int max);        // buttons, chips, scale and you, in map pixels
int map_fit(const float* nx, const float* ny, int n, int r, bool look = false);   // all of them in the free part of the map, dots of radius r
void map_view_keep(); void map_view_back();   // the view before map_fit, and back to it
void map_redraw();
void map_bottom_changed();
int map_scale_top();   // top edge of the scale's text, counted from the bottom of the map
void map_paths_changed();                        // the paths came or went: the rest of the map's marks go or come back
void drive_dock_show(bool on);                   // the drive controls at the foot of the map; off also turns to the Live tab
void build_contact(); void refresh_contact();
// a node's command line: its commands, answers and ping results, and the list of all commands (MSUICmdLine.cpp)
void build_cmdline(); void refresh_cmdline(); void cmdline_loop(); void cmdline_release();
void cmdline_type();   // opens the keyboard with an empty command
void open_cmdline(const uint8_t* key6);
int cmdline_offers(const char* text, uint8_t type, MSCliCore::Offer* out, int max);
void open_contact(const uint8_t* pubkey_prefix);
void trace_contact(const uint8_t* key6);   // opens the contact page and starts a trace along its stored path
void cli_state(const MSMessage* m, char* out, size_t n);   // command line: "sent direct, waiting", "answered in 1.2 s", "no reply"
void nodes_loop(uint32_t now);  // every UI loop: contact page countdowns and answers, discovery runs (MSUINodes.cpp)
// discovery (MSUINodes.cpp): repeaters found by the newest discovery runs that were never seen before and not yet
// acknowledged (for the status bar); discover_ack_new() clears the count
int  discover_new_count();
void discover_ack_new();
// map (MSUIMap.cpp on the map branch): open the map centred on a contact; MSUINodes has a weak stand-in until then
void map_show_node(const uint8_t* key6);
void build_tools(); void refresh_tools();
void build_rfmon(); void refresh_rfmon();
void build_radio(); void refresh_radio();
void build_discover(); void refresh_discover();
void build_settings(); void refresh_settings();
void build_gps(); void refresh_gps();
void build_sensors(); void refresh_sensors();
void build_notify(); void refresh_notify(bool lists);
void build_update(); void refresh_update(bool lists);
void build_link(); void refresh_link(bool lists);
void build_wifi(); void refresh_wifi();   // MSUIWifi.cpp
// Phase 6 tools (MSUIRfTools.cpp): noise floor, channel scan, Hear me, link budget; their Tools tiles; the visual trace
void build_rftools(); void refresh_rftools();
void rftools_loop(uint32_t now);                         // every UI loop: noise samples, scan steps, scan auto-stop
void rftools_tiles(lv_obj_t* grid, int w);               // the Noise floor tile on the Tools grid
void rftools_tiles_refresh();
bool rftools_console(const char* cmd, const char* arg);  // noise, scan, hearme, budget, tracevis, rftools
lv_obj_t* trace_vis_create(lv_obj_t* parent, int w);     // contact page: the hop chain as coloured bars
void trace_vis_update(lv_obj_t* host, const uint8_t* key6);   // key6 nullptr = hide
// modal yes/no question on the top layer; cb(true) on yes, cb(false) on no (or when it times out after timeout_ms, 0 = never)
extern int settings_return;   // a page Settings opened (Radio, MeshSonar, Wi-Fi, Updates) goes back to Settings
void rftools_open(int mode);   // MSUIRfTools.cpp: 0 noise floor, 1 channel scan, 2 hear me, 3 link budget
void sos_tile(lv_obj_t* grid, int w);   // MSUISos.cpp: red SOS tile (Home)
void sos_loop();
bool sos_console(const char* cmd, const char* arg);
void pickList(const char* title, const char* const* rows, int n, int current, void (*cb)(int));
void askYesNo(const char* title, const char* text, const char* yes, const char* no, void (*cb)(bool yes, void* ud), void* ud, uint32_t timeout_ms = 0);
// hold to confirm (destructive actions): Cancel on the left, "Hold to <action>" on the right must be held HOLD_MS while a
// bar fills; cb(ud) runs only then. Every dialog (yes/no, pick list, hold) ignores taps for DIALOG_LOCK_MS after opening.
static const uint32_t HOLD_MS = 1000, DIALOG_LOCK_MS = 300;
void askHold(const char* title, const char* text, const char* action, void (*cb)(void* ud), void* ud);
bool dialog_locked();
bool hold_open();
bool hold_console(const char* arg);   // serial: "hold" (test dialog), "hold confirm", "hold cancel"
bool kb_console(const char* arg);     // serial: "kbsnap" (keyboard rows, snap counters), "kbsnap X Y" (key at a point)
// flood scope pickers (MSUIScope.cpp): the radio's default scope, a channel's own scope (slot)
void scope_pick_default();
void scope_pick_channel(int slot);
// Radio page try-then-keep (MSUITools.cpp): the 60 s "Keep these radio settings?" countdown, reverting when unanswered
void radio_try_loop(uint32_t now);
// first start (MSUISetup.cpp)
void setup_start(); void setup_loop(); void setup_build(); void setup_back(); void setup_redraw(); bool setup_open();
lv_obj_t* setup_box(); lv_obj_t* setup_focus();   // its panel, and where the outline starts on it
bool setup_console(const char* cmd, const char* arg);
lv_obj_t* compose_object();                    // the keyboard panel while it shows, else nullptr
int tz_get(); void tz_set(int i); const char* tz_name(); void tz_pick();   // MSUISettings.cpp
bool radio_console(const char* cmd, const char* arg);   // "radio ..." serial commands
// settings (MSUISettings.cpp)
extern uint32_t screen_timeout_ms;   // 0 = never
void set_screen_timeout(uint32_t ms);   // sets and saves (phone app API)
extern bool channel_banners;
uint8_t brightness();                  // the chosen brightness, 0-255 (MSUI.cpp), also while the dim clock shows
int brightness_pct();
void set_brightness(uint8_t b);        // sets and saves
void brightness_load(uint8_t b);
void settings_load();
void apply_time_zone();
bool chat_muted(int kind, const uint8_t* key);
bool toggle_chat_mute(int kind, const uint8_t* key);   // returns the new state
bool lock_active();
void lock_on_sleep();
void lock_show();
// device settings (MSUISettings.cpp)
extern uint16_t batt_empty_mv, batt_full_mv;   // battery % scale (calibration)
int  batt_percent(int mv);
extern bool screensaver_on;                    // dim clock screen instead of turning the screen off
extern uint8_t btn_double_action;              // IO button double tap: 0 none, 1 screen off, 2 send advert, 3 turn the screen
extern bool wake_button_only;                  // Wake the screen with: Button only (touches on a dark screen do nothing)
extern bool font_large;
void thread_refresh_soon();                    // redraws the open chat once the radio has had its turn (MSUI.cpp)
bool on_usb();
extern bool word_row_on;                       // words over the keyboard while a message is typed
extern bool kb_t9;                             // messages are typed on the T9 keypad (kept when it changes)
extern bool clock_24;                          // 24-hour (true) or 12-hour clock
void settings_save_now();                      // writes the display settings (console "font save")
void fonts_apply(bool large);                  // swaps the ms_font_11/13/15b glyph sets (rebuild the UI after)
bool clock_set();                              // RTC year >= 2025
const char* clock_source();                    // "GPS", "Internet (NTP)", "Phone app", "Mesh contacts", "Not set"
void clock_watch(uint32_t now);                // notices when the clock is set and by what
bool lock_key(uint8_t key);                    // hardware keyboard on the lock pad
// notifications (MSUINotify.cpp)
enum NotifyEvent { NE_DM, NE_CHANNEL, NE_MENTION, NE_DELIVERED, NE_FAILED, NE_LOWBATT, NE_COUNT };
void notify_load();
void notify_event(NotifyEvent ev);             // sound and/or screen flash, unless off or in quiet hours
bool notify_quiet_now();
bool notify_is_mention(const char* text);      // "@[my name]" in the text
void notify_loop(uint32_t now);                // low battery watch, flash animation
const char* notify_event_name(int ev);
void notify_test(int ev);                      // plays an event regardless of quiet hours (console, test row)
// MSUI.cpp services for the device modules
bool person_here();   // screen on and touched in the last 30 s
void ui_wake();
void ui_light();                  // as ui_wake, but a dimmed lock screen stays
void ui_sleep();
void request_rebuild();                        // rebuild every screen on the next loop (font size change)
// compose with text already in the field (reply)
void compose_open_with(const char* to_name, const char* initial);
// compose overlay (MSUI.cpp) used by the thread
void compose_open_for_thread(const char* to_name);
// the thread module sends what was typed; false = the radio refused it at once (the text stays in the field)
bool thread_send_text(const char* text);
// the open chat's draft ("" for none) and saving it (empty clears it); its byte limit (channels: minus "<name>: ")
const char* thread_draft();
void thread_draft_save(const char* text);
int thread_max_bytes();

// the newest message heard in the open chat (for "{hops} hops" / "SNR {snr}" quick replies); false = none yet
bool thread_last_rx(int8_t& snr4, uint8_t& hops);
// Drive tab controls on the map page (MSUIDrive.cpp)
void drive_ui_build(lv_obj_t* page);
void drive_ui_tick(bool force);
void drive_coverage_loop(uint32_t now, bool drive_tab);   // "Coverage now" samples (every UI loop, from map_loop)
int drive_bar_height();
// Home (MSUIHome.cpp)
void build_home(); void refresh_home();
void home_wake_hint();            // lights "Press the button to wake" for a moment (a touch that does not wake)
extern bool lock_list, lock_text;   // lock screen as rows / with message text
void lock_changed();              // after changing them: saved and drawn again
bool home_shows(int kind, const uint8_t* key);   // that chat has an item on the lock screen now
void person_sure();
bool touch_waits();               // Button only, and the button was not pressed yet
bool drive_confirm(bool always);   // may this touch start the drive now, or is it the first of two
bool drive_asking();              // the first was made less than 4 s ago
bool saver_first_touch();         // this finger lit the dimmed lock screen: it opens things, it does not change any
bool saver_dim();                 // the lock screen is up and dimmed (MSUI.cpp)
void home_loop();                 // sensor samples, network stats, nearest place
bool home_console(const char* cmd, const char* arg);
int  batt_pct();
// chat extras (MSUIChatExtras.cpp): contact cards, repeater ping
void chat_loop();
void chat_console_poll();
bool chat_console(const char* cmd, const char* arg);
bool card_render(lv_obj_t* bubble, const MSMessage* m, bool mine, int bubble_w);   // true = the message is a contact card (drawn)
void share_card_picker(int kind, const uint8_t* key);   // pick a contact; its card is sent into that conversation
void share_picker_close();
void ping_repeater(const uint8_t* pub32);               // status request; the answer becomes a line in its command line
bool ping_active(const uint8_t* prefix6);
// Drive page (0.4, MSUIDrive.cpp / MSUIMap.cpp): the map view sized into the Live tab, the place nearest its centre,
// and the "weak" rule for a heard ping (within 5 dB of what LoRa can decode at the radio's spreading factor)
lv_obj_t* map_host();
void map_set_viewport(int x, int y, int w, int h);
void map_center_place(char* out, size_t n);
bool drive_snr_weak(int8_t snr4);
void map_opts_open();
bool drive_key(uint8_t c);                 // keys of the Drive cockpit, before the map's
void packs_loop(uint32_t now);
void packs_get_all(bool on);             // every map of the catalog to the card, the nearest first; goes on after a restart
bool packs_key(uint8_t c);                 // typing on Map packs searches
void region_cross_loop(uint32_t now); void region_name(const char* slug, char* out, int n);
void map_pack_now(char* name, int n, bool& card); bool map_builtin(char* name, int n, uint32_t& bytes, double& lat, double& lon);
void map_show_area(double lat, double lon);
// Drive v2 (0.4): the dock at the bottom of the Drive map changed height (drive_bar_height()): the map moves its
// attribution, scale bar and node card above it
void map_bottom_changed();
}
