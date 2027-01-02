// Map page: offline tiles from the 'maps' partition, MeshSonar basemap tiles over Wi-Fi where the pack has none,
// markers for you and every contact with a position, traffic pulses, MeshSonar coverage and repeater overlays,
// the current or last drive's trail and pings (MSDrive), a scale bar, a legend (tap the chip), follow mode and a map
// options sheet. Other screens open the map on a contact or a point with map_show_node() / map_show_point().
//
// Drag to pan, +/- or double-tap to zoom, the target button centres on you and follows you until you drag.
// Where a zoom level has no tile the parent tile is shown enlarged (up to 4 levels), so the map never goes blank
// inside the pack's wider coverage.
#include "MSUIPriv.h"
#include "MSKit.h"
#include "MSUIFocus.h"
#include "MSUnits.h"
#include "MSMapPack.h"
#include "MSWifi.h"
#include "MSHandoff.h"
#include "MSUplink.h"
#include "MSMapNet.h"
#include "MSNetStats.h"
#include "MSDrive.h"
#include <lvgl.h>
#include <src/draw/lv_draw_private.h>
#include <esp_heap_caps.h>
#include <Preferences.h>
#include "MSThemePal.h"
#include "MSRfMath.h"
#include "MSHomeData.h"
#include "MSPlaceLabels.h"
#include "MSBoard.h"
#include "MSMapLook.h"
#ifdef MS_TDECK_UI
#include "MSMapLib.h"
#include "MSMapDl.h"
#endif
#include <math.h>
#include <new>
#include <helpers/AdvertDataHelpers.h>

namespace MSUI {

// the pack reader and its cache table live in PSRAM (internal RAM is kept for Wi-Fi, TLS and Bluetooth)
static MSMapPack& pack_ref() {
  static MSMapPack* p = nullptr;
  if (!p) {
    void* m = heap_caps_calloc(1, sizeof(MSMapPack), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!m) m = calloc(1, sizeof(MSMapPack));
    p = new (m) MSMapPack();
  }
  return *p;
}
#define PACK pack_ref()
static const int ONLINE_MIN_Z = 11;    // lower zoom basemap tiles are 70-200 KB: too big to fetch and render here
static const int MAX_NODES = 120, MAX_MARKS = 60, MAX_PULSES = 10, RAW_RING = 16;
static const int MAX_DRV = 3000;      // drive points kept for drawing (a long drive is thinned to this, pings first)

// colours of the marker types and pulse kinds
// (theme colours, MSThemePal.h: blue and violet in Dark, amber shades in Amber night)
#define C_CHAT C_M_CHAT
#define C_ROOM C_M_ROOM
#define C_SENSOR C_M_SENSOR
#define C_ACK C_M_ACK
#define C_CHAN C_M_CHAN

// ------------------------------------------------------------------ state
static int MW = 320, MH = 240;   // the map viewport (the Drive page sets it: left part of Live in landscape, top in portrait)
static lv_obj_t* m_host = nullptr;   // holds the view and its chips and buttons
static int mz = 12; static double mcx = 0, mcy = 0;   // zoom and centre in world pixels at zoom mz
static bool m_init = false;
static lv_obj_t* m_page; static lv_obj_t* m_view; static lv_obj_t* m_fb_img = nullptr;
// The base map is drawn into one screen-sized RGB565 buffer (in PSRAM, made once at the largest size) from the
// 4-bit tiles in MSMapPack's cache: ~150 KB instead of a full-colour copy of every tile (128 KB each).
static uint16_t* m_fb = nullptr; static lv_image_dsc_t m_fb_dsc; static bool m_fb_dirty = true;
static double m_fb_left = 1e18, m_fb_top = 1e18; static int m_fb_z = -1, m_fb_w = 0, m_fb_h = 0;
static lv_obj_t *m_ovl, *m_pulse_layer, *m_marks, *m_chip, *m_attr, *m_card, *m_opts, *m_opts_list;
static lv_obj_t *m_legend, *m_scale, *m_scale_lbl, *m_pin;
static char m_chip_txt[96];                 // what the chip shows now (set only when it changes)
static int m_scale_px = -1;                 // scale bar length now (-1 = not laid out yet)
static lv_obj_t* m_btn[4];
static uint32_t m_last_click = 0;
static int m_drag = 0;                      // pixels dragged since the finger went down
static bool m_follow_dropped = false;       // this drag turned follow mode off
static double m_marks_cx = 0, m_marks_cy = 0; static int m_marks_z = -1;
static bool m_was_online = false;
// place names (GeoNames) where the tiles carry none: online tiles, no tile, or a coarser tile enlarged
static const int MAX_PL = 10, MAX_PL_CAND = 64;
struct PlLabel { int16_t x, y, w, h; uint16_t idx; };
static PlLabel m_pl[MAX_PL]; static int m_pl_n = 0;
static uint8_t* m_pl_rank = nullptr;   // PSRAM, once: neighbours within ~35 km per place
static MSPlaceLabels::Box m_unl[9]; static int m_unl_n = 0;   // screen tiles without names

// Saved one key per option in NVS namespace "msmap", so an option added later (trail) simply reads its default on a
// radio that saved options before it existed. Never reuse or rename a key.
struct Opts { bool online, markers, pulses, coverage, rpts, follow, trail, places; };
static Opts opt = { true, true, true, true, true, false, true, true };
#ifdef MS_TDECK_UI
struct OptsT { bool rooms, scale; uint8_t src; };      // src: 0 automatic (the pack, and MeshSonar where it has nothing), 1 offline, 2 online first
static OptsT optt = { true, true, 0 };
static inline bool node_shown(uint8_t type) { return type == ADV_TYPE_REPEATER ? opt.rpts : type == ADV_TYPE_ROOM ? optt.rooms : opt.markers; }
#define MARKS_ON true
#define RPTS_ON (opt.rpts || optt.rooms)
#define RPT_SHOWN(r) ((r).role ? optt.rooms : opt.rpts)
#else
#define MARKS_ON opt.markers
#define RPTS_ON opt.rpts
#define RPT_SHOWN(r) true
#endif

struct Node { uint8_t key[6]; uint8_t type; uint8_t hops; int32_t lat, lon; uint32_t lastmod; float nx, ny; char name[20]; };
struct Mark { int node; lv_obj_t* o; lv_obj_t* lbl; };   // node -1 = you
struct Pulse { float nx, ny; uint32_t t0; uint32_t color; uint16_t dur; uint8_t size; bool on; };
struct RawEv { uint8_t type; uint8_t hops; uint8_t hsz; uint8_t last[3]; bool adv; int32_t alat, alon; };
struct XY { float nx, ny; };
#ifdef MS_TDECK_UI
static inline bool on_map() { return map_page(cur_page); }
static inline bool on_drive() { return cur_page == P_DRIVE; }
#else
static inline bool on_map() { return cur_page == P_MAP; }
static inline bool on_drive() { return cur_page == P_MAP; }
#endif
enum DrvKind : uint8_t { DK_TRAIL = 0, DK_HEARD, DK_MISSED, DK_PENDING, DK_WEAK, DK_MARK };
struct Mem {
  Node nodes[MAX_NODES]; int n_nodes;
  Mark marks[MAX_MARKS + 1]; int n_marks;
  Pulse pulses[MAX_PULSES]; lv_obj_t* pobj[MAX_PULSES];
  RawEv raw[RAW_RING];
  XY cell_xy[2000]; XY rpt_xy[300]; uint32_t xy_ver; int n_cell_xy, n_rpt_xy;
  uint32_t oldmod[MAX_NODES]; uint8_t oldkey[MAX_NODES][3];   // previous node table, to spot new adverts
  XY drv_xy[MAX_DRV]; uint8_t drv_kind[MAX_DRV]; int n_drv;     // drive trail, normalised once per MSDrive::version()
  uint32_t drv_ver; bool drv_loaded;
};
static Mem* M = nullptr;
static uint8_t node_role(uint8_t type);   // the Map look role of a contact type (MSMapLook)
static portMUX_TYPE raw_mux = portMUX_INITIALIZER_UNLOCKED;
static volatile uint32_t raw_w = 0; static uint32_t raw_r = 0;
static uint32_t pulse_raw_n = 0, pulse_msg_n = 0;

// what the card shows: 0 a contact (node index), 1 a MeshSonar repeater (overlay index), 2 you, 3 the pin
static int card_kind = -1, card_idx = -1; static uint8_t card_key[6];
// the pin dropped by map_show_point() (a Discover or Drive result); stays until cleared from its card
static bool pin_on = false; static double pin_lat = 0, pin_lon = 0; static float pin_nx = 0, pin_ny = 0; static char pin_label[40];

// ------------------------------------------------------------------ geometry
// normalised Web Mercator (0..1); world pixels at zoom z = n * 256 * 2^z
static void ll_norm(double lat, double lon, double& nx, double& ny) {
  if (lat > 85.05) lat = 85.05;
  if (lat < -85.05) lat = -85.05;
  nx = (lon + 180.0) / 360.0;
  ny = (1.0 - asinh(tan(lat * M_PI / 180.0)) / M_PI) / 2.0;
}
static void ll_to_world(double lat, double lon, int z, double& wx, double& wy) {
  double nx, ny; ll_norm(lat, lon, nx, ny);
  double n = 256.0 * (double)(1 << z);
  wx = nx * n; wy = ny * n;
}
static void world_to_ll(double wx, double wy, int z, double& lat, double& lon) {
  double n = 256.0 * (double)(1 << z);
  lon = wx / n * 360.0 - 180.0;
  lat = atan(sinh(M_PI * (1.0 - 2.0 * wy / n))) * 180.0 / M_PI;
}
static inline double world_n() { return 256.0 * (double)(1 << mz); }
static inline double view_left() { return mcx - MW / 2.0; }
// Map buttons, see map_align_buttons(). The T-Deck's map is only 135 px high and its ball reaches them too, so there they are small and
// on graphite like the keys-only ones (Andy on his T-Deck Plus, 12-30: "fix the zoom buttons, way too big"); a finger gets 32 px.
#if defined(MS_TDECK_UI)
static const int MB = 28, MB_GAP = 4;
#elif defined(MS_NO_TOUCH)
static const int MB = 24, MB_GAP = 4;
#elif defined(MS_SMALL_MAP_BUTTONS)
static const int MB = 26, MB_GAP = 6;
#else
static const int MB = 44, MB_GAP = 8;
#endif
#if defined(MS_NO_TOUCH) || defined(MS_SMALL_MAP_BUTTONS)
#define MS_MAP_BTN_QUIET
#endif
#ifdef MS_TDECK_UI
static int map_btns() { return paths_on() ? 2 : 4; }   // with the layers button
#else
static int map_btns() { return paths_on() ? 2 : 3; }   // paths on the map: no "locate me", they are what is looked at
#endif
static bool map_btn_row() { return map_btns() * (MB + MB_GAP) - MB_GAP > MH - drive_bar_height() - 10; }
// Where the map's centre lies on the glass, from the top. Sideways the buttons lie in a row that covers the middle, so
// the centre (you, a node opened on the map, what a zoom keeps in place) is the middle of the part above them.
static int view_mid() { return map_btn_row() ? (MH - drive_bar_height() - 6 - MB) / 2 : MH / 2; }
static inline double view_top() { return mcy - view_mid(); }
// screen position (in the map view) of a normalised point
static inline void norm_to_px(float nx, float ny, int& px, int& py) {
  double n = world_n();
  px = (int)lround(nx * n - view_left()); py = (int)lround(ny * n - view_top());
}

// Where the radio is, best source first (2026-12-05: Andy's V4 stayed on Chicago for a day in Columbus, because with
// no GPS fix indoors the only position was the one saved in Chicago, and the map pack he flashed was ignored):
//   1. a GPS fix now;
//   2. the last GPS fix, saved in flash, if it is under 24 h old;
//   3. the position saved in Settings (the advert position), unless it is over 100 km from the installed map pack:
//      then the pack's centre, since a radio carries the pack of where it is used.
static int s_pos_src = POS_NONE;
int my_position_source() { return s_pos_src; }
static void save_last_fix(double lat, double lon) {
  static double sl = 1000, so = 1000; static uint32_t at = 0;
  uint32_t now = millis();
  if (fabs(lat - sl) < 0.01 && fabs(lon - so) < 0.01 && at && now - at < 1800000) return;   // under ~1 km and 30 min
  uint32_t ep = rtc_clock.getCurrentTime();
  if (ep < 1700000000) return;   // clock not set yet: the age could not be judged later
  sl = lat; so = lon; at = now | 1;
  Preferences p;
  if (p.begin("mspos", false)) { p.putDouble("lat", lat); p.putDouble("lon", lon); p.putUInt("ts", ep); p.end(); }
}
static bool load_last_fix(double& lat, double& lon) {
  static bool loaded = false; static double ll = 0, lo2 = 0; static uint32_t ts = 0;
  if (!loaded) {
    loaded = true; Preferences p;
    if (p.begin("mspos", true)) { ll = p.getDouble("lat", 0); lo2 = p.getDouble("lon", 0); ts = p.getUInt("ts", 0); p.end(); }
  }
  uint32_t ep = rtc_clock.getCurrentTime();
  if (!ts || (!ll && !lo2) || ep < ts || ep - ts > 86400) return false;
  lat = ll; lon = lo2; return true;
}
bool my_position(double& lat, double& lon) {
  LocationProvider* lp = T->sensors() ? T->sensors()->getLocationProvider() : nullptr;
  if (lp && T->prefs()->gps_enabled && lp->isValid()) {
    lat = lp->getLatitude() / 1e6; lon = lp->getLongitude() / 1e6;
    save_last_fix(lat, lon);
    s_pos_src = POS_GPS; return true;
  }
  if (load_last_fix(lat, lon)) { s_pos_src = POS_LAST_FIX; return true; }
  bool set = T->prefs()->node_lat != 0 || T->prefs()->node_lon != 0;
  if (PACK.isOpen() && (PACK.centerLat() != 0 || PACK.centerLon() != 0)) {
    double dlat = (T->prefs()->node_lat - PACK.centerLat()) * 111.0;
    double dlon = (T->prefs()->node_lon - PACK.centerLon()) * 111.0 * cos(PACK.centerLat() * M_PI / 180.0);
    if (!set || dlat * dlat + dlon * dlon > 100.0 * 100.0) { lat = PACK.centerLat(); lon = PACK.centerLon(); s_pos_src = POS_MAP_PACK; return true; }
  }
  if (set) { lat = T->prefs()->node_lat; lon = T->prefs()->node_lon; s_pos_src = POS_SETTINGS; return true; }
  s_pos_src = POS_NONE;
  return false;
}

static bool online_on() { return opt.online && MSWifi::connected(); }
static int map_min_zoom() { return online_on() ? 6 : (PACK.isOpen() ? PACK.minZoom() : 6); }
// offline: one step past the pack (a tile enlarged 2x); two steps (4x) made streets blocky on the slim packs (2026-12-05)
static int map_max_zoom() { return online_on() ? 16 : (PACK.isOpen() ? PACK.maxZoom() + 1 : 16); }
static void map_center_on(double lat, double lon) { ll_to_world(lat, lon, mz, mcx, mcy); }
static void reset_tiles() { m_fb_dirty = true; }

static void opts_load() {
  Preferences p;
  if (!p.begin("msmap", true)) return;
  opt.online = p.getBool("online", true); opt.markers = p.getBool("marks", true); opt.pulses = p.getBool("pulses", true);
  opt.coverage = p.getBool("cov", true); opt.rpts = p.getBool("rpts", true); opt.follow = p.getBool("follow", false);
  opt.places = p.getBool("places", true);
  opt.trail = p.getBool("trail", true);   // added after the first release: older radios have no key and get On
  p.end();
  MSMapLook::load();
#ifdef MS_TDECK_UI
  if (p.begin("msmap", true)) {
    optt.rooms = p.getBool("rooms", true); optt.scale = p.getBool("scale", true); optt.src = p.getUChar("src", opt.online ? 0 : 1); p.end();
    if (optt.src > 2) optt.src = 0;
    opt.online = optt.src != 1;
  }
#endif
}
static void opts_save() {
  Preferences p;
  if (!p.begin("msmap", false)) return;
  p.putBool("online", opt.online); p.putBool("marks", opt.markers); p.putBool("pulses", opt.pulses);
  p.putBool("cov", opt.coverage); p.putBool("rpts", opt.rpts); p.putBool("follow", opt.follow);
  p.putBool("trail", opt.trail); p.putBool("places", opt.places);
#ifdef MS_TDECK_UI
  p.putBool("rooms", optt.rooms); p.putBool("scale", optt.scale); p.putUChar("src", optt.src);
#endif
  p.end();
}

static bool mem_ok() {
  if (M) return true;
  M = (Mem*) heap_caps_calloc(1, sizeof(Mem), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return M != nullptr;
}

// ------------------------------------------------------------------ chip, buttons
// The chip always says zoom, how many contacts have a position, and where the tiles come from, short enough to fit
// beside the buttons. It used to be sized to its content with dots for overflow, and on a device with nothing loaded
// LVGL cut it to a bare "..." (the text was dotted while the label still had no width). Now its width is measured
// from the text and set explicitly, and the text is only touched when it changes.
// map buttons (zoom in, out, locate): v2 (Andy, 5 Dec 2026) 44 px, 8 px apart, a thumb column at the BOTTOM RIGHT of
// the map just above the drive dock, locate lowest (it toggles follow, map_btn_cb). When the column does not fit above
// the dock (landscape with the dock open) they go in a row along the bottom, locate on the right.
static bool map_btn_column() { return true; }
static int map_btn_room() { return MB + 8; }    // width the buttons take on the right (cards, legend)
static int map_chip_room() { return MB + 8; }
static void map_align_buttons() {
  int b = drive_bar_height() + 6;
  bool row = map_btn_row();
#ifdef MS_TDECK_UI
  for (int i = 0; i < 4; i++) {
#else
  for (int i = 0; i < 3; i++) {
#endif
    if (!m_btn[i]) continue;
    if (i >= map_btns()) { lv_obj_add_flag(m_btn[i], LV_OBJ_FLAG_HIDDEN); continue; }
    lv_obj_remove_flag(m_btn[i], LV_OBJ_FLAG_HIDDEN);
    int k = map_btns() - 1 - i;   // steps from the bottom-right corner: locate 0, minus 1, plus 2
    if (row) lv_obj_align(m_btn[i], LV_ALIGN_BOTTOM_RIGHT, -4 - k * (MB + MB_GAP), -b);
    else lv_obj_align(m_btn[i], LV_ALIGN_BOTTOM_RIGHT, -4, -b - k * (MB + MB_GAP));
  }
}
static void map_place_buttons() {
  for (int i = 0; i < 4; i++) {
    if (!m_btn[i]) continue;
#ifndef MS_TDECK_UI
    if (i == 3) { lv_obj_add_flag(m_btn[i], LV_OBJ_FLAG_HIDDEN); continue; }   // options: the Drive header gear (Drive settings > Map layers)
#endif
    lv_obj_set_size(m_btn[i], MB, MB);
    lv_obj_set_style_radius(m_btn[i], MB < 40 ? 6 : 10, 0);
    lv_obj_set_ext_click_area(m_btn[i], MB_GAP / 2);
    lv_obj_set_style_bg_opa(m_btn[i], LV_OPA_COVER, 0);   // solid orange with a dark icon: they stand out over any map
#ifdef MS_MAP_BTN_QUIET   // small, and the thin icon was hard to see on the orange: bright on graphite
    lv_obj_set_style_bg_color(m_btn[i], C(C_SURF), 0);
    lv_obj_set_style_border_color(m_btn[i], C(C_OUTLINE_V), 0);
    lv_obj_set_style_border_width(m_btn[i], 1, 0);
    lv_obj_set_style_text_color(lv_obj_get_child(m_btn[i], 0), C(C_TEXT), 0);
#ifdef MS_TDECK_UI
    lv_obj_set_style_bg_opa(m_btn[i], LV_OPA_60, 0);   // the map shows through
#endif
#else
    lv_obj_set_style_bg_color(m_btn[i], C(C_ACCENT), 0);
    lv_obj_set_style_border_width(m_btn[i], 0, 0);
    lv_obj_set_style_text_color(lv_obj_get_child(m_btn[i], 0), C(C_ON_ACCENT), 0);
#endif
  }
  map_align_buttons();
}
#ifdef MS_TDECK_UI
// The buttons fade after 4 s without a touch, ball or key on the map, and come back with the next one.
static uint32_t m_used = 0; static uint8_t m_fade = 255; static bool mk_btns = false;
static void map_used() { m_used = millis(); }
static void map_fade(uint32_t now) {
  static Page was = P_COUNT; if (was != cur_page) { was = cur_page; map_used(); now = m_used; }
  uint32_t q = now - m_used;
  if (q > 4300 && m_card && lv_obj_has_flag(m_card, LV_OBJ_FLAG_HIDDEN)) mk_btns = false;
  uint8_t o = q < 4000 || mk_btns || paths_on() ? 255 : q < 4150 ? 170 : q < 4300 ? 90 : 0;
  if (o == m_fade) return;
  m_fade = o;
  for (int i = 0; i < map_btns(); i++) if (m_btn[i]) {
    lv_obj_set_style_opa(m_btn[i], o, 0);
    if (o) lv_obj_remove_flag(m_btn[i], LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(m_btn[i], LV_OBJ_FLAG_HIDDEN);
  }
}
#endif
static void map_update_chip() {
  if (!m_chip) return;
  char s[96], src[40];
  int nodes = M ? M->n_nodes : 0;
  if (PACK.isOpen()) snprintf(src, sizeof(src), "pack %s%s", PACK.name(), online_on() ? "+web" : "");
  else if (online_on()) snprintf(src, sizeof(src), "online");
  else if (opt.online) snprintf(src, sizeof(src), "no tiles: Wi-Fi off");
  else snprintf(src, sizeof(src), "no tiles: pack only");
  snprintf(s, sizeof(s), "z%d · %d node%s · %s%s%s", mz, nodes, nodes == 1 ? "" : "s", src,
           MSMapNet::tilesPending() ? " · loading" : "", MSDrive::state() == MSDrive::RUNNING ? " · driving" : "");
  if (strcmp(s, m_chip_txt) != 0) {
    strncpy(m_chip_txt, s, sizeof(m_chip_txt) - 1); m_chip_txt[sizeof(m_chip_txt) - 1] = 0;
    lv_point_t sz; lv_text_get_size(&sz, s, &ms_font_11, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    int maxw = MW - 12 - map_chip_room(), w = sz.x + 17;   // 8 + 8 padding and a pixel of slack
    lv_obj_set_size(m_chip, w < maxw ? w : maxw, lv_font_get_line_height(&ms_font_11) + 6);
    lv_label_set_text(m_chip, s);
  }
  if (m_attr) { if ((PACK.isOpen() || online_on()) && !paths_on()) lv_obj_remove_flag(m_attr, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(m_attr, LV_OBJ_FLAG_HIDDEN); }
}

// scale bar at the centre latitude: the longest round distance that fits in 90 px
static void map_update_scale() {
  if (!m_scale) return;
#ifdef MS_TDECK_UI
  if (!optt.scale || paths_on()) { lv_obj_add_flag(m_scale, LV_OBJ_FLAG_HIDDEN); lv_obj_add_flag(m_scale_lbl, LV_OBJ_FLAG_HIDDEN); m_scale_px = -1; return; }
  lv_obj_remove_flag(m_scale, LV_OBJ_FLAG_HIDDEN); lv_obj_remove_flag(m_scale_lbl, LV_OBJ_FLAG_HIDDEN);
#endif
  double lat, lon; world_to_ll(mcx, mcy, mz, lat, lon);
  double m_per_px = 40075016.686 * cos(lat * M_PI / 180.0) / world_n();
  // the radio's units (Settings > Display > Distances): feet then miles, or metres then km
  char t[16];
  float best_m = MSUnits::scaleStep(m_per_px, KEYSZ(90, 60), t, sizeof(t));
  int m = (int)lroundf(best_m * 10) + (MSUnits::metric() ? 1 : 0);   // an id for the step (and the unit)
  int px = (int)lround(best_m / m_per_px);
  if (px < 4) px = 4;
  static int last_m = 0;
  if (px == m_scale_px && m == last_m) return;
  m_scale_px = px; last_m = m;
  lv_obj_set_width(m_scale, px);
  lv_label_set_text(m_scale_lbl, t);
}
static void style_follow_btn() {
  if (!m_btn[2]) return;
#ifdef MS_MAP_BTN_QUIET   // graphite like the other two; its icon is green while the map follows you
  lv_obj_set_style_text_color(lv_obj_get_child(m_btn[2], 0), C(opt.follow ? C_GOOD : C_TEXT), 0);
  return;
#endif
  // orange like the other map buttons; green while it follows you (Andy: "map buttons need to be colored to stand out")
  lv_obj_set_style_bg_color(m_btn[2], C(opt.follow ? C_GOOD : C_ACCENT), 0);
  lv_obj_set_style_border_width(m_btn[2], 0, 0);
  lv_obj_set_style_text_color(lv_obj_get_child(m_btn[2], 0), C(C_ON_ACCENT), 0);
}

// ------------------------------------------------------------------ layout: tiles, markers, pulses
static void place_pulses();
static inline bool hits(const lv_area_t& a, const lv_area_t& clip) {
  return a.x2 >= clip.x1 && a.x1 <= clip.x2 && a.y2 >= clip.y1 && a.y1 <= clip.y2;
}

// What lies on the map and must stay readable: buttons, chips, scale, and you. In map view pixels.
#ifdef MS_TDECK_UI
static const int MAX_ON_MAP = 18;
#else
static const int MAX_ON_MAP = 15;
#endif
static int things_on_map(lv_area_t* out, int max) {
  int n = 0; lv_area_t v; lv_obj_get_coords(m_view, &v);
  for (uint32_t i = 0; i < lv_obj_get_child_count(m_host) && n < max - 1; i++) {
    lv_obj_t* o = lv_obj_get_child(m_host, i);
#ifdef MS_TDECK_UI
    bool b = false; for (int k = 0; k < map_btns(); k++) b |= o == m_btn[k];   // faded buttons come back: no name there
    if (o == m_view || o == m_card || (!b && lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN))) continue;
#else
    if (o == m_view || o == m_card || lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) continue;
#endif
    lv_area_t q; lv_obj_get_coords(o, &q);
    if (lv_area_get_width(&q) > MW * 3 / 4) continue;   // a layer over the whole map, not a thing on it
    out[n++] = { q.x1 - v.x1 - 2, q.y1 - v.y1 - 2, q.x2 - v.x1 + 2, q.y2 - v.y1 + 2 };
  }
  double la, lo, a, b; int px, py;
  if (my_position(la, lo)) { ll_norm(la, lo, a, b); norm_to_px(a, b, px, py); out[n++] = { px - 10, py - 10, px + 10, py + 10 }; }
  return n;
}

// Picks the town names to draw for the current view: rows in the view's latitude band only (the table is sorted by
// latitude), inside a screen tile that has no names of its own, at most 64 candidates, then the best-ranked that do
// not overlap, MAX_PL at most (fewer in portrait). Runs when the tile buffer is redrawn, not every frame.
static void place_labels_pick() {
  m_pl_n = 0;
  if (!opt.places || m_unl_n == 0 || mz < 6) return;
  if (!m_pl_rank) {
    m_pl_rank = (uint8_t*) heap_caps_malloc(MSPlaces::count(), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!m_pl_rank) return;
    MSPlaceLabels::compute_rank(MSPlaces::lats(), MSPlaces::lons(), MSPlaces::count(), 32, m_pl_rank);
  }
  int W = MW, H = MH;
  double lat_top, lat_bot, lon_l, lon_r;
  world_to_ll(view_left(), view_top(), mz, lat_top, lon_l);
  world_to_ll(view_left() + W, view_top() + H, mz, lat_bot, lon_r);
  int lo = MSPlaceLabels::lower_bound(MSPlaces::lats(), MSPlaces::count(), (int)floor(lat_bot * 100));
  static MSPlaceLabels::Box box[MAX_PL_CAND]; static uint8_t rk[MAX_PL_CAND]; static uint16_t idx[MAX_PL_CAND]; static int order[MAX_PL_CAND];
  int n = 0, lh = lv_font_get_line_height(&ms_font_11) + 2;
  double wn = world_n();
  static lv_area_t on[MAX_ON_MAP]; int non = things_on_map(on, MAX_ON_MAP);
  // smaller places only when zoomed in: rank floor drops with zoom so a zoomed-out view is not a wall of suburbs
  int min_rank = mz <= 7 ? 12 : mz <= 8 ? 6 : mz <= 9 ? 2 : 0;
  for (int i = lo; i < MSPlaces::count() && MSPlaces::lats()[i] <= (int)ceil(lat_top * 100); i++) {
    double lon = MSPlaces::lons()[i] / 100.0;
    if (lon < lon_l || lon > lon_r || m_pl_rank[i] < min_rank) continue;
    double nx, ny; ll_norm(MSPlaces::lats()[i] / 100.0, lon, nx, ny);
    int px = (int)lround(nx * wn - view_left()), py = (int)lround(ny * wn - view_top());
    bool in_unl = false;
    for (int u = 0; u < m_unl_n && !in_unl; u++) in_unl = px >= m_unl[u].x1 && px <= m_unl[u].x2 && py >= m_unl[u].y1 && py <= m_unl[u].y2;
    if (!in_unl) continue;
    char nm[48];
    lv_point_t sz; lv_text_get_size(&sz, MSPlaces::name(i, nm, sizeof(nm)), &ms_font_11, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    int w = sz.x + 6;
    MSPlaceLabels::Box bx = { px - w / 2, py - lh / 2, px - w / 2 + w, py - lh / 2 + lh };
    if (bx.y2 > H - drive_bar_height()) continue;
    bool covered = false;
    for (int t = 0; t < non && !covered; t++) covered = !(bx.x2 < on[t].x1 || bx.x1 > on[t].x2 || bx.y2 < on[t].y1 || bx.y1 > on[t].y2);
    if (covered) continue;
    int slot = n;
    if (n == MAX_PL_CAND) {   // full: replace the lowest-ranked candidate if this one is better
      int lowi = 0; for (int k = 1; k < n; k++) if (rk[k] < rk[lowi]) lowi = k;
      if (rk[lowi] >= m_pl_rank[i]) continue;
      slot = lowi;
    } else n++;
    box[slot] = bx;
    rk[slot] = m_pl_rank[i]; idx[slot] = (uint16_t)i;
  }
  for (int i = 0; i < n; i++) order[i] = i;
  int out[MAX_PL], mx = portrait() ? 6 : MAX_PL;
  int k = MSPlaceLabels::pick(box, rk, order, n, mx, out);
  for (int j = 0; j < k; j++) {
    const MSPlaceLabels::Box& b = box[out[j]];
    if (b.x2 > W - 50 || b.x1 < 0 || b.y1 < 30 || b.y2 > H - 4) continue;
    m_pl[m_pl_n++] = { (int16_t)b.x1, (int16_t)b.y1, (int16_t)(b.x2 - b.x1), (int16_t)(b.y2 - b.y1), idx[out[j]] };
  }
}

static void draw_places(lv_layer_t* layer, const lv_area_t& clip, const lv_area_t& oa) {
  if (m_pl_n == 0) return;
  lv_draw_rect_dsc_t r; lv_draw_rect_dsc_init(&r);
  r.bg_color = C(C_BG); r.bg_opa = LV_OPA_60; r.radius = 3;
  lv_draw_label_dsc_t t; lv_draw_label_dsc_init(&t);
  t.font = &ms_font_11; t.color = C(C_TEXT); t.align = LV_TEXT_ALIGN_CENTER;
  for (int i = 0; i < m_pl_n; i++) {
    const PlLabel& p = m_pl[i];
    lv_area_t a = { (int32_t)(oa.x1 + p.x), (int32_t)(oa.y1 + p.y), (int32_t)(oa.x1 + p.x + p.w - 1), (int32_t)(oa.y1 + p.y + p.h - 1) };
    if (!hits(a, clip)) continue;
    lv_draw_rect(layer, &r, &a);
    lv_area_t ta = a; ta.y1 += 1;
    char nm[48];
    t.text = MSPlaces::name(p.idx, nm, sizeof(nm)); t.text_local = 1;   // LVGL keeps its own copy until it draws
    lv_draw_label(layer, &t, &ta);
  }
}

// ---- the tile frame buffer, drawn progressively: one screen tile (256 x 256 at most) per step, until FB_BUDGET_MS is
// used up in this loop pass (at least one tile per pass); map_loop() calls fb_step() again until all nine are done.
static const uint32_t FB_BUDGET_MS = 40;
static bool fb_job_on = false; static int fb_job_next = 0, fb_job_tx0 = 0, fb_job_ty0 = 0;
static uint32_t fb_ms_total = 0, fb_ms_worst = 0, fb_passes = 0;   // serial "map prof"
static void fb_step() {
  if (!fb_job_on || !m_fb || !m_fb_img) return;
  uint32_t t0 = millis();
  int W = m_fb_w, H = m_fb_h, n = 1 << m_fb_z, z0 = m_fb_z;
  double left = m_fb_left, top = m_fb_top;
  bool online = online_on();
  const uint16_t BG = theme_map_bg565();   // the view background (0x0D1B26 in Dark)
  const uint16_t* pal = theme_map_pal(PACK.pal565());   // Amber night recolours the map
  int drawn = 0, ax1 = W, ay1 = H, ax2 = -1, ay2 = -1;   // area drawn in this pass (only it is redrawn on screen)
  while (fb_job_next < 9 && (drawn == 0 || millis() - t0 < FB_BUDGET_MS)) {
    int i = fb_job_next % 3, j = fb_job_next / 3;
    fb_job_next++;
    int tx = fb_job_tx0 + i, ty = fb_job_ty0 + j;
    int sx = (int)lround(tx * 256.0 - left), sy = (int)lround(ty * 256.0 - top);
    if (!(sx < W && sy < H && sx + 256 > 0 && sy + 256 > 0)) continue;
    int x0 = sx < 0 ? 0 : sx, x1 = sx + 256 > W ? W : sx + 256;
    int y0 = sy < 0 ? 0 : sy, y1 = sy + 256 > H ? H : sy + 256;
    drawn++;
    if (x0 < ax1) ax1 = x0; if (y0 < ay1) ay1 = y0; if (x1 - 1 > ax2) ax2 = x1 - 1; if (y1 - 1 > ay2) ay2 = y1 - 1;
    bool in_world = tx >= 0 && ty >= 0 && tx < n && ty < n;
    const uint8_t* t = nullptr;
    int r = -1, k = 0, z = z0, x = tx, y = ty;
    if (in_world) {
      if (!(z0 <= 14 && PACK.packHas(z0, tx, ty)) && m_unl_n < 9) m_unl[m_unl_n++] = { sx, sy, sx + 255, sy + 255 };
      for (k = 0; k <= 4 && z >= 0; k++) {
        if (z <= 14) { r = PACK.get(z, x, y, &t); if (r >= 0) break; }
        x >>= 1; y >>= 1; z--;
      }
      // online: ask for the tile at this zoom (or z14 when zoomed past it) when we only have a coarser one
      if (online && r != 0) {
        int oz = z0 > 14 ? 14 : z0;
        bool have_exact = r == 1 && z >= oz;
        if (!have_exact && oz >= ONLINE_MIN_Z) {
          int qx = tx >> (z0 - oz), qy = ty >> (z0 - oz);
          if (!MSMapNet::tileMissing(oz, qx, qy)) MSMapNet::requestTile(oz, qx, qy);
        }
      }
    }
    if (r != 1 || !t) {
      for (int py = y0; py < y1; py++) { uint16_t* d = m_fb + py * W; for (int px = x0; px < x1; px++) d[px] = BG; }
    } else {
      // this screen tile is the (ox, oy) part of a tile k zoom levels coarser: each source pixel covers 2^k
      int ox = (tx - (x << k)) * 256, oy = (ty - (y << k)) * 256;
      for (int py = y0; py < y1; py++) {
        const uint8_t* row = t + ((oy + py - sy) >> k) * 128;
        uint16_t* d = m_fb + py * W;
        for (int px = x0; px < x1; px++) {
          int u = (ox + px - sx) >> k;
          uint8_t b = row[u >> 1];
          d[px] = pal[(u & 1) ? (b & 0x0F) : (b >> 4)];
        }
      }
    }
  }
  lv_image_cache_drop(&m_fb_dsc);
  if (drawn) {
    lv_area_t oa; lv_obj_get_coords(m_fb_img, &oa);
    lv_area_t a = { (int32_t)(oa.x1 + ax1), (int32_t)(oa.y1 + ay1), (int32_t)(oa.x1 + ax2), (int32_t)(oa.y1 + ay2) };
    lv_obj_invalidate_area(m_fb_img, &a);
  }
  if (fb_job_next >= 9) { fb_job_on = false; place_labels_pick(); lv_obj_invalidate(m_ovl); }
  uint32_t dt = millis() - t0;
  fb_ms_total += dt; fb_passes++; if (dt > fb_ms_worst) fb_ms_worst = dt;
  MSBoard::secAdd(MSBoard::SEC_UI_MAP, dt);
}

static void map_layout() {
  if (!m_view) return;
  int W = MW, H = MH;
  double left = view_left(), top = view_top();
  int tx0 = (int)floor(left / 256.0), ty0 = (int)floor(top / 256.0);
  int n = 1 << mz;
  bool online = online_on();
  // the frame buffer is redrawn only when the view moved, the zoom changed or a tile arrived
  if (!m_fb) {
    m_fb = (uint16_t*) heap_caps_malloc(320 * 240 * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!m_fb) m_fb = (uint16_t*) heap_caps_malloc(320 * 240 * 2, MALLOC_CAP_8BIT);
  }
  bool redraw = m_fb && m_fb_img && (m_fb_dirty || mz != m_fb_z || left != m_fb_left || top != m_fb_top || W != m_fb_w || H != m_fb_h);
  if (redraw) {
    m_fb_dirty = false; m_fb_z = mz; m_fb_left = left; m_fb_top = top; m_fb_w = W; m_fb_h = H;
    // progressive (0.4): the nine screen tiles are drawn a few at a time (fb_step, about 40 ms per loop pass), so a tile
    // arriving or a pan never holds the main loop for a whole frame of decoding and copying
    fb_job_tx0 = tx0; fb_job_ty0 = ty0; fb_job_next = 0; fb_job_on = true; m_unl_n = 0;
    memset(&m_fb_dsc, 0, sizeof(m_fb_dsc));
    m_fb_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    m_fb_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    m_fb_dsc.header.w = W; m_fb_dsc.header.h = H; m_fb_dsc.header.stride = W * 2;
    m_fb_dsc.data_size = W * H * 2; m_fb_dsc.data = (const uint8_t*) m_fb;
    lv_image_cache_drop(&m_fb_dsc);
    lv_image_set_src(m_fb_img, &m_fb_dsc);
    fb_step();
  }
  // markers
  if (M) {
    for (int i = 0; i < M->n_marks; i++) {
      Mark& mk = M->marks[i];
      float nx, ny;
      if (mk.node >= 0) { nx = M->nodes[mk.node].nx; ny = M->nodes[mk.node].ny; }
      else { double la, lo, a, b; if (!my_position(la, lo)) continue; ll_norm(la, lo, a, b); nx = a; ny = b; }
      int px, py; norm_to_px(nx, ny, px, py);
      bool on = px > -40 && py > -20 && px < W + 40 && py < H + 20;
      if (paths_on()) on = false;   // the paths draw their own dots, this radio's too
      if (!on) { lv_obj_add_flag(mk.o, LV_OBJ_FLAG_HIDDEN); if (mk.lbl) lv_obj_add_flag(mk.lbl, LV_OBJ_FLAG_HIDDEN); continue; }
      lv_obj_remove_flag(mk.o, LV_OBJ_FLAG_HIDDEN);
      if (mk.node >= 0) {
        int side = lv_obj_get_width(mk.o), lift = MSMapLook::headLift(node_role(M->nodes[mk.node].type), MSMapLook::scale());
        lv_obj_set_pos(mk.o, px - side / 2, py - lift - side / 2);
      } else lv_obj_set_pos(mk.o, px - 15, py - 15);
    }
  }
  if (m_pin) {
    int px, py; norm_to_px(pin_nx, pin_ny, px, py);
    if (pin_on && !paths_on() && px > -20 && py > -20 && px < W + 20 && py < H + 20) { lv_obj_remove_flag(m_pin, LV_OBJ_FLAG_HIDDEN); lv_obj_set_pos(m_pin, px - 15, py - 15); }
    else lv_obj_add_flag(m_pin, LV_OBJ_FLAG_HIDDEN);
  }
  place_pulses();
  map_update_scale();
  if (m_ovl) lv_obj_invalidate(m_ovl);
}

static void map_zoom(int dz, int fx, int fy) {
  int nz = mz + dz;
  if (nz < map_min_zoom() || nz > map_max_zoom()) return;
  // keep the world point under (fx, fy) fixed
  double wx = mcx - MW / 2.0 + fx, wy = mcy - view_mid() + fy;
  double f = ldexp(1.0, dz);
  wx *= f; wy *= f;
  mz = nz;
  mcx = wx - fx + MW / 2.0; mcy = wy - fy + view_mid();
  reset_tiles();
  refresh_map();   // markers: names only from zoom 11 in
}

static void map_set_zoom(int z) {
  if (z < map_min_zoom()) z = map_min_zoom();
  if (z > map_max_zoom()) z = map_max_zoom();
  if (z != mz) map_zoom(z - mz, MW / 2, view_mid());
}

// ------------------------------------------------------------------ overlays (one custom-drawn object)
static void update_overlay_xy() {
  if (!M || M->xy_ver == MSMapNet::overlayVersion()) return;
  M->xy_ver = MSMapNet::overlayVersion();
  int nc = MSMapNet::cellCount(), nr = MSMapNet::rptCount();
  const MSMapNet::Cell* c = MSMapNet::cells(); const MSMapNet::Rpt* r = MSMapNet::rpts();
  if (nc > 2000) nc = 2000;
  if (nr > 300) nr = 300;
  for (int i = 0; i < nc; i++) { double a, b; ll_norm(c[i].lat, c[i].lon, a, b); M->cell_xy[i] = { (float)a, (float)b }; }
  for (int i = 0; i < nr; i++) { double a, b; ll_norm(r[i].lat_e6 / 1e6, r[i].lon_e6 / 1e6, a, b); M->rpt_xy[i] = { (float)a, (float)b }; }
  M->n_cell_xy = nc; M->n_rpt_xy = nr;
}


// Drive trail: the points are read from MSDrive and normalised once each time its version changes (not on every
// frame), into the PSRAM table. A drive longer than MAX_DRV points keeps every ping and thins the plain trail points.
static bool update_drive_xy() {
  if (!M) return false;
  uint32_t v = MSDrive::version();
  if (M->drv_loaded && v == M->drv_ver) return false;
  M->drv_loaded = true; M->drv_ver = v;
  int cnt = MSDrive::pointCount(), pings = 0;
  MSDrive::Point pt;
  if (cnt > MAX_DRV) for (int i = 0; i < cnt; i++) if (MSDrive::point(i, pt) && pt.ping) pings++;
  int room = MAX_DRV - pings;                       // slots left for trail-only points
  int trail = cnt - pings, step = (cnt > MAX_DRV && room > 0) ? (trail + room - 1) / room : 1;
  int n = 0, ti = 0;
  for (int i = 0; i < cnt && n < MAX_DRV; i++) {
    if (!MSDrive::point(i, pt) || (pt.lat_e6 == 0 && pt.lon_e6 == 0)) continue;
    if (!pt.ping) { bool keep = cnt <= MAX_DRV || (room > 0 && (ti % step == 0 || i == cnt - 1)); ti++; if (!keep) continue; }
    double a, b; ll_norm(pt.lat_e6 / 1e6, pt.lon_e6 / 1e6, a, b);
    M->drv_xy[n] = { (float)a, (float)b };
    M->drv_kind[n] = !pt.ping ? DK_TRAIL : pt.heard == 1 ? (drive_snr_weak(pt.best_snr4) ? DK_WEAK : DK_HEARD) : pt.heard == 2 ? DK_PENDING : DK_MISSED;
#ifdef MS_TDECK_UI
    if (pt.mark) M->drv_kind[n] = DK_MARK;
#endif
    n++;
  }
  M->n_drv = n;
  return true;
}

static uint32_t drv_color(uint8_t k) { return k == DK_HEARD ? C_GOOD : k == DK_WEAK ? C_BEACON : k == DK_PENDING ? C_MUTED : C_DANGER; }
// dashed line from you to the repeater hearing you now (Drive Live); set once a second from map_loop
static bool m_link_on = false; static float m_link_nx = 0, m_link_ny = 0;

static void draw_link(lv_layer_t* layer, const lv_area_t& clip, const lv_area_t& oa) {
  double la, lo;
  if (!m_link_on || !my_position(la, lo)) return;
  double a, b; ll_norm(la, lo, a, b);
  int x1, y1, x2, y2; norm_to_px((float)a, (float)b, x1, y1); norm_to_px(m_link_nx, m_link_ny, x2, y2);
  lv_area_t ar = { (int32_t)(oa.x1 + (x1 < x2 ? x1 : x2) - 2), (int32_t)(oa.y1 + (y1 < y2 ? y1 : y2) - 2),
                   (int32_t)(oa.x1 + (x1 > x2 ? x1 : x2) + 2), (int32_t)(oa.y1 + (y1 > y2 ? y1 : y2) + 2) };
  if (!hits(ar, clip)) return;
  lv_draw_line_dsc_t ld; lv_draw_line_dsc_init(&ld);
  ld.color = C(C_BEACON); ld.width = 2; ld.opa = LV_OPA_90; ld.dash_width = 5; ld.dash_gap = 4;
  ld.p1.x = oa.x1 + x1; ld.p1.y = oa.y1 + y1; ld.p2.x = oa.x1 + x2; ld.p2.y = oa.y1 + y2;
  lv_draw_line(layer, &ld);
}

// trail line and ping dots in the overlay object: no LVGL objects, only what is inside the area being redrawn
static void draw_drive(lv_layer_t* layer, const lv_area_t& clip, const lv_area_t& oa) {
  if (!opt.trail || M->n_drv == 0) { draw_link(layer, clip, oa); return; }
  int W = MW, H = MH;
  double n = world_n(), left = view_left(), top = view_top();
  lv_draw_line_dsc_t ld; lv_draw_line_dsc_init(&ld);
  ld.color = C(C_ACCENT); ld.width = 2; ld.opa = LV_OPA_70; ld.round_start = 1; ld.round_end = 1;
  int lx = 0, ly = 0; bool have = false;
  for (int i = 0; i < M->n_drv; i++) {
    int px = (int)lround(M->drv_xy[i].nx * n - left), py = (int)lround(M->drv_xy[i].ny * n - top);
    if (!have) { lx = px; ly = py; have = true; continue; }
    int dx = px - lx, dy = py - ly;
    if (dx * dx + dy * dy < 9 && i != M->n_drv - 1) continue;   // under 3 px from the last vertex: one segment is enough
    lv_area_t a = { (int32_t)(oa.x1 + (lx < px ? lx : px) - 2), (int32_t)(oa.y1 + (ly < py ? ly : py) - 2),
                    (int32_t)(oa.x1 + (lx > px ? lx : px) + 2), (int32_t)(oa.y1 + (ly > py ? ly : py) + 2) };
    if (hits(a, clip) && !(lx < 0 && px < 0) && !(ly < 0 && py < 0) && !(lx > W && px > W) && !(ly > H && py > H)) {
      ld.p1.x = oa.x1 + lx; ld.p1.y = oa.y1 + ly; ld.p2.x = oa.x1 + px; ld.p2.y = oa.y1 + py;
      lv_draw_line(layer, &ld);
    }
    lx = px; ly = py;
  }
  lv_draw_rect_dsc_t d; lv_draw_rect_dsc_init(&d);
  d.bg_opa = LV_OPA_COVER; d.radius = LV_RADIUS_CIRCLE; d.border_width = 1; d.border_color = C(C_BG); d.border_opa = LV_OPA_COVER;
  int r = mz >= 15 ? 5 : mz >= 13 ? 4 : 3;
  draw_link(layer, clip, oa);
  for (int i = 0; i < M->n_drv; i++) {
    if (M->drv_kind[i] == DK_TRAIL) continue;
    int px = (int)lround(M->drv_xy[i].nx * n - left), py = (int)lround(M->drv_xy[i].ny * n - top);
    if (px < -r || py < -r || px > W + r || py > H + r) continue;
    lv_area_t a = { (int32_t)(oa.x1 + px - r), (int32_t)(oa.y1 + py - r), (int32_t)(oa.x1 + px + r), (int32_t)(oa.y1 + py + r) };
    if (!hits(a, clip)) continue;
#ifdef MS_TDECK_UI
    if (M->drv_kind[i] == DK_MARK) {   // a mark: a square with a light edge
      lv_draw_rect_dsc_t q = d; q.radius = 2; q.bg_color = C(C_ACCENT); q.border_color = C(C_TEXT); q.border_width = 2;
      a = { (int32_t)(oa.x1 + px - 5), (int32_t)(oa.y1 + py - 5), (int32_t)(oa.x1 + px + 5), (int32_t)(oa.y1 + py + 5) };
      lv_draw_rect(layer, &q, &a); continue;
    }
#endif
    d.bg_color = C(drv_color(M->drv_kind[i]));
    lv_draw_rect(layer, &d, &a);
  }
}

// ------------------------------------------------------------------ nodes in the Map look (MSMapLook: Beacon, Chart, Pulse)
// Contacts with a position and MeshSonar's repeaters, drawn in the overlay (the marker objects above are only tap targets), then
// their names: contacts first, then MeshSonar repeaters nearest the centre, each placed right of its symbol, else left, else
// dropped (never over another name, a place name or the buttons).
static uint8_t node_role(uint8_t type) {
  switch (type) {
    case ADV_TYPE_REPEATER: return MSMapLook::ROLE_REPEATER;
    case ADV_TYPE_ROOM: return MSMapLook::ROLE_ROOM;
    case ADV_TYPE_SENSOR: return MSMapLook::ROLE_SENSOR;
    default: return MSMapLook::ROLE_COMPANION;
  }
}
// a contact's status from its last advert: heard today = active (solid ring), this week = degraded (dashed), older = silent (faded)
static void node_status(uint32_t lastmod, uint8_t& st, uint8_t& ring) {
  uint32_t now = rtc_clock.getCurrentTime();
  uint32_t age = lastmod && now >= lastmod ? now - lastmod : 0xFFFFFFFF;
  if (lastmod && now < lastmod) age = 0;
  if (age < 86400) { st = MSMapLook::ST_ACTIVE; ring = MSMapLook::RING_SOLID; }
  else if (age < 7 * 86400) { st = MSMapLook::ST_DEGRADED; ring = MSMapLook::RING_DASHED; }
  else { st = MSMapLook::ST_SILENT; ring = MSMapLook::RING_NONE; }
}
static void rpt_status(const MSMapNet::Rpt& r, uint8_t& st, uint8_t& ring) {
  switch (r.status) {
    case MSMapNet::ST_ACTIVE: case MSMapNet::ST_NEW: st = MSMapLook::ST_ACTIVE; ring = MSMapLook::RING_SOLID; break;
    case MSMapNet::ST_QUIET: st = MSMapLook::ST_DEGRADED; ring = MSMapLook::RING_DASHED; break;
    default: st = MSMapLook::ST_SILENT; ring = MSMapLook::RING_NONE; break;
  }
}
static bool is_contact_key4(const uint8_t* k4) {
  if (!MARKS_ON) return false;
  for (int i = 0; i < M->n_marks; i++) {
    int nd = M->marks[i].node;
    if (nd >= 0 && memcmp(M->nodes[nd].key, k4, 4) == 0) return true;
  }
  return false;
}
struct NameJob { int16_t x, y, hr; uint8_t st; uint8_t key[2]; bool has_key; const char* name; };
static const int MAX_NAME_JOBS = 24;
static int name_budget() { return mz >= 13 ? 20 : mz >= 11 ? 12 : mz >= 10 ? 5 : 0; }

static void draw_nodes(lv_layer_t* layer, const lv_area_t& clip, const lv_area_t& oa, bool rpts) {
  if (!M) return;
  int W = MW, H = MH;
  double n = world_n(), left = view_left(), top = view_top();
  float sc = MSMapLook::scale();
  NameJob jobs[MAX_NAME_JOBS]; int nj = 0; int budget = name_budget();
  // MeshSonar repeaters (not the ones that are also your contacts: those are drawn once, as contacts)
  if (rpts && RPTS_ON && M->n_rpt_xy > 0 && M->n_rpt_xy == MSMapNet::rptCount()) {
    const MSMapNet::Rpt* r = MSMapNet::rpts();
    bool small = mz < 10;   // a whole region: quiet dots, as the site draws a far view
    int reach = 40;
    // the nearest ones get names: pick up to the budget by distance from the centre (simple selection, n <= 300)
    int near_idx[MAX_NAME_JOBS]; int near_d[MAX_NAME_JOBS]; int nn = 0;
    for (int i = 0; i < M->n_rpt_xy; i++) {
      int px = (int)lround(M->rpt_xy[i].nx * n - left), py = (int)lround(M->rpt_xy[i].ny * n - top);
      if (px < -reach || py < -reach || px > W + reach || py > H + reach) continue;
      if (!RPT_SHOWN(r[i]) || is_contact_key4(r[i].key)) continue;
      lv_area_t a = { (int32_t)(oa.x1 + px - reach), (int32_t)(oa.y1 + py - reach * 2), (int32_t)(oa.x1 + px + reach), (int32_t)(oa.y1 + py + reach) };
      uint8_t st, ring; rpt_status(r[i], st, ring);
      uint8_t role = r[i].role ? MSMapLook::ROLE_ROOM : MSMapLook::ROLE_REPEATER;
      if (hits(a, clip)) MSMapLook::drawSymbol(layer, oa.x1 + px, oa.y1 + py, small ? MSMapLook::ROLE_UNKNOWN : role, st, ring, small ? sc * 0.8f : sc);
      if (small || px < 0 || py < 0 || px > W || py > H) continue;
      int d = (px - W / 2) * (px - W / 2) + (py - view_mid()) * (py - view_mid());
      if (nn < MAX_NAME_JOBS) { near_idx[nn] = i; near_d[nn] = d; nn++; }
      else { int worst = 0; for (int k = 1; k < nn; k++) if (near_d[k] > near_d[worst]) worst = k; if (d < near_d[worst]) { near_idx[worst] = i; near_d[worst] = d; } }
    }
    // contacts' names go first: keep the repeaters' for after them
    static int rq[MAX_NAME_JOBS]; static int rqn; rqn = 0;
    for (int a = 0; a < nn; a++) { int b = a; for (int k = a + 1; k < nn; k++) if (near_d[k] < near_d[b]) b = k; int ti = near_idx[a], td = near_d[a]; near_idx[a] = near_idx[b]; near_d[a] = near_d[b]; near_idx[b] = ti; near_d[b] = td; rq[rqn++] = near_idx[a]; }
    // contacts (drawn over MeshSonar's repeaters)
    if (MARKS_ON) {
      for (int i = 0; i < M->n_marks; i++) {
        int nd = M->marks[i].node; if (nd < 0) continue;
        const Node& N = M->nodes[nd];
        int px, py; norm_to_px(N.nx, N.ny, px, py);
        if (px < -reach || py < -reach || px > W + reach || py > H + reach) continue;
        uint8_t st, ring; node_status(N.lastmod, st, ring);
        uint8_t role = node_role(N.type);
        lv_area_t a = { (int32_t)(oa.x1 + px - reach), (int32_t)(oa.y1 + py - reach * 2), (int32_t)(oa.x1 + px + reach), (int32_t)(oa.y1 + py + reach) };
        if (hits(a, clip)) MSMapLook::drawSymbol(layer, oa.x1 + px, oa.y1 + py, role, st, ring, sc);
        if (nj < budget && nj < MAX_NAME_JOBS && px >= 0 && py >= 0 && px <= W && py <= H && role != MSMapLook::ROLE_SENSOR)
          jobs[nj++] = { (int16_t)px, (int16_t)(py - MSMapLook::headLift(role, sc)), (int16_t)MSMapLook::headRadius(role, sc), st, { N.key[0], N.key[1] }, true, N.name };
      }
    }
    for (int k = 0; k < rqn && nj < budget && nj < MAX_NAME_JOBS; k++) {
      const MSMapNet::Rpt& R = r[rq[k]];
      int px = (int)lround(M->rpt_xy[rq[k]].nx * n - left), py = (int)lround(M->rpt_xy[rq[k]].ny * n - top);
      uint8_t st, ring; rpt_status(R, st, ring);
      uint8_t role = R.role ? MSMapLook::ROLE_ROOM : MSMapLook::ROLE_REPEATER;
      jobs[nj++] = { (int16_t)px, (int16_t)(py - MSMapLook::headLift(role, sc)), (int16_t)MSMapLook::headRadius(role, sc), st, { R.key[0], R.key[1] }, true, R.name[0] ? R.name : "Repeater" };
    }
  } else if (MARKS_ON) {
    for (int i = 0; i < M->n_marks; i++) {
      int nd = M->marks[i].node; if (nd < 0) continue;
      const Node& N = M->nodes[nd];
      int px, py; norm_to_px(N.nx, N.ny, px, py);
      if (px < -40 || py < -40 || px > W + 40 || py > H + 40) continue;
      uint8_t st, ring; node_status(N.lastmod, st, ring);
      uint8_t role = node_role(N.type);
      MSMapLook::drawSymbol(layer, oa.x1 + px, oa.y1 + py, role, st, ring, sc);
      if (nj < budget && nj < MAX_NAME_JOBS && px >= 0 && py >= 0 && px <= W && py <= H && role != MSMapLook::ROLE_SENSOR)
        jobs[nj++] = { (int16_t)px, (int16_t)(py - MSMapLook::headLift(role, sc)), (int16_t)MSMapLook::headRadius(role, sc), st, { N.key[0], N.key[1] }, true, N.name };
    }
  }
  // names: placed in order, never over each other, a place name, another node's pin, or what lies on the map (buttons,
  // chips, scale). A name with no free side is left out: a tap on the pin still shows it.
  lv_area_t taken[2 * MAX_NAME_JOBS + MAX_PL + MAX_ON_MAP]; int nt = 0;
  for (int i = 0; i < m_pl_n; i++) taken[nt++] = { m_pl[i].x, m_pl[i].y, (int32_t)(m_pl[i].x + m_pl[i].w), (int32_t)(m_pl[i].y + m_pl[i].h) };
  nt += things_on_map(taken + nt, MAX_ON_MAP);
  int pins = nt, bottom = H - 2 - drive_bar_height();
  for (int j = 0; j < nj; j++) taken[nt++] = { jobs[j].x - jobs[j].hr, jobs[j].y - jobs[j].hr, jobs[j].x + jobs[j].hr, jobs[j].y + jobs[j].hr + 4 };
  for (int j = 0; j < nj; j++) {
    char hash[4], name[64];
    MSMapLook::labelText(jobs[j].key, jobs[j].name, hash, sizeof(hash), name, sizeof(name));
    int w, h; MSMapLook::labelSize(hash, name, w, h);
    int gap = jobs[j].hr + 3, x = jobs[j].x, y = jobs[j].y;
    int r = jobs[j].hr, up = y - gap - h, dn = y + gap + 6;   // beside the pin, then above or below it: centred, or from the pin's edge
    int cand[8][2] = { { x + gap, y - h / 2 }, { x - gap - w, y - h / 2 }, { x - w / 2, up }, { x - w / 2, dn },
                       { x - r, up }, { x + r - w, up }, { x - r, dn }, { x + r - w, dn } };
    for (int c = 0; c < 8; c++) {
      lv_area_t b = { cand[c][0], cand[c][1], cand[c][0] + w, cand[c][1] + h };
      if (b.x1 < 2 || b.y1 < 2 || b.x2 > W - 2 || b.y2 > bottom) continue;
      bool clash = false;
      for (int t = 0; t < nt && !clash; t++) clash = t != pins + j && !(b.x2 < taken[t].x1 || b.x1 > taken[t].x2 || b.y2 < taken[t].y1 || b.y1 > taken[t].y2);
      if (clash) continue;
      taken[nt++] = b;
      lv_area_t sa = { oa.x1 + b.x1, oa.y1 + b.y1, oa.x1 + b.x2, oa.y1 + b.y2 };
      if (hits(sa, clip)) MSMapLook::drawLabel(layer, oa.x1 + b.x1, oa.y1 + b.y1, hash, name, jobs[j].st);
      break;
    }
  }
}

static const char CREDIT[] = "OpenStreetMap";
static bool credit_area(lv_area_t& a) {   // among paths: where the map's source stands
  if (!paths_on() || !(PACK.isOpen() || online_on())) return false;
  lv_point_t t; lv_text_get_size(&t, CREDIT, &ms_font_11, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
  int y2 = MH - 9 - drive_bar_height(); a = { 2, y2 - t.y, 8 + t.x, y2 }; return true;
}
static void ovl_draw_cb(lv_event_t* e) {
  if (!M) return;
  lv_layer_t* layer = lv_event_get_layer(e);
  const lv_area_t clip = layer->_clip_area;
  lv_area_t oa; lv_obj_get_coords(m_ovl, &oa);
  if (paths_on()) {
    draw_places(layer, clip, oa);
    lv_area_t a;
    if (credit_area(a)) {   // the map's source here, below the paths: it must not lie over a repeater
      a = { oa.x1 + a.x1, oa.y1 + a.y1, oa.x1 + a.x2, oa.y1 + a.y2 };
      lv_draw_rect_dsc_t bg; lv_draw_rect_dsc_init(&bg); bg.bg_color = C(C_BG); bg.bg_opa = LV_OPA_60; lv_draw_rect(layer, &bg, &a);
      lv_draw_label_dsc_t d; lv_draw_label_dsc_init(&d); d.font = &ms_font_11; d.color = C(C_MUTED); d.text = CREDIT; a.x1 += 3; lv_draw_label(layer, &d, &a);
    }
    paths_draw(layer, oa); return;
  }
  if (MSMapNet::overlayBusy()) { draw_drive(layer, clip, oa); draw_places(layer, clip, oa); draw_nodes(layer, clip, oa, false); return; }   // the overlay tables are being rewritten
  int W = MW, H = MH;
  double n = world_n(), left = view_left(), top = view_top();
  if (opt.coverage && M->n_cell_xy > 0 && M->n_cell_xy == MSMapNet::cellCount()) {
    double lat, lon; world_to_ll(mcx, mcy, mz, lat, lon);
    double px_per_km = n / (40075.0 * cos(lat * M_PI / 180.0));
    static const float side_km[16] = { 0, 0, 0, 0, 0, 0, 0, 2.4f, 0.92f, 0.35f, 0.13f, 0.05f, 0, 0, 0, 0 };
    int res = MSMapNet::cellRes();
    int side = (int)lround(px_per_km * (res >= 0 && res < 16 && side_km[res] > 0 ? side_km[res] : 0.92f));
    if (side < 3) side = 3;
    lv_draw_rect_dsc_t d; lv_draw_rect_dsc_init(&d);
    d.radius = side > 8 ? 2 : 0;
    const MSMapNet::Cell* c = MSMapNet::cells();
    for (int i = 0; i < M->n_cell_xy; i++) {
      int px = (int)lround(M->cell_xy[i].nx * n - left), py = (int)lround(M->cell_xy[i].ny * n - top);
      if (px < -side || py < -side || px > W + side || py > H + side) continue;
      lv_area_t a = { (int32_t)(oa.x1 + px - side / 2), (int32_t)(oa.y1 + py - side / 2), 0, 0 };
      a.x2 = a.x1 + side - 1; a.y2 = a.y1 + side - 1;
      if (!hits(a, clip)) continue;
      int band = MSRf::coverageBand(c[i].heard_pct > 0, c[i].snr != -128, c[i].snr, 7);   // SF7: the preset the site's bands use
      d.bg_color = C(MSTheme::cov_color(theme_id, band));
      d.bg_opa = c[i].pings < 3 ? LV_OPA_40 : LV_OPA_60;   // few pings: fainter, as on the site
      lv_draw_rect(layer, &d, &a);
    }
  }
  draw_drive(layer, clip, oa);
  draw_places(layer, clip, oa);
  draw_nodes(layer, clip, oa, true);
}

// ------------------------------------------------------------------ pulses
static void pulse_at(double lat, double lon, uint32_t color, uint8_t size = 44, uint16_t dur = 1400, bool force = false) {
  if (!M || (!opt.pulses && !force) || !on_map() || paths_on()) return;
  int slot = 0; uint32_t oldest = 0xFFFFFFFF;
  for (int i = 0; i < MAX_PULSES; i++) {
    if (!M->pulses[i].on) { slot = i; oldest = 0; break; }
    if (M->pulses[i].t0 < oldest) { oldest = M->pulses[i].t0; slot = i; }
  }
  double a, b; ll_norm(lat, lon, a, b);
  M->pulses[slot] = { (float)a, (float)b, millis(), color, dur, size, true };
}

static void place_pulses() {
  if (!M) return;
  uint32_t now = millis();
  for (int i = 0; i < MAX_PULSES; i++) {
    Pulse& p = M->pulses[i]; lv_obj_t* o = M->pobj[i];
    if (!o) continue;
    uint32_t age = now - p.t0;
    if (!p.on || age >= p.dur) { p.on = false; lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN); continue; }
    int px, py; norm_to_px(p.nx, p.ny, px, py);
    float t = (float)age / p.dur;
    int d = 8 + (int)(t * p.size);
    lv_obj_set_size(o, d, d);
    lv_obj_set_pos(o, px - d / 2, py - d / 2);
    lv_obj_set_style_border_color(o, C(p.color), 0);
    lv_obj_set_style_border_opa(o, (lv_opa_t)(255 * (1.0f - t)), 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
  }
}

static const Node* node_by_key(const uint8_t* key, int len) {
  if (!M) return nullptr;
  for (int i = 0; i < M->n_nodes; i++) if (memcmp(M->nodes[i].key, key, len) == 0) return &M->nodes[i];
  return nullptr;
}
static const Node* repeater_by_hash(const uint8_t* h, int hsz) {
  if (!M) return nullptr;
  for (int i = 0; i < M->n_nodes; i++)
    if ((M->nodes[i].type == ADV_TYPE_REPEATER || M->nodes[i].type == ADV_TYPE_ROOM) && memcmp(M->nodes[i].key, h, hsz) == 0) return &M->nodes[i];
  return nullptr;
}
static bool pulse_at_node(const uint8_t* key6, uint32_t color) {
  const Node* nd = node_by_key(key6, 6);
  if (nd) { pulse_at(nd->lat / 1e6, nd->lon / 1e6, color); return true; }
  double la, lo;
  if (my_position(la, lo)) { pulse_at(la, lo, color, 30); return true; }
  return false;
}
static void pulse_at_me(uint32_t color, uint8_t size = 44) {
  double la, lo;
  if (my_position(la, lo)) pulse_at(la, lo, color, size);
}

// every packet heard (from the uplink's capture tap): kept small here, resolved to positions in the UI loop
static void raw_listener(const uint8_t* raw, size_t len, int8_t snr4) {
  (void)snr4;
  if (!M || len < 2 || len > 255) return;
  mesh::Packet pk;
  if (!pk.readFrom(raw, (uint8_t)len)) return;
  RawEv ev = {};
  ev.type = pk.getPayloadType();
  ev.hops = pk.getPathHashCount(); ev.hsz = pk.getPathHashSize();
  if (ev.hsz > 3) ev.hsz = 3;
  if (pk.isRouteFlood() && ev.hops > 0) memcpy(ev.last, &pk.path[(ev.hops - 1) * pk.getPathHashSize()], ev.hsz);
  else ev.hops = 0;   // direct: the path is the route ahead, not who sent it to us
  if (ev.type == PAYLOAD_TYPE_ADVERT && pk.payload_len > PUB_KEY_SIZE + 4 + SIGNATURE_SIZE) {
    int off = PUB_KEY_SIZE + 4 + SIGNATURE_SIZE;
    AdvertDataParser ap(&pk.payload[off], pk.payload_len - off);
    if (ap.isValid() && ap.hasLatLon() && (ap.getIntLat() || ap.getIntLon())) { ev.adv = true; ev.alat = ap.getIntLat(); ev.alon = ap.getIntLon(); }
  }
  portENTER_CRITICAL(&raw_mux);
  M->raw[raw_w % RAW_RING] = ev; raw_w++;
  portEXIT_CRITICAL(&raw_mux);
}

static uint32_t raw_color(uint8_t type) {
  switch (type) {
    case PAYLOAD_TYPE_ADVERT: return C_BEACON;
    case PAYLOAD_TYPE_GRP_TXT: case PAYLOAD_TYPE_GRP_DATA: return C_CHAN;
    case PAYLOAD_TYPE_ACK: return C_ACK;
    case PAYLOAD_TYPE_TXT_MSG: case PAYLOAD_TYPE_REQ: case PAYLOAD_TYPE_RESPONSE: case PAYLOAD_TYPE_PATH: return C_CHAT;
    default: return C_MUTED;
  }
}

static uint32_t last_msg_id = 0;
struct OutTrack { uint32_t id; uint8_t status; };
static OutTrack out_track[12];

static void pulses_poll(bool visible) {
  if (!M) return;
  // packets heard
  while (raw_r != raw_w) {
    if (raw_w - raw_r > RAW_RING) raw_r = raw_w - RAW_RING;   // fell behind: keep the newest
    RawEv ev;
    portENTER_CRITICAL(&raw_mux); ev = M->raw[raw_r % RAW_RING]; portEXIT_CRITICAL(&raw_mux);
    raw_r++;
    if (!visible) continue;
    uint32_t col = raw_color(ev.type);
    bool shown = false;
    if (ev.adv) { pulse_at(ev.alat / 1e6, ev.alon / 1e6, col); shown = true; }
    if (ev.hops > 0) {
      const Node* rp = repeater_by_hash(ev.last, ev.hsz);
      if (rp) { pulse_at(rp->lat / 1e6, rp->lon / 1e6, ev.adv ? C_MUTED : col, ev.adv ? 28 : 44); shown = true; }
    }
    if (!shown) pulse_at_me(col, 26);   // heard, but the sender's position is unknown: a small ring on you
    pulse_raw_n++;
  }
  // messages: sent, received, delivered (ACK), channel
  int n = T->messageCount();
  if (n == 0) return;
  static uint32_t store = 0;
  if (store != T->storeId()) {   // the phone's messages were added and all ids are new: none of them is news here
    store = T->storeId();
    if (last_msg_id) last_msg_id = T->message(n - 1)->id;
    for (auto& t : out_track) t.id = T->idNow(t.id);
  }
  if (last_msg_id == 0) { const MSMessage* m = T->message(n - 1); last_msg_id = m ? m->id : 1; }
  int first = n - 1;
  while (first > 0) { const MSMessage* m = T->message(first - 1); if (!m || m->id <= last_msg_id) break; first--; }
  for (int i = first; i < n; i++) {
    const MSMessage* m = T->message(i);
    if (!m || m->id <= last_msg_id) continue;
    last_msg_id = m->id;
    if (!visible) continue;
    pulse_msg_n++;
    switch (m->kind) {
      case MK_DM_OUT: case MK_CH_OUT: case MK_CLI_OUT: pulse_at_me(C_ACCENT); break;
      case MK_DM_IN: case MK_ROOM_IN: case MK_CLI_IN: pulse_at_node(m->key, C_CHAT); break;
      case MK_CH_IN: pulse_at_me(C_CHAN); break;
    }
  }
  // delivery: an outgoing DM turning "delivered" is its ACK arriving; a channel send "heard" is a repeat heard
  int from = n > 12 ? n - 12 : 0;
  for (int i = from; i < n; i++) {
    const MSMessage* m = T->message(i);
    if (!m || (m->kind != MK_DM_OUT && m->kind != MK_CH_OUT)) continue;
    OutTrack* t = nullptr;
    for (int j = 0; j < 12; j++) if (out_track[j].id == m->id) t = &out_track[j];
    if (!t) {
      int v = 0; for (int j = 1; j < 12; j++) if (out_track[j].id < out_track[v].id) v = j;
      out_track[v] = { m->id, m->status }; continue;
    }
    if (t->status == m->status) continue;
    if (visible && m->status == MS_DELIVERED && m->kind == MK_DM_OUT) pulse_at_node(m->key, C_ACK);
    else if (visible && m->status == MS_HEARD && t->status != MS_HEARD) pulse_at_me(C_CHAN, 30);
    t->status = m->status;
  }
}

// ------------------------------------------------------------------ card (tap on a marker)
static void card_close() { if (m_card) lv_obj_add_flag(m_card, LV_OBJ_FLAG_HIDDEN); card_kind = -1; }
static void card_btn_cb(lv_event_t* e) {
  int id = (int)(intptr_t) lv_event_get_user_data(e);
  if (id == 0) { card_close(); return; }
  if (id == 4) { pin_on = false; card_close(); map_layout(); return; }   // clear the pin
  ContactInfo* c = the_mesh.lookupContactByPubKey(card_key, card_kind == 1 ? 4 : 6);
  card_close();
  if (!c) { toast("Map", "That node is not in your contacts", -1); return; }
  if (id == 1) open_contact(c->id.pub_key);
  else if (id == 2) open_thread(0, c->id.pub_key, c->name);
  else if (id == 3) trace_contact(c->id.pub_key);
}

// " · 2.4 km NE" from you to a point (empty when you have no position)
static void dist_text(double lat, double lon, char* out, size_t n) {
  double la, lo; out[0] = 0;
  if (!my_position(la, lo)) return;
  double dy = (lat - la) * 111.2, dx = (lon - lo) * 111.2 * cos(la * M_PI / 180.0);
  double km = sqrt(dx * dx + dy * dy);
  if (km < 0.02) { snprintf(out, n, " · here"); return; }
  static const char* dirs[8] = { "N", "NE", "E", "SE", "S", "SW", "W", "NW" };
  double brg = atan2(dx, dy) * 180.0 / M_PI;
  if (brg < 0) brg += 360.0;
  const char* d = dirs[(int)floor((brg + 22.5) / 45.0) & 7];
  char ds[16]; fmt_dist_m(ds, sizeof(ds), km * 1000.0); snprintf(out, n, " · %s %s", ds, d);
}

// a node has a stored path (Trace goes out along it and back), and is a kind that answers a trace
static bool can_trace(const ContactInfo* c) {
  return c && c->out_path_len != 0xFF && (c->type == ADV_TYPE_REPEATER || c->type == ADV_TYPE_CHAT || c->type == ADV_TYPE_ROOM);
}

static void legend_close();
static void card_show(int kind, int idx) {
  if (!m_card || !M) return;
  legend_close();
  lv_obj_clean(m_card);
  card_kind = kind; card_idx = idx;
  char title[40], sub[140], age[12], dist[24];
  bool can_open = false, can_msg = false, can_tr = false, can_clear = false;
  uint32_t dot = C_TEXT;
  if (kind == 0) {
    if (idx < 0 || idx >= M->n_nodes) return;
    const Node& nd = M->nodes[idx];
    memcpy(card_key, nd.key, 6);
    fmt_age(age, sizeof(age), nd.lastmod);
    dist_text(nd.lat / 1e6, nd.lon / 1e6, dist, sizeof(dist));
    char hops[20];
    if (nd.hops == 0xFF) snprintf(hops, sizeof(hops), "path unknown"); else if (nd.hops == 0) snprintf(hops, sizeof(hops), "direct"); else snprintf(hops, sizeof(hops), "%d hop%s", nd.hops, nd.hops == 1 ? "" : "s");
    snprintf(title, sizeof(title), "%s", nd.name);
    snprintf(sub, sizeof(sub), "%s · heard %s ago · %s%s", type_name(nd.type), age, hops, dist);
    can_open = true; can_msg = nd.type == ADV_TYPE_CHAT || nd.type == ADV_TYPE_ROOM;
    can_tr = can_trace(the_mesh.lookupContactByPubKey(nd.key, 6));
    dot = nd.type == ADV_TYPE_REPEATER ? C_BEACON : nd.type == ADV_TYPE_ROOM ? C_ROOM : nd.type == ADV_TYPE_SENSOR ? C_SENSOR : C_CHAT;
  } else if (kind == 2) {   // you
    double la, lo;
    if (!my_position(la, lo)) return;
    LocationProvider* lp = T->sensors() ? T->sensors()->getLocationProvider() : nullptr;
    snprintf(title, sizeof(title), "%s (you)", T->prefs()->node_name);
    snprintf(sub, sizeof(sub), "%s · %.5f, %.5f", (const char*[]){ "Position", "GPS fix", "Last GPS fix", "Saved position", "Map pack area (no GPS fix yet)" }[my_position_source()], la, lo);
    dot = C_ACCENT;
  } else if (kind == 3) {   // the pin
    if (!pin_on) return;
    dist_text(pin_lat, pin_lon, dist, sizeof(dist));
    snprintf(title, sizeof(title), "%s", pin_label[0] ? pin_label : "Pinned point");
    snprintf(sub, sizeof(sub), "%.5f, %.5f%s", pin_lat, pin_lon, dist);
    can_clear = true;
    dot = C_DANGER;
  } else {
    if (idx < 0 || idx >= MSMapNet::rptCount()) return;
    const MSMapNet::Rpt& r = MSMapNet::rpts()[idx];
    memset(card_key, 0, 6); memcpy(card_key, r.key, 4);
    static const char* st[] = { "active", "quiet", "new", "stale", "" };
    if (r.heard) fmt_age(age, sizeof(age), r.heard); else strcpy(age, "?");
    dist_text(r.lat_e6 / 1e6, r.lon_e6 / 1e6, dist, sizeof(dist));
    snprintf(title, sizeof(title), "%s", r.name[0] ? r.name : "Repeater");
    snprintf(sub, sizeof(sub), "MeshSonar %s · %s · heard %s ago · %02X%02X%02X%02X%s", r.role ? "room" : "repeater", st[r.status > 4 ? 4 : r.status], age,
             r.key[0], r.key[1], r.key[2], r.key[3], dist);
    ContactInfo* rc = the_mesh.lookupContactByPubKey(r.key, 4);
    can_open = rc != nullptr; can_tr = can_trace(rc);
    dot = C_BEACON;
  }
  int W = lv_obj_get_width(m_card);
  lv_obj_t* d = box(m_card, 10, 10, dot, 5); lv_obj_set_pos(d, 10, 12);
  lv_obj_t* t = label(m_card, &ms_font_15b, C_TEXT, title);
  lv_obj_set_width(t, W - 70); lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP); lv_obj_set_pos(t, 26, 6);
  lv_point_t tt; lv_text_get_size(&tt, title, &ms_font_15b, 0, 0, W - 70, LV_TEXT_FLAG_NONE);
  int sy = 6 + tt.y + 3;   // a long name takes two lines, and the text below it starts after them
  if (sy < 28) sy = 28;
  lv_obj_t* s = label(m_card, &ms_font_11, C_MUTED, sub);
  lv_obj_set_width(s, W - 20); lv_label_set_long_mode(s, LV_LABEL_LONG_WRAP); lv_obj_set_pos(s, 10, sy);
#ifdef MS_TDECK_UI
  lv_obj_t* x = kit_icon_btn(m_card, LV_SYMBOL_CLOSE, K_PLAIN, card_btn_cb, (void*)0);
#else
  lv_obj_t* x = button(m_card, KEYSZ(34, 28), KEYSZ(30, 24), C_SURF_HI, C_TEXT, LV_SYMBOL_CLOSE, card_btn_cb, (void*)0);
#endif
  lv_obj_align(x, LV_ALIGN_TOP_RIGHT, -4, 4);
  // buttons share the card width (3 fit in portrait at 240 px); the card grows with the text, never past the map
  int nb = (can_open ? 1 : 0) + (can_msg ? 1 : 0) + (can_tr ? 1 : 0) + (can_clear ? 1 : 0);
  int bw = nb ? (W - 20 - (nb - 1) * 6) / nb : 0;
  if (bw > 96) bw = 96;
  bool narrow = bw < 90;   // no room for the icons
  int bx = 10;
  auto add_btn = [&](int id, const char* txt, bool primary) {
#ifdef MS_TDECK_UI
    static const char* const KN[] = { "", "Open", "Message", "Trace", "Clear" };
    lv_obj_t* b = kit_btn(m_card, bw, nullptr, KN[id], primary ? K_MAIN : K_NORMAL, card_btn_cb, (void*)(intptr_t)id); (void)txt;
#else
    lv_obj_t* b = button(m_card, bw, KEYSZ(32, 24), primary ? C_ACCENT : C_SURF_HI, primary ? C_ON_ACCENT : C_TEXT, txt, card_btn_cb, (void*)(intptr_t)id);
#endif
    lv_obj_align(b, LV_ALIGN_BOTTOM_LEFT, bx, -6); bx += bw + 6;
  };
  if (can_open) add_btn(1, "Open", false);
  if (can_tr) add_btn(3, narrow ? "Trace" : LV_SYMBOL_GPS " Trace", false);
  if (can_msg) add_btn(2, narrow ? "Message" : LV_SYMBOL_ENVELOPE " Message", true);
  if (can_clear) add_btn(4, narrow ? "Clear" : LV_SYMBOL_CLOSE " Clear pin", false);
  lv_point_t ts; lv_text_get_size(&ts, sub, &ms_font_11, 0, 0, W - 20, LV_TEXT_FLAG_NONE);   // wrapped height (the card is still hidden)
  int h = sy + ts.y + 6 + (nb ? KEYSZ(32, 24) + 8 : 0);
  if (h < 64) h = 64;
  if (h > MH - 12 - drive_bar_height()) h = MH - 12 - drive_bar_height();
  lv_obj_set_height(m_card, h);
  lv_obj_align(m_card, LV_ALIGN_BOTTOM_LEFT, 6, -6 - drive_bar_height() - 6);   // above the drive strip
  lv_obj_remove_flag(m_card, LV_OBJ_FLAG_HIDDEN);
  lv_obj_move_foreground(m_card);
}

static void mark_cb(lv_event_t* e) {
  if (m_drag > 10) return;   // that was a drag that ended on a marker
  int node = (int)(intptr_t) lv_event_get_user_data(e);
  m_last_click = 0;
  card_show(node >= 0 ? 0 : 2, node);
}

// nearest MeshSonar repeater under a tap (x, y in the view), -1 = none
static int rpt_hit(int x, int y) {
  if (!M || !RPTS_ON) return -1;
  double n = world_n(), left = view_left(), top = view_top();
  int best = -1, bd = 18 * 18;
  for (int i = 0; i < M->n_rpt_xy && i < MSMapNet::rptCount(); i++) {
    if (!RPT_SHOWN(MSMapNet::rpts()[i])) continue;
    int lift = mz < 10 ? 0 : MSMapLook::headLift(MSMapNet::rpts()[i].role ? MSMapLook::ROLE_ROOM : MSMapLook::ROLE_REPEATER, MSMapLook::scale());
    int px = (int)lround(M->rpt_xy[i].nx * n - left) - x, py = (int)lround(M->rpt_xy[i].ny * n - top) - lift - y;
    int d = px * px + py * py;
    if (d < bd) { bd = d; best = i; }
  }
  return best;
}

// ------------------------------------------------------------------ view input
static void map_view_cb(lv_event_t* e) {
  lv_event_code_t code = lv_event_get_code(e);
  lv_indev_t* in = lv_indev_active();
#ifdef MS_TDECK_UI
  if (code == LV_EVENT_PRESSED || code == LV_EVENT_PRESSING) map_used();
#endif
  if (code == LV_EVENT_PRESSED) { m_drag = 0; m_follow_dropped = false; }
  else if (code == LV_EVENT_PRESSING && in) {
    lv_point_t v; lv_indev_get_vect(in, &v);
    if (v.x || v.y) {
      mcx -= v.x; mcy -= v.y; m_drag += abs(v.x) + abs(v.y);
      if (opt.follow && m_drag > 10) { opt.follow = false; m_follow_dropped = true; style_follow_btn(); }
      map_layout();
    }
  } else if (code == LV_EVENT_RELEASED) {
    if (m_follow_dropped) { m_follow_dropped = false; opts_save(); }
    // panned far from where the markers were made: make them again for the new view
    if (fabs(mcx - m_marks_cx) > MW / 2 || fabs(mcy - m_marks_cy) > MH / 2) list_dirty = true;
  } else if (code == LV_EVENT_SHORT_CLICKED && in) {
    if (lv_event_get_target_obj(e) != m_view || m_drag > 10) return;   // marker taps bubble up here too
    if (m_legend) { legend_close(); m_last_click = 0; return; }
    lv_point_t p; lv_indev_get_point(in, &p);
    lv_area_t a; lv_obj_get_coords(m_view, &a);
    int x = p.x - a.x1, y = p.y - a.y1;
    uint32_t now = millis();
    if (now - m_last_click < 400) { map_zoom(+1, x, y); m_last_click = 0; return; }
    if (paths_on()) { m_last_click = paths_tap(x, y) ? 0 : now; return; }
    int h = rpt_hit(x, y);
    if (h >= 0) { card_show(1, h); m_last_click = 0; return; }
    if (card_kind >= 0) { card_close(); m_last_click = 0; return; }
    m_last_click = now;
  }
}

static void center_me(bool follow);
// a drive starts: follow the radio, at street level (zoom 14) unless the map is already closer
void map_follow_me() { if (mz < 14) map_set_zoom(14); center_me(true); }
static void center_me(bool follow) {
  double la, lo;
  if (my_position(la, lo)) {
    map_center_on(la, lo);
    if (follow != opt.follow) { opt.follow = follow; opts_save(); }
  } else {
    if (PACK.isOpen()) map_center_on(PACK.centerLat(), PACK.centerLon());
    if (follow) toast("Map", "No position yet: turn the GPS on under Tools, GPS", -1);
    opt.follow = false;
  }
  style_follow_btn();
  map_layout();
  list_dirty = true;
}

#ifdef MS_TDECK_UI
static void map_goto(double lat, double lon);
static void builtin_read(); static void src_apply(); static void pack_pick(uint32_t now, bool force);
#endif
static void opts_show();
static void map_btn_cb(lv_event_t* e) {
#ifdef MS_TDECK_UI
  map_used();
#endif
  int id = (int)(intptr_t) lv_event_get_user_data(e);
  if (id == 0) map_zoom(+1, MW / 2, view_mid());
  else if (id == 1) map_zoom(-1, MW / 2, view_mid());
  else if (id == 2) {   // locate: first tap centres and follows, a tap while following stops following (it never could)
    if (!opt.follow) center_me(true); else { opt.follow = false; opts_save(); }
    style_follow_btn();
  }
  else opts_show();
  map_update_chip();
}

// ------------------------------------------------------------------ options sheet
static void opts_fill();
static void opts_close(lv_event_t* e) { (void)e; lv_obj_add_flag(m_opts, LV_OBJ_FLAG_HIDDEN); release_pages(); }
void map_release() {
  if (!m_opts || !m_opts_list) return;
  if (!on_map()) lv_obj_add_flag(m_opts, LV_OBJ_FLAG_HIDDEN);
  if (lv_obj_has_flag(m_opts, LV_OBJ_FLAG_HIDDEN)) lv_obj_clean(m_opts_list);
}
static bool opt_look = false;   // the second page: icons, names and the rest
static void opt_cb(lv_event_t* e) {
  int id = (int)(intptr_t) lv_event_get_user_data(e);
  switch (id) {
    case 0: opt.online = !opt.online; reset_tiles(); map_set_zoom(mz); break;
    case 1: opt.markers = !opt.markers; break;
    case 2: opt.pulses = !opt.pulses; break;
    case 3: opt.coverage = !opt.coverage; break;
    case 4: opt.rpts = !opt.rpts; break;
    case 5: if (!opt.follow) { center_me(true); } else opt.follow = false; style_follow_btn(); break;
    case 10: opt_look = !opt_look; opts_fill(); lv_obj_scroll_to_y(m_opts_list, 0, LV_ANIM_OFF); return;
    case 8: opt.trail = !opt.trail; break;
    case 9: opt.places = !opt.places; reset_tiles(); break;
    // Icons and names (Map look): each row steps to the next choice
    case 20: MSMapLook::pickSet((MSMapLook::look.set + 1) % MSMapLook::SET_COUNT); break;
    case 21: MSMapLook::look.icon = (MSMapLook::look.icon + 1) % MSMapLook::SIZE_COUNT; break;
    case 22: MSMapLook::look.show = (MSMapLook::look.show + 1) % MSMapLook::SHOW_COUNT; break;
    case 23: MSMapLook::look.style = (MSMapLook::look.style + 1) % MSMapLook::STYLE_COUNT; break;
    case 24: MSMapLook::look.font = (MSMapLook::look.font + 1) % MSMapLook::FONT_COUNT; break;
    case 25: MSMapLook::look.ink = (MSMapLook::look.ink + 1) % MSMapLook::INK_COUNT; break;
    case 26: MSMapLook::look.name = (MSMapLook::look.name + 1) % 3; break;
    case 27: MSMapLook::reset(); break;
    default: return;
  }
  if (id >= 20) { MSMapLook::save(); refresh_map(); opts_fill(); return; }
  opts_save();
  list_dirty = true;
  map_layout();
  map_update_chip();
  opts_fill();
}

static void opts_fill() {
  if (!m_opts_list) return;
  lv_obj_clean(m_opts_list);
  char sub[120];
  auto row = [](int id, const char* tag, bool on, const char* title, const char* sub) {
    lv_obj_t* r = list_row(m_opts_list, tag, on ? C_ACCENT_CT : C_SURF_HI, on ? C_ON_ACCENT_CT : C_MUTED, title, sub, on ? "On" : "Off");
    lv_obj_add_event_cb(r, opt_cb, LV_EVENT_CLICKED, (void*)(intptr_t)id);
  };
  // region and data: Settings > MeshSonar
  lv_obj_t* lk = list_row(m_opts_list, opt_look ? LV_SYMBOL_LEFT : LV_SYMBOL_EDIT, C_SURF_HI, C_TEXT, opt_look ? "Layers" : "Look", opt_look ? "Back to what the map shows" : "Map, icons and names", nullptr);
  lv_obj_add_event_cb(lk, opt_cb, LV_EVENT_CLICKED, (void*)10);
  if (!opt_look) {
    row(3, "Cov", opt.coverage, "Coverage", "Green strong, red weak");
    row(4, "Rpt", opt.rpts, "Repeaters", "In your region");
    row(1, LV_SYMBOL_GPS, opt.markers, "Contacts", "Those with a position");
    int np = MSDrive::pointCount();
    MSDrive::State st = MSDrive::state();
    if (st == MSDrive::RUNNING) snprintf(sub, sizeof(sub), "%d points, this drive", np);
    else if (np > 0) snprintf(sub, sizeof(sub), "%d points, last drive", np);
    else snprintf(sub, sizeof(sub), "Route and pings");
    row(8, LV_SYMBOL_SHUFFLE, opt.trail, "Drive trail", sub);
#ifdef MS_NO_TOUCH
    row(5, LV_SYMBOL_LOOP, opt.follow, "Follow me", "Until you move the map");
#else
    row(5, LV_SYMBOL_LOOP, opt.follow, "Follow me", "Until you drag the map");
#endif
    lv_obj_move_to_index(lk, -1);   // last on this page, first on the other
    return;
  }
  if (PACK.isOpen()) snprintf(sub, sizeof(sub), "%s%s", PACK.name(), opt.online ? " + Wi-Fi" : " only");
  else snprintf(sub, sizeof(sub), "%s", !opt.online ? "Off, and no map pack loaded" : MSWifi::connected() ? "Over Wi-Fi" : "Needs Wi-Fi");
  row(0, LV_SYMBOL_IMAGE, opt.online, "Online map", sub);
  row(9, "Aa", opt.places, "Town names", "If the map has none");
  row(2, LV_SYMBOL_WIFI, opt.pulses, "Traffic pulses", "Rings as packets move");
  // Icons and names: the same choices as the Style tab on meshsonar.com and Layers > Appearance in the apps (tap to change)
  {
    using namespace MSMapLook;
    auto pick = [](int id, const char* tag, const char* title, const char* sub, const char* value) {
      lv_obj_t* r = list_row(m_opts_list, tag, C_SURF_HI, C_TEXT, title, sub, value);
      lv_obj_add_event_cb(r, opt_cb, LV_EVENT_CLICKED, (void*)(intptr_t)id);
    };
    pick(20, LV_SYMBOL_IMAGE, "Icons", setHint(look.set), setName(look.set));
    pick(21, "Sz", "Icon size", "S, M, L or XL", sizeName(look.icon));
    pick(22, "#", "Names", "Name, hash or both", showName(look.show));
    pick(23, "Aa", "Name style", look.style == STYLE_PILL ? "On a dark tag" : look.style == STYLE_OUTLINE ? "With a dark outline" : "Capitals with an outline", styleName(look.style));
    pick(24, "Ff", "Name font", "On the map", fontName(look.font));
    pick(25, "Cc", "Name color", "Status: the icon's color", inkName(look.ink));
    pick(26, "Tt", "Name size", "S, M or L", sizeName(look.name));
    pick(27, LV_SYMBOL_REFRESH, "Reset icon style", "Back to the first look", nullptr);
  }
}

#ifdef MS_TDECK_UI
// ------------------------------------------------------------------ layers: a sheet over the lower part of the map, which changes at once
enum { LY_COV = 0, LY_RPT, LY_ROOM, LY_CONTACT, LY_DRIVE, LY_LIVE, LY_TOWN, LY_SCALE, LY_FOLLOW, LY_LOOK, LY_PACKS, LY_FULL, LY_N };
static lv_obj_t* ly_t[LY_N]; static lv_obj_t* ly_src = nullptr;
static bool ly_on(int i) {
  switch (i) {
    case LY_COV: return opt.coverage; case LY_RPT: return opt.rpts; case LY_ROOM: return optt.rooms; case LY_CONTACT: return opt.markers;
    case LY_DRIVE: return opt.trail; case LY_LIVE: return opt.pulses; case LY_TOWN: return opt.places; case LY_SCALE: return optt.scale;
    case LY_FOLLOW: return opt.follow;
  }
  return false;
}
static void look_show();
static void ly_cb(lv_event_t* e) {
  int i = (int)(intptr_t)lv_event_get_user_data(e);
  switch (i) {
    case LY_COV: opt.coverage = !opt.coverage; break; case LY_RPT: opt.rpts = !opt.rpts; break; case LY_ROOM: optt.rooms = !optt.rooms; break;
    case LY_CONTACT: opt.markers = !opt.markers; break; case LY_DRIVE: opt.trail = !opt.trail; break; case LY_LIVE: opt.pulses = !opt.pulses; break;
    case LY_TOWN: opt.places = !opt.places; reset_tiles(); break; case LY_SCALE: optt.scale = !optt.scale; break;
    case LY_FOLLOW: if (!opt.follow) center_me(true); else opt.follow = false; style_follow_btn(); break;
    case LY_LOOK: look_show(); return;
    case LY_PACKS: kit_sheet_close(); showPage(P_PACKS); return;
    case LY_FULL: kit_sheet_close(); status_hide(!status_hidden()); return;
  }
  opts_save(); refresh_map();
  for (int k = 0; k <= LY_FOLLOW; k++) if (ly_t[k]) kit_btn_style(ly_t[k], ly_on(k) ? K_MAIN : K_NORMAL);
}
static void opts_show() {
  card_close(); legend_close();
  lv_obj_t* l = kit_sheet_open("Map layers", nullptr, 3 * (KIT_BTN_H + 4) + KIT_CHIP_H + 4, [] { for (auto& t : ly_t) t = nullptr; ly_src = nullptr; map_used(); });
  static const char* const N[LY_N] = { "Coverage", "Repeaters", "Rooms", "Contacts", "Drives", "Live traffic", "Towns", "Scale", "Follow", "Look", "Map packs", "Full screen" };
  int w = (kit_sheet_w() - 12) / 4;
  lv_obj_t* g = box(l, kit_sheet_w(), LV_SIZE_CONTENT, NONE); flex(g, LV_FLEX_FLOW_ROW_WRAP, 4, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
  for (int i = 0; i < LY_N; i++) ly_t[i] = kit_btn(g, w, nullptr, N[i], ly_on(i) ? K_MAIN : i >= LY_LOOK ? K_PLAIN : K_NORMAL, ly_cb, (void*)(intptr_t)i);
  lv_obj_set_style_bg_opa(lv_obj_get_parent(lv_obj_get_parent(l)), LV_OPA_TRANSP, 0);   // the map above stays as it is, to see what changes
  static const char* const S[3] = { "Automatic", "Offline", "Online" };
  ly_src = kit_chips(l, kit_sheet_w(), S, 3, optt.src, [](int i) {
    if (i == 2 && !MSWifi::connected()) toast("Online map", "Needs Wi-Fi. Offline until then", -1);
    optt.src = i; opt.online = i != 1; opts_save(); src_apply(); map_set_zoom(mz); map_layout();
    if (ly_src) kit_chips_set(ly_src, i);
  });
}
// how the map's icons and names look: each row steps to the next choice, the map above shows it
static lv_obj_t* lk_r[8]; static lv_obj_t* lk_l = nullptr;
static const char* look_value(int i) {
  using namespace MSMapLook;
  switch (i) { case 0: return setName(look.set); case 1: return sizeName(look.icon); case 2: return showName(look.show); case 3: return styleName(look.style);
               case 4: return fontName(look.font); case 5: return inkName(look.ink); case 6: return sizeName(look.name); }
  return "";
}
static void look_cb(lv_event_t* e) {
  using namespace MSMapLook;
  switch ((int)(intptr_t)lv_event_get_user_data(e)) {
    case 0: pickSet((look.set + 1) % SET_COUNT); break; case 1: look.icon = (look.icon + 1) % SIZE_COUNT; break; case 2: look.show = (look.show + 1) % SHOW_COUNT; break;
    case 3: look.style = (look.style + 1) % STYLE_COUNT; break; case 4: look.font = (look.font + 1) % FONT_COUNT; break; case 5: look.ink = (look.ink + 1) % INK_COUNT; break;
    case 6: look.name = (look.name + 1) % 3; break; case 7: reset(); break;
  }
  save(); refresh_map();
  if (lk_l) for (int i = 0; i < 7; i++) lbl_set(kit_row_right(lk_r[i]), look_value(i));
}
static void look_show() {
  lk_l = kit_sheet_open("Look", nullptr, 3 * (kit_row_h() + 4), [] { lk_l = nullptr; });
  static const char* const N[8] = { "Icons", "Icon size", "Names", "Name style", "Name font", "Name color", "Name size", "Back to the first look" };
  for (int i = 0; i < 8; i++) lk_r[i] = kit_row(lk_l, nullptr, C_TEXT, N[i], nullptr, i < 7 ? look_value(i) : nullptr, look_cb, (void*)(intptr_t)i);
}
#else
static void opts_show() {
  if (!m_opts) return;
  card_close();
  legend_close();
  opt_look = false;
  opts_fill();
  lv_obj_remove_flag(m_opts, LV_OBJ_FLAG_HIDDEN);
  lv_obj_move_foreground(m_opts);
}
#endif

// ------------------------------------------------------------------ legend (tap the chip)
// Made on the first tap and deleted on close: it is rarely open, so its ~50 objects are not kept around.
static void legend_close() { if (m_legend) { lv_obj_delete_async(m_legend); m_legend = nullptr; } }
static void legend_cb(lv_event_t* e) { (void)e; legend_close(); }
enum Sw { SW_ME, SW_DOT, SW_SQ, SW_OUTLINE, SW_CELL, SW_PING, SW_LINE, SW_SYM };
// SW_SYM: the node symbol in the person's icon set, small; its colour value packs role << 8 | status << 4 | ring
static uint32_t sym(uint8_t role, uint8_t st, uint8_t ring) { return ((uint32_t)role << 8) | ((uint32_t)st << 4) | ring; }
static void sym_draw_cb(lv_event_t* e) {
  lv_obj_t* o = (lv_obj_t*) lv_event_get_target(e);
  uint32_t v = (uint32_t)(uintptr_t) lv_event_get_user_data(e);
  lv_area_t a; lv_obj_get_coords(o, &a);
  uint8_t role = (v >> 8) & 0xFF;
  float sc = 0.4f;
  int cx = (a.x1 + a.x2) / 2, cy = (a.y1 + a.y2) / 2;
  MSMapLook::drawSymbol(lv_event_get_layer(e), cx, MSMapLook::headLift(role, sc) ? a.y2 : cy, role, (v >> 4) & 0xF, v & 0xF, sc);
}
static void legend_item(lv_obj_t* parent, int x, int y, int w, Sw kind, uint32_t col, const char* letter, const char* text) {
  lv_obj_t* sw = nullptr;
  switch (kind) {
    case SW_ME: sw = box(parent, 12, 12, col, 6); lv_obj_set_style_border_color(sw, C(C_TEXT), 0); lv_obj_set_style_border_width(sw, 2, 0); break;
    case SW_DOT: sw = box(parent, 11, 11, col, 6); break;
    case SW_SQ: sw = box(parent, 12, 12, col, 3); break;
    case SW_OUTLINE: sw = box(parent, 11, 11, C_BG, 2); lv_obj_set_style_border_color(sw, C(col), 0); lv_obj_set_style_border_width(sw, 2, 0); break;
    case SW_CELL: sw = box(parent, 12, 12, col, 2); lv_obj_set_style_bg_opa(sw, LV_OPA_60, 0); break;
    case SW_PING: sw = box(parent, 8, 8, col, 4); lv_obj_set_style_border_color(sw, C(C_BG), 0); lv_obj_set_style_border_width(sw, 1, 0); break;
    case SW_LINE: sw = box(parent, 14, 2, col, 1); break;
    case SW_SYM: sw = box(parent, 18, 20, NONE); lv_obj_add_event_cb(sw, sym_draw_cb, LV_EVENT_DRAW_MAIN_END, (void*)(uintptr_t)col); break;
  }
  lv_obj_set_pos(sw, x + 7 - lv_obj_get_style_width(sw, 0) / 2, y + 7 - lv_obj_get_style_height(sw, 0) / 2);
  if (letter) { lv_obj_t* l = label(sw, &ms_font_11, C_BG, letter); lv_obj_center(l); }
  lv_obj_t* t = label(parent, &ms_font_11, C_TEXT, text);
  lv_obj_set_width(t, w - 18); lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
  lv_obj_set_pos(t, x + 18, y);
}
static void legend_show() {
  if (m_legend || !m_page) return;
  card_close();
  int W = MW - 12 - map_btn_room();
  m_legend = card(m_host, W, 40);
  lv_obj_set_style_bg_color(m_legend, C(C_SURF_HI), 0);
  lv_obj_set_pos(m_legend, 6, 6);
  lv_obj_add_flag(m_legend, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(m_legend, legend_cb, LV_EVENT_CLICKED, nullptr);
  int rh = lv_font_get_line_height(&ms_font_11) + 2, cw = (W - 16) / 2, y = 6;
  struct It { Sw k; uint32_t c; const char* letter; const char* text; };
  auto section = [&](const char* head, const It* it, int n) {
    lv_obj_t* h = label(m_legend, &ms_font_11, C_MUTED, head); lv_obj_set_pos(h, 8, y); y += rh;
    for (int i = 0; i < n; i++) { legend_item(m_legend, 8 + (i & 1) * cw, y, cw, it[i].k, it[i].c, it[i].letter, it[i].text); if (i & 1 || i == n - 1) y += rh; }
  };
  using namespace MSMapLook;
  int rh0 = rh; rh = rh0 > 18 ? rh0 : 18;   // room for the symbols
  const It marks[] = { { SW_ME, C_ACCENT, nullptr, "You" }, { SW_SYM, sym(ROLE_COMPANION, ST_PLAIN, RING_SOLID), nullptr, "Companion" },
                       { SW_SYM, sym(ROLE_REPEATER, ST_ACTIVE, RING_SOLID), nullptr, "Repeater, heard today" },
                       { SW_SYM, sym(ROLE_REPEATER, ST_DEGRADED, RING_DASHED), nullptr, "Heard this week" },
                       { SW_SYM, sym(ROLE_REPEATER, ST_SILENT, RING_NONE), nullptr, "Older" }, { SW_SYM, sym(ROLE_ROOM, ST_ACTIVE, RING_SOLID), nullptr, "Room" },
                       { SW_SYM, sym(ROLE_SENSOR, ST_PLAIN, RING_SOLID), nullptr, "Sensor" }, { SW_ME, C_DANGER, nullptr, "Pinned point" } };
  const It sonar[] = { { SW_SYM, sym(ROLE_REPEATER, ST_ACTIVE, RING_SOLID), nullptr, "Active repeater" }, { SW_SYM, sym(ROLE_REPEATER, ST_DEGRADED, RING_DASHED), nullptr, "Quiet repeater" },
                       { SW_SYM, sym(ROLE_REPEATER, ST_SILENT, RING_NONE), nullptr, "Stale repeater" } };
  It cov[MSTheme::COV_BANDS];   // strongest first, then the two that are not a strength, as in the site's legend
  static const uint8_t ORDER[MSTheme::COV_BANDS] = { 5, 4, 3, 2, 1, 0, 6 };
  for (int i = 0; i < MSTheme::COV_BANDS; i++) cov[i] = { SW_CELL, MSTheme::cov_color(theme_id, ORDER[i]), nullptr, MSTheme::cov_name(ORDER[i]) };
  const It drive[] = { { SW_PING, C_HEARD, nullptr, "Ping heard" }, { SW_PING, C_DANGER, nullptr, "Not heard" },
                              { SW_PING, C_BEACON, nullptr, "Waiting" }, { SW_LINE, C_ACCENT, nullptr, "Route" } };
  section("Contacts (" MS_TAP_L " one for details)", marks, 8);
  section("MeshSonar repeaters", sonar, 3);
  section("MeshSonar coverage", cov, MSTheme::COV_BANDS);
  section("Drive pings", drive, 4);
  int h = y + 6, maxh = MH - 12;
  lv_obj_set_height(m_legend, h < maxh ? h : maxh);
  if (h > maxh) lv_obj_add_flag(m_legend, LV_OBJ_FLAG_SCROLLABLE);   // large text: scroll rather than run off the map
  lv_obj_move_foreground(m_legend);
}
static void chip_cb(lv_event_t* e) { (void)e; if (m_legend) legend_close(); else legend_show(); }
static void pin_cb(lv_event_t* e) { (void)e; if (m_drag > 10) return; m_last_click = 0; card_show(3, 0); }

// ------------------------------------------------------------------ build / refresh
void build_map() {
  lv_obj_t* p = m_page = pages[P_MAP] = make_page(false);
  mem_ok();
  if (M) { M->n_marks = 0; for (int i = 0; i < MAX_PULSES; i++) M->pobj[i] = nullptr; }
  lv_obj_set_style_bg_color(p, C(MSTheme::map_bg(theme_id)), 0);
  MW = SW; MH = CH();
  m_host = box(p, MW, MH, MSTheme::map_bg(theme_id));
  lv_obj_remove_flag(m_host, LV_OBJ_FLAG_SCROLLABLE);
  m_view = box(m_host, MW, MH, MSTheme::map_bg(theme_id));
  m_fb_dirty = true;   // a theme change rebuilds the screens: redraw the tiles in the new colours
  lv_obj_add_flag(m_view, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(m_view, map_view_cb, LV_EVENT_ALL, nullptr);
  m_fb_img = lv_image_create(m_view);
  lv_obj_remove_flag(m_fb_img, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_pos(m_fb_img, 0, 0);
  m_fb_dirty = true;
  m_ovl = box(m_view, MW, MH, NONE);
  lv_obj_add_event_cb(m_ovl, ovl_draw_cb, LV_EVENT_DRAW_MAIN, nullptr);
  m_pulse_layer = box(m_view, MW, MH, NONE);
  if (M) for (int i = 0; i < MAX_PULSES; i++) {
    lv_obj_t* o = box(m_pulse_layer, 10, 10, NONE, LV_RADIUS_CIRCLE);
    lv_obj_set_style_border_width(o, 2, 0);
    lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    M->pobj[i] = o;
  }
  m_marks = box(m_view, MW, MH, NONE);
  // the pin for map_show_point(): one object, above the markers
  m_pin = box(m_view, 30, 30, NONE);
  lv_obj_add_flag(m_pin, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_flag(m_pin, LV_OBJ_FLAG_EVENT_BUBBLE);
  lv_obj_add_event_cb(m_pin, pin_cb, LV_EVENT_CLICKED, nullptr);
  { lv_obj_t* d = box(m_pin, 16, 16, C_DANGER, 8); lv_obj_set_style_border_color(d, C(C_TEXT), 0); lv_obj_set_style_border_width(d, 3, 0); lv_obj_center(d); }
  lv_obj_add_flag(m_pin, LV_OBJ_FLAG_HIDDEN);
  m_legend = nullptr; m_chip_txt[0] = 0; m_scale_px = -1;   // a rebuild (font size, rotation) made new objects
  m_chip = label(m_host, &ms_font_11, C_TEXT, "Map");
  lv_obj_set_style_bg_color(m_chip, C(C_SURF), 0);
  lv_obj_set_style_bg_opa(m_chip, LV_OPA_80, 0);
  lv_obj_set_style_pad_hor(m_chip, 8, 0);
  lv_obj_set_style_pad_ver(m_chip, 3, 0);
  lv_obj_set_style_radius(m_chip, 10, 0);
  lv_label_set_long_mode(m_chip, LV_LABEL_LONG_DOT);   // width and height are set from the text in map_update_chip()
  lv_obj_set_pos(m_chip, 6, 6);
  lv_obj_add_flag(m_chip, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_ext_click_area(m_chip, 6);
  lv_obj_add_event_cb(m_chip, chip_cb, LV_EVENT_CLICKED, nullptr);
  lv_obj_add_flag(m_chip, LV_OBJ_FLAG_HIDDEN);   // the Drive map shows the place chip and the legend chip instead
  m_attr = label(m_host, &ms_font_11, C_MUTED, CREDIT);
  lv_obj_set_style_bg_color(m_attr, C(C_BG), 0);
  lv_obj_set_style_bg_opa(m_attr, LV_OPA_60, 0);
  lv_obj_set_style_pad_hor(m_attr, 3, 0);
  lv_obj_align(m_attr, LV_ALIGN_BOTTOM_LEFT, 2, -1 - drive_bar_height() - 8);
  // scale bar above the attribution: an open bracket whose width is set in map_update_scale()
  m_scale = box(m_host, 50, 6, NONE);
  lv_obj_set_style_border_color(m_scale, C(C_TEXT), 0);
  lv_obj_set_style_border_width(m_scale, 2, 0);
  lv_obj_set_style_border_side(m_scale, (lv_border_side_t)(LV_BORDER_SIDE_LEFT | LV_BORDER_SIDE_RIGHT | LV_BORDER_SIDE_BOTTOM), 0);
  lv_obj_align(m_scale, LV_ALIGN_BOTTOM_LEFT, 6, -18 - drive_bar_height() - 8);
  m_scale_lbl = label(m_host, &ms_font_11, C_TEXT, "");
  lv_obj_set_style_bg_color(m_scale_lbl, C(C_BG), 0);
  lv_obj_set_style_bg_opa(m_scale_lbl, LV_OPA_60, 0);
  lv_obj_set_style_pad_hor(m_scale_lbl, 3, 0);
  lv_obj_align(m_scale_lbl, LV_ALIGN_BOTTOM_LEFT, 10, -25 - drive_bar_height() - 8);
  #ifdef MS_TDECK_UI
  static const char* syms[4] = { LV_SYMBOL_PLUS, LV_SYMBOL_MINUS, LV_SYMBOL_GPS, LV_SYMBOL_LIST };
#else
  static const char* syms[4] = { LV_SYMBOL_PLUS, LV_SYMBOL_MINUS, LV_SYMBOL_GPS, LV_SYMBOL_SETTINGS };
#endif
  for (int i = 0; i < 4; i++) {
    lv_obj_t* b = m_btn[i] = button(m_host, 40, 40, C_SURF, C_TEXT, syms[i], map_btn_cb, (void*)(intptr_t)i);
    lv_obj_set_style_border_color(b, C(C_OUTLINE_V), 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_radius(b, 10, 0);
  }
  map_place_buttons();
  // card: above the nav bar, left of the buttons in landscape
  int cw = MW - 12 - map_btn_room();
  m_card = card(m_host, cw, 104);
  lv_obj_set_style_bg_color(m_card, C(C_SURF_HI), 0);
  lv_obj_align(m_card, LV_ALIGN_BOTTOM_LEFT, 6, -6 - drive_bar_height() - 6);   // above the drive strip
  lv_obj_add_flag(m_card, LV_OBJ_FLAG_CLICKABLE);   // taps on the card stay on the card
  lv_obj_add_flag(m_card, LV_OBJ_FLAG_HIDDEN);
  card_kind = -1;
#ifndef MS_TDECK_UI
  drive_ui_build(p);
#endif
  // Drive tab: control strip and sheet over the map
  // options sheet: the whole page
  m_opts = box(p, SW, CH(), C_BG);
  lv_obj_add_flag(m_opts, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_t* hdr = box(m_opts, SW, 34, C_SURF);
  lv_obj_t* hb = button(hdr, KEYSZ(44, 32), KEYSZ(34, 28), C_SURF, C_TEXT, LV_SYMBOL_LEFT, opts_close, nullptr);
  lv_obj_align(hb, LV_ALIGN_LEFT_MID, 0, 0);
  reach_later(m_opts, hb);
  lv_obj_t* ht = label(hdr, &ms_font_15b, C_TEXT, "Map layers"); lv_obj_align(ht, LV_ALIGN_LEFT_MID, 50, 0);
  m_opts_list = scroll_list(m_opts, SW, CH() - 34);
  lv_obj_set_pos(m_opts_list, 0, 34);
  lv_obj_add_flag(m_opts, LV_OBJ_FLAG_HIDDEN);

  if (!m_init) {
    opts_load();
#ifdef MS_TDECK_UI
    builtin_read(); src_apply();
#else
    PACK.open();
#endif
    MSUplink::addRawListener(raw_listener);
    if (!MSMapNet::region()[0]) {
      char r[8]; const char* ia = MSUplink::iata(); int o = 0;
      for (; ia[o] && o < 7; o++) r[o] = tolower(ia[o]);
      r[o] = 0;
      if (r[0]) MSMapNet::setRegion(r);
    }
    MSMapNet::loadCache();
    double la, lo;
    mz = PACK.isOpen() ? PACK.defaultZoom() : 12;
    if (my_position(la, lo)) map_center_on(la, lo);
    else if (PACK.isOpen()) map_center_on(PACK.centerLat(), PACK.centerLon());
    else map_center_on(40.08, -82.95);
    m_init = true;
  }
  m_marks_z = -1;
  style_follow_btn();
  map_update_chip();
  map_update_scale();
  paths_build();
}

static void make_marker(int node, double nx, double ny) {
  (void)nx; (void)ny;
  Mark& mk = M->marks[M->n_marks++];
  mk.node = node; mk.lbl = nullptr;
  mk.o = box(m_marks, 30, 30, NONE);
  lv_obj_add_flag(mk.o, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_ext_click_area(mk.o, 7);   // 44 px to tap (2.1.0)
#ifdef MS_KEY_NAV
  lv_obj_add_flag(mk.o, KEY_SKIP);      // OK opens the one nearest the middle (map_key)
#endif
  lv_obj_add_flag(mk.o, LV_OBJ_FLAG_EVENT_BUBBLE);   // drags that start on a marker still pan the map
  lv_obj_add_event_cb(mk.o, mark_cb, LV_EVENT_CLICKED, (void*)(intptr_t)node);
  if (node < 0) {   // you
    lv_obj_t* d = box(mk.o, KEYSZ(18, 14), KEYSZ(18, 14), C_ACCENT, 9);
    lv_obj_set_style_border_color(d, C(C_TEXT), 0); lv_obj_set_style_border_width(d, KEYSZ(3, 2), 0);
    lv_obj_center(d);
    return;
  }
  // the symbol and the name are drawn in the overlay in the person's Map look; this object is the tap target over the head
  const Node& nd = M->nodes[node];
  uint8_t role = node_role(nd.type);
  int side = 2 * MSMapLook::headRadius(role, MSMapLook::scale()) + 8;
  if (side < 24) side = 24;
  lv_obj_set_size(mk.o, side, side);
  lv_obj_set_ext_click_area(mk.o, side >= 36 ? 4 : (44 - side) / 2);   // 44 px to tap (2.1.0)
}

#ifdef MS_KEY_NAV
// ------------------------------------------------------------------ the map with keys
// Arrows move the map a quarter of the screen, + and - (or i and o) zoom, c centers on the radio, l opens the layers. OK
// opens the contact, repeater or path nearest the cross in the middle; with nothing there, or with the menu key, the
// arrows go to the buttons, and Back returns to the map.
#ifndef MS_TDECK_UI
static bool mk_btns = false;
#endif
static lv_obj_t* mk_cross = nullptr;
bool map_key_view() {
  if (!on_map()) { mk_btns = false; return false; }
  lv_area_t a; lv_obj_get_coords(m_view, &a);
  bool open = false;
  for (lv_obj_t* o = focus_at(a.x1 + MW / 2 + 1, a.y1 + view_mid() + 1); o; o = lv_obj_get_parent(o)) if (o == m_view) open = true;
  if (!open || m_legend) mk_btns = true;        // a sheet or another tab: when it goes, the outline is still on the buttons
  bool on = open && !mk_btns && focus_on();
  if (on && !mk_cross) {
    mk_cross = box(m_host, 19, 19, NONE);
    for (int i = 0; i < 2; i++) { lv_obj_t* l = box(mk_cross, i ? 3 : 19, i ? 19 : 3, C_ACCENT); lv_obj_center(l); lv_obj_set_style_border_width(l, 1, 0); lv_obj_set_style_border_color(l, C(C_BG), 0); }
    lv_obj_add_event_cb(mk_cross, [](lv_event_t*) { mk_cross = nullptr; }, LV_EVENT_DELETE, nullptr);
  }
  if (mk_cross) {
    if (on) { lv_obj_set_pos(mk_cross, MW / 2 - 9, view_mid() - 9); lv_obj_remove_flag(mk_cross, LV_OBJ_FLAG_HIDDEN); }
    else lv_obj_add_flag(mk_cross, LV_OBJ_FLAG_HIDDEN);
  }
  return on;
}
static void map_move(int dx, int dy) {
  mcx += dx; mcy += dy;
  if (opt.follow) { opt.follow = false; style_follow_btn(); opts_save(); }
  map_layout();
  if (fabs(mcx - m_marks_cx) > MW / 2 || fabs(mcy - m_marks_cy) > MH / 2) list_dirty = true;
}
static bool map_open_middle() {
  int x = MW / 2, y = view_mid();
  if (paths_on()) return paths_tap(x, y);
  lv_obj_t* best = nullptr; int bd = 34 * 34;
  auto near_to = [&](lv_obj_t* o) {
    if (!o || lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return;
    int px = lv_obj_get_x(o) + lv_obj_get_width(o) / 2 - x, py = lv_obj_get_y(o) + lv_obj_get_height(o) / 2 - y, d = px * px + py * py;
    if (d < bd) { bd = d; best = o; }
  };
  if (M) for (int i = 0; i < M->n_marks; i++) near_to(M->marks[i].o);
  near_to(m_pin);
  if (best) { m_drag = 0; lv_obj_send_event(best, LV_EVENT_CLICKED, nullptr); return true; }
  for (int r = 0; r <= 30; r += 15) for (int i = 0; i < 8; i++) {   // the MeshSonar repeaters are drawn, not objects
    int h = rpt_hit(x + r * (i % 4 == 0 ? 1 : i % 4 == 2 ? 0 : i % 2) * (i < 4 ? 1 : -1), y + r * (i % 4 == 0 ? 0 : 1) * (i < 4 ? 1 : -1));
    if (h >= 0) { card_show(1, h); return true; }
    if (!r) break;
  }
  return false;
}
bool map_key(uint8_t c) {
  if (!on_map()) return false;
#ifdef MS_TDECK_UI
  map_used(); map_fade(millis());
  if (on_drive() && drive_key(c)) return true;
#endif
  bool was = focus_on(), view = map_key_view();
  if (!was) { focus_key(K_UP); view = map_key_view(); if (view && c >= 0x80) return true; }   // the first key shows the cross
  if (!view) {
    if (c == K_BACK && m_legend) { legend_close(); mk_btns = false; return true; }
    if (c == K_BACK && !lv_obj_has_flag(m_card, LV_OBJ_FLAG_HIDDEN) && lv_obj_has_flag(m_opts, LV_OBJ_FLAG_HIDDEN)) { card_close(); mk_btns = false; return true; }
    if (c == K_BACK && mk_btns && focus_at(RAIL + SW / 2, 18 + CH() / 2) && lv_obj_has_flag(m_opts, LV_OBJ_FLAG_HIDDEN)) {
      lv_area_t a; lv_obj_get_coords(m_view, &a);
      for (lv_obj_t* o = focus_at(a.x1 + MW / 2 + 1, a.y1 + view_mid() + 1); o; o = lv_obj_get_parent(o)) if (o == m_view) { card_close(); mk_btns = false; return true; }
    }
    return false;
  }
  switch (c) {
    case K_LEFT: map_move(-MW / 4, 0); return true;
    case K_RIGHT: map_move(MW / 4, 0); return true;
    case K_UP: map_move(0, -MH / 4); return true;
    case K_DOWN: map_move(0, MH / 4); return true;
    case '+': case '=': case 'i': case 'I': map_zoom(+1, MW / 2, view_mid()); map_update_chip(); return true;
    case '-': case '_': case 'o': case 'O': map_zoom(-1, MW / 2, view_mid()); map_update_chip(); return true;
    case 'c': case 'C': center_me(true); map_update_chip(); return true;
    case 'l': case 'L': opts_show(); return true;
#ifdef MS_TDECK_UI
    case 'f': case 'F': status_hide(!status_hidden()); return true;
#endif
    case K_OK: {
      bool got = map_open_middle(); mk_btns = true;
      if (got && !lv_obj_has_flag(m_card, LV_OBJ_FLAG_HIDDEN)) focus_first(m_card); else if (!got) focus_set(m_btn[0]);
      return true;
    }
    case K_MENU: mk_btns = true; focus_set(m_btn[0]); return true;
  }
  return false;   // Back leaves the page
}
#endif

void refresh_map() {
  if (!m_marks || !mem_ok()) { map_layout(); return; }
  // node table: every contact with a position (also used to place pulses); a newer advert gives a pulse
  int old_n = M->n_nodes;
  uint32_t* oldmod = M->oldmod; uint8_t (*oldkey)[3] = M->oldkey;
  for (int i = 0; i < old_n; i++) { oldmod[i] = M->nodes[i].lastmod; memcpy(oldkey[i], M->nodes[i].key, 3); }
  int nn = 0;
  ContactsIterator it = the_mesh.startContactsIterator();
  ContactInfo c;
  while (it.hasNext(&the_mesh, c) && nn < MAX_NODES) {
    if (c.gps_lat == 0 && c.gps_lon == 0) continue;
    Node& nd = M->nodes[nn++];
    memcpy(nd.key, c.id.pub_key, 6);
    nd.type = c.type; nd.hops = c.out_path_len == 0xFF ? 0xFF : (c.out_path_len & 63);
    nd.lat = c.gps_lat; nd.lon = c.gps_lon; nd.lastmod = c.lastmod;
    double a, b; ll_norm(c.gps_lat / 1e6, c.gps_lon / 1e6, a, b); nd.nx = (float)a; nd.ny = (float)b;
    strncpy(nd.name, c.name, sizeof(nd.name) - 1); nd.name[sizeof(nd.name) - 1] = 0;
    for (int j = 0; j < old_n; j++)
      if (memcmp(oldkey[j], nd.key, 3) == 0) { if (nd.lastmod > oldmod[j] && on_map()) pulse_at(nd.lat / 1e6, nd.lon / 1e6, C_BEACON); break; }
  }
  M->n_nodes = nn;

  // marker objects: only near the view (a screen around it), capped; you on top
  lv_obj_clean(m_marks);
  M->n_marks = 0;
  if (card_kind == 0) card_close();   // node indexes change
  if (MARKS_ON) {
    double n = world_n(), left = view_left() - MW, top = view_top() - MH;
    for (int i = 0; i < nn && M->n_marks < MAX_MARKS; i++) {
#ifdef MS_TDECK_UI
      if (!node_shown(M->nodes[i].type)) continue;
#endif
      double px = M->nodes[i].nx * n - left, py = M->nodes[i].ny * n - top;
      if (px < 0 || py < 0 || px > 3 * MW || py > 3 * MH) continue;
      make_marker(i, 0, 0);
    }
  }
  double la, lo;
  if (my_position(la, lo)) make_marker(-1, 0, 0);
  m_marks_cx = mcx; m_marks_cy = mcy; m_marks_z = mz;
  update_overlay_xy();
  update_drive_xy();
  map_layout();
  map_update_chip();
}

// ------------------------------------------------------------------ Drive page hooks
// the repeater hearing you now: the last two-way check's repeater (full key prefix) while it is under 3 minutes old,
// else the strongest repeater of the last ping; drawn as a dashed line when its position is known. true = changed.
static bool update_link() {
  bool on = false; float nx = 0, ny = 0;
  if (MSDrive::state() != MSDrive::IDLE && M) {
    MSDrive::Live lv; MSDrive::live(lv);
    uint8_t k[8]; int kn = 0;
    if (lv.tw_state == 1 && lv.tw_age_s < 180)
      for (const char* q = lv.tw_hex; q[0] && q[1] && kn < 8; q += 2) { char t[3] = { q[0], q[1], 0 }; k[kn++] = (uint8_t) strtoul(t, nullptr, 16); }
    const Node* nd = kn >= 6 ? node_by_key(k, 6) : nullptr;
    if (nd) { double a, b; ll_norm(nd->lat / 1e6, nd->lon / 1e6, a, b); nx = (float)a; ny = (float)b; on = true; }
    else if (kn >= 4) {
      const MSMapNet::Rpt* r = MSMapNet::rpts();
      for (int i = 0; i < MSMapNet::rptCount(); i++)
        if (memcmp(r[i].key, k, 4) == 0 && (r[i].lat_e6 || r[i].lon_e6)) { double a, b; ll_norm(r[i].lat_e6 / 1e6, r[i].lon_e6 / 1e6, a, b); nx = (float)a; ny = (float)b; on = true; break; }
    }
    if (!on) {
      MSDrive::LastEcho e[8]; int n = MSDrive::lastPing(e, 8);
      int best = -1;
      for (int i = 0; i < n; i++) if (best < 0 || e[i].snr4 > e[best].snr4) best = i;
      if (best >= 0) {
        uint8_t h[3]; int hn = 0;
        for (const char* q = e[best].hex; q[0] && q[1] && hn < 3; q += 2) { char t[3] = { q[0], q[1], 0 }; h[hn++] = (uint8_t) strtoul(t, nullptr, 16); }
        const Node* rn = hn ? repeater_by_hash(h, hn) : nullptr;
        if (rn) { double a, b; ll_norm(rn->lat / 1e6, rn->lon / 1e6, a, b); nx = (float)a; ny = (float)b; on = true; }
      }
    }
  }
  bool ch = on != m_link_on || (on && (nx != m_link_nx || ny != m_link_ny));
  m_link_on = on; m_link_nx = nx; m_link_ny = ny;
  return ch;
}

lv_obj_t* map_host() { return m_host; }
#ifdef MS_TDECK_UI
// One map view for the three map pages: it moves to the page that is shown, under everything else on it.
void map_attach(Page p) {
  if (!m_host || !pages[p]) return;
  bool moved = lv_obj_get_parent(m_host) != pages[p];
  if (moved) { legend_close(); card_close(); lv_obj_add_flag(m_opts, LV_OBJ_FLAG_HIDDEN); lv_obj_set_parent(m_host, pages[p]); lv_obj_set_parent(m_opts, pages[p]); }
  lv_obj_move_to_index(m_host, 0);
  if (p == P_MAP) lv_obj_remove_flag(m_host, LV_OBJ_FLAG_HIDDEN);
  if (p == P_MAP && !paths_on()) map_set_viewport(0, 0, DW, lv_obj_get_style_height(pages[p], 0));   // Drive and Analyze set their own
  if (moved) map_bottom_changed();
}
#endif
void map_opts_open() { opts_show(); }
// top edge of the scale's text, counted from the bottom of the map
int map_scale_top() { return 25 + drive_bar_height() + 8 + lv_font_get_line_height(&ms_font_11); }
// the Drive dock at the bottom of the map changed height: attribution, scale bar and the node card stay above it
void map_bottom_changed() {
  int b = drive_bar_height();
  map_align_buttons();
  if (m_attr) lv_obj_align(m_attr, LV_ALIGN_BOTTOM_LEFT, 2, -1 - b - 8);
  if (m_scale) lv_obj_align(m_scale, LV_ALIGN_BOTTOM_LEFT, 6, -18 - b - 8);
  if (m_scale_lbl) lv_obj_align(m_scale_lbl, LV_ALIGN_BOTTOM_LEFT, 10, -25 - b - 8);
  if (m_card && !lv_obj_has_flag(m_card, LV_OBJ_FLAG_HIDDEN)) {
    int h = lv_obj_get_height(m_card);
    if (h > MH - 12 - b) lv_obj_set_height(m_card, MH - 12 - b);
    lv_obj_align(m_card, LV_ALIGN_BOTTOM_LEFT, 6, -6 - b - 6);
  }
  if (m_init) map_layout();   // the centre moved with it
}
void map_set_viewport(int x, int y, int w, int h) {
  if (!m_host || w < 40 || h < 40) return;
  bool same = w == MW && h == MH;
  MW = w; MH = h;
  lv_obj_set_pos(m_host, x, y); lv_obj_set_size(m_host, w, h);
  lv_obj_set_size(m_view, w, h); lv_obj_set_size(m_ovl, w, h); lv_obj_set_size(m_pulse_layer, w, h); lv_obj_set_size(m_marks, w, h);
  map_place_buttons();
  if (m_card) lv_obj_set_width(m_card, MW - 12 - map_btn_room());
  if (same) return;
  m_chip_txt[0] = 0;
  m_fb_dirty = true; list_dirty = true;
  map_layout(); map_update_chip();
}
// the place nearest the map centre, for the Drive page's place chip ("" = none)
void map_center_place(char* out, size_t n) {
  out[0] = 0;
  double la, lo; world_to_ll(mcx, mcy, mz, la, lo);
  const char* nm; const char* stt; float km;
  if (MSPlaces::nearest(la, lo, &nm, &stt, &km) && nm) snprintf(out, n, "%s%s%s", nm, stt && *stt ? ", " : "", stt ? stt : "");
}

// ------------------------------------------------------------------ loop
#ifdef MS_TDECK_UI
// ------------------------------------------------------------------ which pack the map shows (MSMapLib)
static struct { bool ok; char name[25]; uint32_t bytes; double lat, lon; } bi = {};
static void builtin_read() {
  bi.ok = PACK.openBuiltIn();
  if (bi.ok) { snprintf(bi.name, sizeof(bi.name), "%s", PACK.name()); bi.bytes = PACK.bytes(); bi.lat = PACK.centerLat(); bi.lon = PACK.centerLon(); }
}
bool map_builtin(char* name, int n, uint32_t& bytes, double& lat, double& lon) { snprintf(name, n, "%s", bi.name); bytes = bi.bytes; lat = bi.lat; lon = bi.lon; return bi.ok; }
void map_pack_now(char* file, int n, bool& card) {   // "" = the one in the radio
  const char* p = PACK.isOpen() ? PACK.cardPath() : ""; const char* b = strrchr(p, '/');
  card = p[0] && PACK.isOpen(); snprintf(file, n, "%s", b ? b + 1 : "");
}
static void src_apply() { PACK.onlineFrom(optt.src == 2 && online_on() ? ONLINE_MIN_Z : 99); PACK.dropTiles(); reset_tiles(); }
static void pack_pick(uint32_t now, bool force) {
  static uint32_t last = 0, ver = 0; static char bad[40] = "";
  if (MSWeb::busy() || MSHandoff::mapBusy()) return;
  if (!force && ver == MSMapLib::version() && now - last < 5000) return;
  if (MSMapLib::scanning() && !force) return;
  last = now; if (ver != MSMapLib::version()) bad[0] = 0; ver = MSMapLib::version();
  double la = 0, lo = 0; bool have = my_position(la, lo) && my_position_source() != POS_MAP_PACK, card;
  char cur[40]; map_pack_now(cur, sizeof(cur), card);
  int w = MSMapLib::want(have, la, lo, MSMapNet::region(), cur, bi.ok, bi.lat, bi.lon);
  const MSMapLib::Pack* p = MSMapLib::pack(w);
  if (p && !strcmp(p->file, bad)) p = nullptr;       // that file did not open: not again until the list changes
  if (!force && PACK.isOpen() && !strcmp(p ? p->file : "", cur)) return;
  if (!force && !p && !bi.ok && !PACK.isOpen()) return;
  bool ok = false;
  if (p) { char path[72]; MSMapLib::path(w, path, sizeof(path)); ok = PACK.openCard(path); if (!ok) snprintf(bad, sizeof(bad), "%s", p->file); }
  if (!ok) PACK.openBuiltIn();
  src_apply(); list_dirty = true;
  if (on_map()) { map_set_zoom(mz); map_layout(); map_update_chip(); }
}
void map_show_area(double lat, double lon) { int z = mz; if (z > 12) z = 12; map_goto(lat, lon); map_set_zoom(z < map_min_zoom() ? map_min_zoom() : z); refresh_map(); }
#endif
void map_loop(uint32_t now) {
  if (MSWeb::busy() || MSHandoff::mapBusy()) PACK.close();   // never read tiles while the pack is being rewritten (Wi-Fi or Bluetooth)
#ifdef MS_TDECK_UI
  if (MSWeb::takePackChanged() | MSHandoff::takePackChanged()) { builtin_read(); pack_pick(now, true); }
  MSMapDl::loop(); MSMapLib::loop(now); region_cross_loop(now); pack_pick(now, false); packs_loop(now);
#else
  if (MSWeb::takePackChanged() | MSHandoff::takePackChanged()) { PACK.open(); reset_tiles(); list_dirty = true; }
#endif
  bool visible = on_map() && m_view && m_host && !lv_obj_has_flag(m_host, LV_OBJ_FLAG_HIDDEN);   // Drive: Live tab only
  drive_coverage_loop(now, on_drive());   // Drive sheet "Coverage now": listens while the Drive tab is open
  if (on_drive()) drive_ui_tick(false);
  if (fb_job_on && visible) fb_step();   // the tile frame buffer, a few tiles per pass

  // finished online tile: into the cache, then lay the view out again
  int z, x, y, r; const uint8_t* i4;
  if (MSMapNet::takeTile(z, x, y, r, i4)) {
    if (r == 1) {
      if (!PACK.putI4(z, x, y, i4)) MSMapNet::markMissing(z, x, y, 300000);   // no cache memory: stop asking for a while
      MSMapNet::releaseTile();
    }
    if (visible) { reset_tiles(); map_layout(); map_update_chip(); }
  }
  // Wi-Fi came or went: zoom limits and tile sources change
  bool on = online_on();
  if (on != m_was_online) {
    m_was_online = on;
#ifdef MS_TDECK_UI
    src_apply();
#endif
    reset_tiles();   // also when the map is not on screen: it redraws and asks for online tiles when it next shows
    if (visible) { map_set_zoom(mz); map_layout(); map_update_chip(); }
  }

  pulses_poll(visible);
  paths_loop();
#ifdef MS_TDECK_UI
  if (visible) map_fade(now);
#endif
  if (!visible) return;

  static uint32_t last_anim = 0, last_follow = 0, last_chip = 0, last_ovv = 0, last_auto = 0;
  if (now - last_anim > 40) {
    last_anim = now;
    bool any = false;
    if (M) for (int i = 0; i < MAX_PULSES; i++) any |= M->pulses[i].on;
    if (any) place_pulses();
  }
  // follow: centre on you every second, twice a second while a drive is running (at 50 km/h that is ~7 m a step,
  // so the trail's newest point stays under the "you" marker). Without follow, the "you" marker still moves.
  bool driving = MSDrive::state() == MSDrive::RUNNING;
  if (now - last_follow > (driving && opt.follow ? 500u : 1000u)) {
    last_follow = now;
    double la, lo, wx, wy;
    static double me_wx = 0, me_wy = 0; static int me_z = -1;
    if (my_position(la, lo)) {
      ll_to_world(la, lo, mz, wx, wy);
      if (opt.follow) {
        if (fabs(wx - mcx) > 2 || fabs(wy - mcy) > 2) { mcx = wx; mcy = wy; map_layout(); }
        if (fabs(mcx - m_marks_cx) > MW / 2 || fabs(mcy - m_marks_cy) > MH / 2) list_dirty = true;
      } else if (me_z != mz || fabs(wx - me_wx) > 2 || fabs(wy - me_wy) > 2) map_layout();
      me_wx = wx; me_wy = wy; me_z = mz;
    }
  }
  // drive trail: re-read the points when the drive engine says they changed (at most once a second)
  static uint32_t last_drv = 0;
  if (now - last_drv > 1000) {
    last_drv = now;
    bool ch = update_drive_xy() && opt.trail;
    if ((update_link() || ch) && m_ovl) lv_obj_invalidate(m_ovl);
  }
  // you, pulsing teal while a drive runs
  static uint32_t last_me = 0;
  if (driving && now - last_me > 1600) { last_me = now; double la, lo; if (my_position(la, lo)) pulse_at(la, lo, C_ACCENT, 26, 1400, true); }
  if (MSMapNet::overlayVersion() != last_ovv) {
    last_ovv = MSMapNet::overlayVersion();
    update_overlay_xy();
    if (m_ovl) lv_obj_invalidate(m_ovl);
    if (m_opts && !lv_obj_has_flag(m_opts, LV_OBJ_FLAG_HIDDEN)) opts_fill();
  }
  if (now - last_chip > 1000) { last_chip = now; map_update_chip(); }
  // MeshSonar overlays: on opening the map when the saved data is over 30 min old, then every 30 min
  if ((opt.coverage || opt.rpts) && MSWifi::connected() && !MSMapNet::overlayBusy() && now - last_auto > 5000) {
    last_auto = now;
    uint32_t fetched = MSMapNet::overlayFetchedAt(), rtc = rtc_clock.getCurrentTime();
    uint32_t age = fetched && rtc >= fetched ? rtc - fetched : 0xFFFFFFFF;
    uint32_t tried = MSMapNet::overlayLastTry();
    uint32_t wait = MSMapNet::overlayOk() ? 1800000UL : 300000UL;
    if (age > 1800 && (tried == 0 || now - tried > wait)) {
      double la, lo; world_to_ll(mcx, mcy, mz, la, lo);
      MSMapNet::fetchOverlays(la, lo);
    }
  }
}

// ------------------------------------------------------------------ entry points for other screens
// Opens the Map tab at a zoom where streets show (14, or the most the tiles allow), follow off so it stays put.
static void map_goto(double lat, double lon) {
  if (opt.follow) { opt.follow = false; opts_save(); }
  style_follow_btn();
  if (m_opts) lv_obj_add_flag(m_opts, LV_OBJ_FLAG_HIDDEN);
  card_close();
  int z = mz < 14 ? 14 : mz;
  if (z > map_max_zoom()) z = map_max_zoom();
  if (z < map_min_zoom()) z = map_min_zoom();
  mz = z;
  map_center_on(lat, lon);
  reset_tiles();
  if (cur_page != P_MAP) showPage(P_MAP); else refresh_map();   // showPage refreshes: markers are made around the new centre
}

void map_show_node(const uint8_t* key6) {
  if (!m_init || !key6) return;
  ContactInfo* c = the_mesh.lookupContactByPubKey(key6, 6);
  if (!c || (c->gps_lat == 0 && c->gps_lon == 0)) { toast("Map", "No position shared", -1); return; }
  map_goto(c->gps_lat / 1e6, c->gps_lon / 1e6);
  if (!M) return;
  for (int i = 0; i < M->n_nodes; i++) if (memcmp(M->nodes[i].key, c->id.pub_key, 6) == 0) { card_show(0, i); return; }
}

void map_show_point(double lat, double lon, const char* label) {
  if (!m_init || (lat == 0 && lon == 0) || lat < -90 || lat > 90 || lon < -180 || lon > 180) { toast("Map", "No position for that", -1); return; }
  pin_on = true; pin_lat = lat; pin_lon = lon;
  double a, b; ll_norm(lat, lon, a, b); pin_nx = (float)a; pin_ny = (float)b;
  snprintf(pin_label, sizeof(pin_label), "%s", label ? label : "");
  map_goto(lat, lon);
  card_show(3, 0);
}

// ------------------------------------------------------------------ for the paths (MSUIPaths.cpp)
void map_norm(double lat, double lon, float& nx, float& ny) { double a, b; ll_norm(lat, lon, a, b); nx = (float)a; ny = (float)b; }
void map_px(float nx, float ny, double& x, double& y) { double n = world_n(); x = nx * n - view_left(); y = ny * n - view_top(); }
int map_w() { return MW; }
int map_h() { return MH; }
int map_things(lv_area_t* out, int max) { int n = things_on_map(out, max - 1); return credit_area(out[n]) ? n + 1 : n; }
void map_redraw() { if (m_ovl) lv_obj_invalidate(m_ovl); }
// The view before Links zoomed out to show them all, put back when Links is left.
static int vw_z = -1; static double vw_x, vw_y; static bool vw_follow;
void map_view_keep() { double w = world_n(); vw_z = mz; vw_x = mcx / w; vw_y = mcy / w; vw_follow = opt.follow; }
void map_view_back() {
  if (vw_z < 0) return;
  mz = vw_z; vw_z = -1; double w = world_n(); mcx = vw_x * w; mcy = vw_y * w;
  if (vw_follow && !opt.follow) { opt.follow = true; opts_save(); style_follow_btn(); }
  reset_tiles(); refresh_map(); map_update_chip();
}
int map_fit(const float* nx, const float* ny, int n, int r, bool look) {
  if (n < 1) return mz;
  float x1 = 1, y1 = 1, x2 = 0, y2 = 0;
  for (int i = 0; i < n; i++) { x1 = nx[i] < x1 ? nx[i] : x1; x2 = nx[i] > x2 ? nx[i] : x2; y1 = ny[i] < y1 ? ny[i] : y1; y2 = ny[i] > y2 ? ny[i] : y2; }
  int L = 12, R = MW - MB - 16, Tp = 11, B = MH - drive_bar_height() - 11;
  if (map_btn_row()) { R = MW - 14; B -= MB; }
  if (B < Tp + 20) B = Tp + 20;
  int z = 14; if (z > map_max_zoom()) z = map_max_zoom();
  auto fits = [&](int q, int more) { return (x2 - x1) * 256.0 * (1 << q) <= R - L + more && (y2 - y1) * 256.0 * (1 << q) <= B - Tp + more; };
  while (z > map_min_zoom() && !fits(z, 2 * (10 - r))) z--;   // r = a dot's radius: it may touch the edge, whole zoom steps are big
  if (look) return z;
  if (opt.follow) { opt.follow = false; opts_save(); style_follow_btn(); }
  mz = z; double w = world_n();
  double over = (B - Tp - (y2 - y1) * w) / 2, up = 16 - over;   // clear of the line with the map's source, as far as the top allows
  if (up > over + 10 - r) up = over + 10 - r;
  if (up < 0) up = 0;
  mcx = (x1 + x2) / 2.0 * w + MW / 2.0 - (L + R) / 2.0;
  mcy = (y1 + y2) / 2.0 * w + view_mid() - (Tp + B) / 2.0 + up;
  reset_tiles(); refresh_map(); map_update_chip(); return z;
}
void map_paths_changed() {
  card_close(); legend_close();
  if (m_opts) lv_obj_add_flag(m_opts, LV_OBJ_FLAG_HIDDEN);
  if (M) for (int i = 0; i < MAX_PULSES; i++) M->pulses[i].on = false;
  place_pulses(); map_bottom_changed(); map_layout();
}

// ------------------------------------------------------------------ console
bool mapConsole(const char* cmd, const char* arg) {
  if (strncmp(cmd, "map", 3) != 0) return false;
  if (!m_init) { Serial.println("ERR map not built yet"); return true; }
  if (strcmp(cmd, "mapgo") == 0 && arg) {
    double la = 0, lo = 0; int z = mz;
    if (sscanf(arg, "%lf %lf %d", &la, &lo, &z) < 2) { Serial.println("ERR mapgo lat lon [zoom]"); return true; }
    opt.follow = false; style_follow_btn();
    if (cur_page != P_MAP) showPage(P_MAP);
    map_set_zoom(z);
    map_center_on(la, lo); reset_tiles(); refresh_map();
    Serial.printf("OK mapgo %.5f %.5f z%d\n", la, lo, mz);
  } else if (strcmp(cmd, "mapz") == 0 && arg) {
    map_set_zoom(atoi(arg)); Serial.printf("OK zoom %d (limits %d-%d)\n", mz, map_min_zoom(), map_max_zoom());
  } else if (strcmp(cmd, "mapsrc") == 0 && arg) {
    opt.online = strcmp(arg, "online") == 0; opts_save(); reset_tiles(); map_set_zoom(mz); map_layout(); map_update_chip();
    Serial.printf("OK tiles %s\n", opt.online ? "pack then online" : "offline pack only");
  } else if (strcmp(cmd, "mapnode") == 0 && arg) {   // mapnode <first 6 key bytes in hex>
    uint8_t k[6] = {};
    for (int i = 0; i < 6 && arg[i * 2] && arg[i * 2 + 1]; i++) { unsigned v = 0; sscanf(arg + i * 2, "%2x", &v); k[i] = (uint8_t)v; }
    map_show_node(k);
    Serial.printf("OK card %s\n", card_kind == 0 ? "shown" : "none (no such contact or no position)");
  } else if (strcmp(cmd, "mappin") == 0) {   // mappin lat lon [label] | mappin clear
    double la = 0, lo = 0; int used = 0;
    if (arg && strcmp(arg, "clear") == 0) { pin_on = false; card_close(); map_layout(); Serial.println("OK pin cleared"); return true; }
    if (!arg || sscanf(arg, "%lf %lf %n", &la, &lo, &used) < 2) { Serial.println("ERR mappin lat lon [label]"); return true; }
    map_show_point(la, lo, used ? arg + used : "");
    Serial.printf("OK pin %.5f %.5f z%d\n", la, lo, mz);
  } else if (strcmp(cmd, "mapme") == 0) {
    center_me(true); Serial.printf("OK follow=%d\n", opt.follow);
  } else if (strcmp(cmd, "mapopt") == 0) {
    if (cur_page != P_MAP) showPage(P_MAP);
    if (arg && strcmp(arg, "close") == 0) opts_close(nullptr); else opts_show();
    Serial.println("OK");
  } else if (strcmp(cmd, "mapcard") == 0 && arg) {
    int i = -1;
    if (strncmp(arg, "rpt ", 4) == 0) { i = atoi(arg + 4); card_show(1, i); }
    else { i = atoi(arg); card_show(0, i); }
    Serial.printf("OK card %s\n", card_kind >= 0 ? "shown" : "no such marker");
  } else if (strcmp(cmd, "mapov") == 0) {
    const char* a = arg ? arg : "status";
    if (strcmp(a, "fetch") == 0) { double la, lo; world_to_ll(mcx, mcy, mz, la, lo); bool ok = MSMapNet::fetchOverlays(la, lo); Serial.printf("%s %s\n", ok ? "OK fetching" : "ERR", MSMapNet::overlayState()); }
    else if (strcmp(a, "clear") == 0) { MSMapNet::clearCache(); Serial.println("OK cleared"); }
    else if (strcmp(a, "load") == 0) { Serial.println(MSMapNet::loadCache() ? "OK loaded" : "ERR no saved data"); }
    else if (strncmp(a, "region ", 7) == 0) { MSMapNet::setRegion(a + 7); Serial.printf("OK region %s\n", MSMapNet::region()); }
    else if (strncmp(a, "cov ", 4) == 0) { opt.coverage = strcmp(a + 4, "on") == 0; opts_save(); lv_obj_invalidate(m_ovl); Serial.println("OK"); }
    else if (strncmp(a, "rpt ", 4) == 0) { opt.rpts = strcmp(a + 4, "on") == 0; opts_save(); lv_obj_invalidate(m_ovl); Serial.println("OK"); }
    else if (strncmp(a, "trail ", 6) == 0) { opt.trail = strcmp(a + 6, "on") == 0; opts_save(); lv_obj_invalidate(m_ovl); Serial.println("OK"); }
    else {
      Serial.printf("MAPOV region=%s busy=%d ok=%d cells=%d rpts=%d fetched_at=%lu state=\"%s\" err=\"%s\"\n", MSMapNet::region(), MSMapNet::overlayBusy(),
                    MSMapNet::overlayOk(), MSMapNet::cellCount(), MSMapNet::rptCount(), (unsigned long)MSMapNet::overlayFetchedAt(), MSMapNet::overlayState(), MSMapNet::lastError());
      { const MSDriveRules::Rules r = MSMapNet::driveRules();
        Serial.printf("MAPOV rules floods=%u/h fresh=%u days forced=%u scope=\"%s\"\n", r.floods_per_hour, r.fresh_days, r.forced, r.scope); }
      for (int i = 0; i < MSMapNet::rptCount() && i < 3; i++) {
        const MSMapNet::Rpt& r = MSMapNet::rpts()[i];
        Serial.printf("  rpt %d %s %.5f %.5f status=%d\n", i, r.name, r.lat_e6 / 1e6, r.lon_e6 / 1e6, r.status);
      }
    }
  } else if (strcmp(cmd, "maplook") == 0) {   // maplook [set=beacon|chart|pulse icon=s|m|l|xl show=both|name|hash style=pill|outline|caps font=plex-sans|plex-mono|standard ink=white|grey|warm|status name=s|m|l | reset]
    char msg[120];
    if (arg && *arg) {
      if (!MSMapLook::parse(arg, msg, sizeof(msg))) { Serial.printf("ERR %s\n", msg); return true; }
      MSMapLook::save(); refresh_map(); if (m_opts && !lv_obj_has_flag(m_opts, LV_OBJ_FLAG_HIDDEN)) opts_fill();
    }
    MSMapLook::describe(msg, sizeof(msg));
    Serial.printf("OK %s\n", msg);
  } else if (strcmp(cmd, "mappulse") == 0) {
    const char* a = arg ? arg : "test";
    if (strcmp(a, "on") == 0 || strcmp(a, "off") == 0) { opt.pulses = strcmp(a, "on") == 0; opts_save(); Serial.printf("OK pulses %s\n", a); }
    else {
      if (cur_page != P_MAP) showPage(P_MAP);
      double la, lo; world_to_ll(mcx, mcy, mz, la, lo);
      double d = 40.0 / world_n() * 360.0;   // ~40 px apart
      pulse_at(la, lo, C_ACCENT); pulse_at(la, lo + d, C_CHAT); pulse_at(la, lo - d, C_ACK);
      pulse_at(la + d * 0.7, lo, C_CHAN); pulse_at(la - d * 0.7, lo, C_BEACON);
      place_pulses();
      Serial.printf("OK 5 test pulses (pulses %s) heard=%lu msgs=%lu\n", opt.pulses ? "on" : "MUTED", (unsigned long)pulse_raw_n, (unsigned long)pulse_msg_n);
    }
  } else if (strcmp(cmd, "maptile") == 0 && arg) {
    int z = 0, x = 0, y = 0;
    if (sscanf(arg, "%d %d %d", &z, &x, &y) != 3) { Serial.println("ERR maptile z x y"); return true; }
    bool ok = MSMapNet::requestTile(z, x, y);
    Serial.printf("%s maptile %d/%d/%d queued (result prints as MAPTILE)%s\n", ok ? "OK" : "ERR", z, x, y, ok ? "" : MSMapNet::lastError());
  } else if (strcmp(cmd, "mapinfo") == 0) {
    double la, lo; world_to_ll(mcx, mcy, mz, la, lo);
    Serial.printf("MAP z=%d (limits %d-%d) center=%.5f,%.5f pack=%s online=%d wifi=%d follow=%d markers=%d pulses=%d cov=%d rpts=%d trail=%d\n", mz, map_min_zoom(), map_max_zoom(),
                  la, lo, PACK.isOpen() ? PACK.name() : "-", opt.online, MSWifi::connected(), opt.follow, opt.markers, opt.pulses, opt.coverage, opt.rpts, opt.trail);
    Serial.printf("MAP drive state=%d points=%d drawn=%d ver=%lu pin=%d chip=\"%s\" scale_px=%d\n", (int)MSDrive::state(), MSDrive::pointCount(), M ? M->n_drv : 0,
                  (unsigned long)MSDrive::version(), pin_on, m_chip_txt, m_scale_px);
    Serial.printf("MAP nodes=%d marks=%d slots=%d tiles_pending=%d fetched=%lu kb=%lu task=%d stack_free=%d err=\"%s\"\n", M ? M->n_nodes : 0, M ? M->n_marks : 0,
                  PACK.slotCount(), MSMapNet::tilesPending(), (unsigned long)MSMapNet::tilesFetched(), (unsigned long)(MSMapNet::tileBytes() / 1024),
                  MSMapNet::taskRunning(), MSMapNet::stackHighWater(), MSMapNet::lastError());
    Serial.printf("MAP psram_free=%u psram_big=%u heap=%u heard_pulses=%lu msg_pulses=%lu\n", (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                  (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM), (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                  (unsigned long)pulse_raw_n, (unsigned long)pulse_msg_n);
    for (int i = 0; M && i < M->n_nodes && i < 5; i++) Serial.printf("  node %d %s type=%d %.5f %.5f\n", i, M->nodes[i].name, M->nodes[i].type, M->nodes[i].lat / 1e6, M->nodes[i].lon / 1e6);
  } else return false;
  return true;
}

}  // namespace MSUI
