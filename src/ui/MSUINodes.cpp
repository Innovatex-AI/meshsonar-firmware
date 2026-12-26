// Nodes: contact list (type filters, favourites, search, sort, recently heard including nodes that are not contacts yet),
// the contact page (facts, actions by node type, the answer to the current request, admin commands for repeaters and
// rooms, path / share / favourite / remove) and Discover (zero-hop discovery with a countdown, signal bars, shortcuts
// and a history of runs).
//
// Every request to another node goes through MSCmd's queue (MeshCore keeps one pending request), so the request buttons
// are disabled while one is queued or on the air, and the answer card shows a countdown until MSCmd's deadline.
#include "MSRfMath.h"
#include "MSUIPriv.h"
#include "MSUnits.h"
#include "MSCmd.h"
#include "MSUplink.h"
#include "MSNetStats.h"
#include "MSIcons.h"
#include <helpers/AdvertDataHelpers.h>
#include <helpers/sensors/LPPDataHelpers.h>
#include <Preferences.h>
#include <esp_heap_caps.h>
#include <algorithm>
#include <math.h>

namespace MSUI {

// The map branch adds the real one (MSUIMap.cpp); until it is merged this stand-in keeps the action honest.
__attribute__((weak)) void map_show_node(const uint8_t* key6) { (void)key6; toast("Map", "This build cannot show nodes on the map yet", -1); }

// ------------------------------------------------------------------ shared helpers
static double km_between(double la1, double lo1, double la2, double lo2) {
  double p = M_PI / 180.0;
  double a = sin((la2 - la1) * p / 2) * sin((la2 - la1) * p / 2) + cos(la1 * p) * cos(la2 * p) * sin((lo2 - lo1) * p / 2) * sin((lo2 - lo1) * p / 2);
  return 6371.0 * 2 * atan2(sqrt(a), sqrt(1 - a));
}
static double bearing_deg(double la1, double lo1, double la2, double lo2) {
  double p = M_PI / 180.0, dl = (lo2 - lo1) * p;
  double y = sin(dl) * cos(la2 * p), x = cos(la1 * p) * sin(la2 * p) - sin(la1 * p) * cos(la2 * p) * cos(dl);
  double b = atan2(y, x) / p;
  return b < 0 ? b + 360 : b;
}
static const char* compass(double deg) {
  static const char* n[8] = { "N", "NE", "E", "SE", "S", "SW", "W", "NW" };
  return n[(int)((deg + 22.5) / 45.0) % 8];
}
static void fmt_dist(char* out, size_t n, double km) {
  fmt_dist_m(out, n, km * 1000.0);
}
static bool has_pos(const ContactInfo& c) { return c.gps_lat || c.gps_lon; }
// out_path_len: bits 0-5 = hops, bits 6-7 = hash size - 1 (MeshCore 1.18 multi-byte path hashes); 0xFF = no path
static int path_hops(const ContactInfo& c) { return c.out_path_len == 0xFF ? -1 : (c.out_path_len & 63); }
static int path_sz(const ContactInfo& c) { return (c.out_path_len >> 6) + 1; }
// colour of "last heard": green under an hour, muted after, dim after 3 days
static uint32_t age_color(uint32_t then) {
  uint32_t now = rtc_clock.getCurrentTime();
  if (then == 0 || now < then) return C_GOOD;
  uint32_t d = now - then;
  return d < 3600 ? C_GOOD : d > 3 * 86400 ? C_DIM : C_MUTED;
}
static const char* type_tag(uint8_t t) {
  switch (t) { case ADV_TYPE_REPEATER: return "RPT"; case ADV_TYPE_ROOM: return "RM"; case ADV_TYPE_SENSOR: return "SN"; case ADV_TYPE_CHAT: return "CMP"; default: return "?"; }
}
static uint32_t type_color(uint8_t t) { return t == ADV_TYPE_REPEATER ? C_BEACON : t == ADV_TYPE_ROOM ? C_ACCENT : t == ADV_TYPE_SENSOR ? C_ON_ACCENT_CT : C_TEXT; }
static void fmt_duration(char* out, size_t n, uint32_t s) {
  if (s < 60) snprintf(out, n, "%us", (unsigned)s);
  else if (s < 3600) snprintf(out, n, "%um", (unsigned)(s / 60));
  else if (s < 86400) snprintf(out, n, "%uh %um", (unsigned)(s / 3600), (unsigned)(s % 3600 / 60));
  else snprintf(out, n, "%ud %uh", (unsigned)(s / 86400), (unsigned)(s % 86400 / 3600));
}
static void set_enabled(lv_obj_t* b, bool on) {
  if (on) { lv_obj_remove_state(b, LV_STATE_DISABLED); lv_obj_set_style_opa(b, LV_OPA_COVER, 0); }
  else { lv_obj_add_state(b, LV_STATE_DISABLED); lv_obj_set_style_opa(b, LV_OPA_40, 0); }   // disabled objects get no clicks
}
static bool clock_ok() { return clock_set(); }
// a label is redrawn on every set_text, and the contact page refreshes several times a second while waiting
static void set_text(lv_obj_t* l, const char* t) { if (strcmp(lv_label_get_text(l), t) != 0) lv_label_set_text(l, t); }

void cli_state(const MSMessage* m, char* out, size_t n) {
  switch (m->status) {
    case MS_SENT_DIRECT: snprintf(out, n, "sent direct, waiting"); break;
    case MS_SENT_FLOOD: snprintf(out, n, "sent by flood, waiting"); break;
    case MS_DELIVERED: snprintf(out, n, "answered in %.1f s", m->timeout_ms / 1000.0f); break;
    case MS_FAILED:
      if (strcmp(m->text, "reboot") == 0) snprintf(out, n, "sent (a reboot sends no reply)");
      else snprintf(out, n, m->sent_ms || m->timeout_ms ? "no reply" : "not sent");
      break;
    default: snprintf(out, n, "sending"); break;
  }
}

// ------------------------------------------------------------------ what was heard from each node (types, SNR)
// MeshCore's "recently heard" table (getRecentlyHeard) has no node type and ContactInfo keeps no SNR, so every advert
// heard is noted here (PSRAM, newest 256): its node type, the SNR of the packet as it reached this radio (the last hop:
// the node itself when it is a direct neighbour) and when. Needs raw packets ("Log packets heard", or a drive).
struct NodeSig { uint8_t prefix[6]; uint8_t type; int8_t snr4; uint32_t at; };   // at: RTC seconds
static const int NS_MAX = 256;
static NodeSig* ns = nullptr; static int ns_n = 0;
static void heard_raw(const uint8_t* raw, size_t len, int8_t snr4) {
  if (!ns || len < 4 || len > 255) return;
  mesh::Packet pk;
  if (!pk.readFrom(raw, (uint8_t)len)) return;
  // advert payload: public key 32, timestamp 4, signature 64, then app data whose first byte holds the node type
  if (pk.getPayloadType() != PAYLOAD_TYPE_ADVERT || pk.payload_len < PUB_KEY_SIZE + 4 + SIGNATURE_SIZE + 1) return;
  uint8_t type = pk.payload[PUB_KEY_SIZE + 4 + SIGNATURE_SIZE] & 0x0F;
  uint32_t now = rtc_clock.getCurrentTime();
  int n = ns_n < NS_MAX ? ns_n : NS_MAX;
  for (int i = 0; i < n; i++) if (memcmp(ns[i].prefix, pk.payload, 6) == 0) { ns[i].type = type; ns[i].snr4 = snr4; ns[i].at = now; return; }
  NodeSig& h = ns[ns_n % NS_MAX]; memcpy(h.prefix, pk.payload, 6); h.type = type; h.snr4 = snr4; h.at = now; ns_n++;
}
static const NodeSig* ns_find(const uint8_t* prefix) {
  int n = ns_n < NS_MAX ? ns_n : NS_MAX;
  if (ns) for (int i = 0; i < n; i++) if (memcmp(ns[i].prefix, prefix, 6) == 0) return &ns[i];
  return nullptr;
}
static int heard_type(const uint8_t* prefix) {
  if (const NodeSig* s = ns_find(prefix)) return s->type;
  UITask::Discovered d[24];
  int n = T->discovered(d, 24);
  for (int i = 0; i < n; i++) if (memcmp(d[i].prefix, prefix, 6) == 0) return d[i].type;
  return -1;
}
// The newest SNR heard from a node: its adverts (above), its messages and room posts, and Discover's answers.
static bool node_snr(const uint8_t* prefix, int& snr4) {
  uint32_t best = 0; bool got = false;
  if (const NodeSig* s = ns_find(prefix)) { snr4 = s->snr4; best = s->at; got = true; }
  int seen = 0;
  for (int i = T->messageCount() - 1; i >= 0 && seen < 200; i--, seen++) {   // newest first: the first match wins
    const MSMessage* m = T->message(i);
    if ((m->kind != MK_DM_IN && m->kind != MK_ROOM_IN) || memcmp(m->key, prefix, 6) != 0) continue;
    if (!got || m->ts > best) { snr4 = m->snr4; best = m->ts; got = true; }
    break;
  }
  UITask::Discovered d[24];
  int n = T->discovered(d, 24);
  uint32_t now = rtc_clock.getCurrentTime(), ms = millis();
  for (int i = 0; i < n; i++) {
    if (memcmp(d[i].prefix, prefix, 6) != 0) continue;
    uint32_t at = now - (ms - d[i].at_ms) / 1000;
    if (!got || at > best) { snr4 = d[i].snr_in4; best = at; got = true; }
  }
  return got;
}

// ------------------------------------------------------------------ list look
// type -> badge icon and area colour: repeaters amber, people purple, rooms teal, sensors the sensor colour
static const char* type_icon(int t) { return t == ADV_TYPE_REPEATER ? MSI_TOWER : t == ADV_TYPE_ROOM ? MSI_CHATS : t == ADV_TYPE_SENSOR ? MSI_SENSORS : MSI_USER; }
static uint32_t type_area(int t) { return t == ADV_TYPE_REPEATER ? C_AREA_RADIO : t == ADV_TYPE_ROOM ? C_AREA_SONAR : t == ADV_TYPE_SENSOR ? C_M_SENSOR : t < 0 ? C_MUTED : C_AREA_NODES; }
// card badges: "REPEATER" in capitals (82 px at 12 px) ran under the age on node cards; mixed case fits (uiaudit)
static const char* type_caps(int t) { return t == ADV_TYPE_REPEATER ? "Repeater" : t == ADV_TYPE_ROOM ? "Room" : t == ADV_TYPE_SENSOR ? "Sensor" : t == ADV_TYPE_CHAT ? "Person" : t < 0 ? "Unknown" : "Node"; }
// signal level from the SNR's margin above this SF's floor (MSRf::snrQuality margins): 4 good, 3/2 fair, 1 poor
static int sig_level(int snr4) {
  float m = snr4 / 4.0f - MSRf::snrLimit(T->prefs()->sf);
  return m >= MSRf::GOOD_MARGIN_DB ? 4 : m >= (MSRf::GOOD_MARGIN_DB + MSRf::POOR_MARGIN_DB) / 2 ? 3 : m >= MSRf::POOR_MARGIN_DB ? 2 : 1;
}
static uint32_t sig_color(int lvl) { return lvl >= 4 ? C_GOOD : lvl >= 2 ? C_BEACON : lvl == 1 ? C_DANGER : C_MUTED; }
static lv_obj_t* sig_bars(lv_obj_t* parent, int lvl) {   // lvl 0: unknown (four grey bars)
  lv_obj_t* g = box(parent, 4 * 5 - 2, 13, NONE);
  for (int i = 0; i < 4; i++) {
    int hgt = 4 + i * 3;
    bool on = lvl == 0 || i < lvl;
    lv_obj_t* b = box(g, 3, hgt, lvl == 0 ? C_SURF_HST : on ? sig_color(lvl) : C_SURF_HST, 1);
    lv_obj_set_pos(b, i * 5, 13 - hgt);
  }
  return g;
}
static void fmt_dist_mi(char* out, size_t n, double km) { fmt_dist_m(out, n, km * 1000.0); }   // Distances setting
static int full_w() { return portrait() ? SW : SW - 12; }   // landscape: the card grid has 6 px padding

// One node in the list: a dense row in portrait, a card (two across) in landscape. info: "1 hop · 3.4 mi NE".
struct NodeItem { const char* name; int type; bool fav; bool contact; const char* info; bool snr_ok; int snr4; uint32_t heard; };
static lv_obj_t* node_item(lv_obj_t* list, const NodeItem& it) {
  int lvl = it.snr_ok ? sig_level(it.snr4) : 0;
  uint32_t col = it.contact ? type_area(it.type) : C_MUTED;
  char age[12]; fmt_age(age, sizeof(age), it.heard);
  int l11 = lv_font_get_line_height(&ms_font_11), l13 = lv_font_get_line_height(&ms_font_13), l15 = lv_font_get_line_height(&ms_font_15b);
  // a list in both orientations (Andy, 2026-12-06: the boxes were too big; "this page prob should be a list"); the
  // landscape cards below stay for the Heard view and other callers that ask for them
  if (true) {
    int h = l13 + l11 + 12; if (h < 40) h = 40;
    lv_obj_t* r = box(list, SW, h, NONE);
    pressable(r);
    lv_obj_set_style_border_side(r, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_color(r, C(C_SURF_HI), 0);
    lv_obj_set_style_border_width(r, 1, 0);
    lv_obj_t* b = icon_badge(r, type_icon(it.type), col, 28);
    lv_obj_align(b, LV_ALIGN_LEFT_MID, 8, 0);
    int x = 44, tw = SW - x - 50;
    if (it.fav) { lv_obj_t* st = label(r, &ms_icons_14, C_BEACON, MSI_STAR); lv_obj_set_pos(st, x, 5 + (l13 - 14) / 2); }
    lv_obj_t* t = label(r, &ms_font_13, it.contact ? C_TEXT : C_MUTED, it.name);
    lv_obj_set_size(t, tw - (it.fav ? 17 : 0), l13); lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    lv_obj_set_pos(t, x + (it.fav ? 17 : 0), 5);
    lv_obj_t* s = label(r, &ms_font_11, C_MUTED, it.info);
    lv_obj_set_size(s, tw, l11); lv_label_set_long_mode(s, LV_LABEL_LONG_DOT);
    lv_obj_set_pos(s, x, h - 6 - l11);
    lv_obj_t* g = sig_bars(r, lvl);
    lv_obj_align(g, LV_ALIGN_TOP_RIGHT, -10, 6);
    lv_obj_t* a = label(r, &ms_font_11, age_color(it.heard), age);
    lv_obj_align(a, LV_ALIGN_BOTTOM_RIGHT, -9, -6);
    return r;
  }
  int w = (SW - 12 - 6) / 2, h = dash_top() + l15 + 2 * l11 + 12;
  lv_obj_t* title = nullptr;
  lv_obj_t* k = dash_card(list, w, h, type_icon(it.type), type_caps(it.type), col, &title);
  pressable(k);
  lv_obj_t* a = label(k, &ms_font_11, age_color(it.heard), age);
  lv_obj_align(a, LV_ALIGN_TOP_RIGHT, -7, 4);
  lv_obj_update_layout(a);
  int right = lv_obj_get_width(a) + 7 + 4;
  if (it.fav) { lv_obj_t* st = label(k, &ms_icons_14, C_BEACON, MSI_STAR); lv_obj_align(st, LV_ALIGN_TOP_RIGHT, -right, 4); right += 17; }
  lv_obj_set_width(title, w - 24 - right); lv_label_set_long_mode(title, LV_LABEL_LONG_CLIP);
  int y = dash_top();
  lv_obj_t* t = label(k, &ms_font_15b, it.contact ? C_TEXT : C_MUTED, it.name);
  lv_obj_set_size(t, w - 14, l15); lv_label_set_long_mode(t, LV_LABEL_LONG_DOT); lv_obj_set_pos(t, 7, y);
  y += l15 + 1;
  lv_obj_t* s = label(k, &ms_font_11, C_MUTED, it.info);
  lv_obj_set_size(s, w - 14, l11); lv_label_set_long_mode(s, LV_LABEL_LONG_DOT); lv_obj_set_pos(s, 7, y);
  y += l11 + 1;
  char snr[24];
  if (it.snr_ok) snprintf(snr, sizeof(snr), "SNR %.1f dB", it.snr4 / 4.0f); else snprintf(snr, sizeof(snr), "SNR not heard");
  lv_obj_t* sl = label(k, &ms_font_11, it.snr_ok ? sig_color(lvl) : C_MUTED, snr);
  lv_obj_set_size(sl, w - 14 - 24, l11); lv_label_set_long_mode(sl, LV_LABEL_LONG_DOT); lv_obj_set_pos(sl, 7, y);
  lv_obj_t* g = sig_bars(k, lvl);
  lv_obj_set_pos(g, w - 2 * BORDER_W - 7 - 18, y + l11 - 13 - 1);
  return k;
}

// ------------------------------------------------------------------ list
static lv_obj_t *n_list, *n_chip[6], *n_title, *n_live, *n_sortb, *n_seg[2];
static int n_seg_i = 0;          // v2 Contacts: 0 People (chat contacts), 1 Nodes (repeaters, rooms, sensors)
static int n_mode = 0;            // 0 all, 1 favourites, 2 companions, 3 repeaters, 4 rooms, 5 heard
static int n_sort = 0;            // 0 last heard, 1 name, 2 distance, 3 hops (NVS msnodes/sort)
static const char* SORT_SHORT[4] = { "Heard", "Name", "Distance", "Hops" };
static const uint32_t LIVE_S = 15 * 60;   // "live": an advert or message from it in the last 15 minutes
static char n_search[24] = "";
static ContactInfo* n_cache = nullptr; static int n_count = 0;
static int16_t* n_idx = nullptr; static float* n_km = nullptr;   // PSRAM: sort order, distance (km, -1 unknown)

static void sort_load() { Preferences p; if (p.begin("msnodes", true)) { n_sort = p.getUChar("sort", 0) % 4; p.end(); } }
static void sort_save() { Preferences p; if (p.begin("msnodes", false)) { p.putUChar("sort", n_sort); p.end(); } }

static void node_cb(lv_event_t* e) {
  int i = (int)(intptr_t) lv_event_get_user_data(e);
  if (i >= 0 && i < n_count) open_contact(n_cache[i].id.pub_key);
}
static void chip_cb(lv_event_t* e) { n_mode = (int)(intptr_t) lv_event_get_user_data(e); refresh_nodes(); }
void nodes_segment(int seg) { n_seg_i = seg ? 1 : 0; if ((n_mode == 3 || n_mode == 4) && n_seg_i == 0) n_mode = 0; if (pages[P_NODES]) refresh_nodes(); }
static void seg_cb(lv_event_t* e) { nodes_segment((int)(intptr_t) lv_event_get_user_data(e)); }
static void sort_cb(lv_event_t* e) { (void)e; n_sort = (n_sort + 1) % 4; sort_save(); refresh_nodes(); }
// a full-width line above the cards (search, contact table nearly full, heard caption)
static lv_obj_t* caption(const char* text, uint32_t color) {
  lv_obj_t* row = box(n_list, full_w(), 22, NONE);
  lv_obj_t* l = label(row, &ms_font_11, color, text);
  lv_obj_set_width(l, full_w() - 16); lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
  lv_obj_align(l, LV_ALIGN_LEFT_MID, portrait() ? 8 : 2, 0);
  return row;
}
static void search_done(const char* t) { strncpy(n_search, t, sizeof(n_search) - 1); refresh_nodes(); }
static void search_cb(lv_event_t* e) { (void)e; promptText("Search contacts by name", n_search, search_done); }
Page discover_back = P_NODES;
static void dv_begin();
void open_discover(Page back_to) { discover_back = back_to; discover_ack_new(); dv_begin(); showPage(P_DISCOVER); }
static void disc_cb(lv_event_t* e) { (void)e; open_discover(P_NODES); }
static void nodes_back(lv_event_t* e) { (void)e; showPage(P_TOOLS); }   // Nodes is opened from Tools or Home: back to that tab

static lv_obj_t* pill(lv_obj_t* parent, const char* txt, lv_event_cb_t cb, void* ud) {
  lv_obj_t* b = button(parent, LV_SIZE_CONTENT, 28, C_SURF_HI, C_MUTED, txt, cb, ud);
  lv_obj_set_style_pad_hor(b, 10, 0);
  lv_obj_set_style_radius(b, 14, 0);
  lv_obj_set_ext_click_area(b, 6);   // 40 px touch target
  lv_obj_set_style_text_font(lv_obj_get_child(b, 0), &ms_font_11, 0);
  return b;
}

void build_nodes() {
  lv_obj_t* p = pages[P_NODES] = make_page(false);
  // v2 Contacts header (40 px): [People | Nodes] segment, live count (when there is room), search, discover
  lv_obj_t* h = box(p, SW, 40, C_BG);
  (void)nodes_back;   // Contacts is a tab: no back arrow
  lv_obj_t* db = button(h, 40, 34, C_AREA_NODES, C_ON_ACCENT, nullptr, disc_cb, nullptr);   // the tab's purple
  lv_obj_center(label(db, &ms_icons_22, C_ON_ACCENT, MSI_DISCOVER));
  lv_obj_align(db, LV_ALIGN_RIGHT_MID, -4, 0);
  lv_obj_set_ext_click_area(db, 3);
  lv_obj_t* sb = button(h, 40, 34, C_SURF_HI, C_TEXT, nullptr, search_cb, nullptr);
  lv_obj_center(label(sb, &ms_font_13, C_TEXT, "Find"));
  lv_obj_align(sb, LV_ALIGN_RIGHT_MID, -48, 0);
  lv_obj_set_ext_click_area(sb, 3);
  int segw = SW >= 260 ? 172 : 140;
  lv_obj_t* seg = box(h, segw, 34, C_SURF_HI, 17);
  lv_obj_align(seg, LV_ALIGN_LEFT_MID, 6, 0);
  for (int i = 0; i < 2; i++) {
    lv_obj_t* b = button(seg, segw / 2 - 2, 30, C_SURF_HI, C_MUTED, i ? "Nodes" : "People", seg_cb, (void*)(intptr_t)i);
    lv_obj_set_style_radius(b, 15, 0);
    lv_obj_set_pos(b, 2 + i * (segw / 2 - 2), 2);
    lv_obj_set_ext_click_area(b, 4);
    lv_obj_set_style_text_font(lv_obj_get_child(b, 0), &ms_font_13, 0);
    n_seg[i] = b;
  }
  n_live = label(h, &ms_font_11, C_GOOD, "");
  lv_obj_align(n_live, LV_ALIGN_RIGHT_MID, -94, 0);
  if (SW - 6 - segw - 92 < 44) lv_obj_add_flag(n_live, LV_OBJ_FLAG_HIDDEN);   // portrait: no room beside the segment
  n_title = nullptr;
  // filter pills (scroll sideways), then the sort pill
  lv_obj_t* row = box(p, SW, 36, NONE);
  lv_obj_set_pos(row, 0, 40);
  lv_obj_set_style_pad_hor(row, 6, 0);
  flex(row, LV_FLEX_FLOW_ROW, 5, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
  lv_obj_add_flag(row, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_scroll_dir(row, LV_DIR_HOR);
  lv_obj_set_scrollbar_mode(row, LV_SCROLLBAR_MODE_OFF);
  static const char* names[6] = { "All", "Fav", "People", "Repeaters", "Rooms", "Heard" };
  static const int order[6] = { 0, 3, 2, 4, 1, 5 };   // All / Repeaters / People / Rooms / Fav / Heard
  for (int j = 0; j < 6; j++) { int i = order[j]; n_chip[i] = pill(row, names[i], chip_cb, (void*)(intptr_t)i); lv_obj_set_ext_click_area(n_chip[i], 4); }
  lv_obj_set_ext_click_area(row, 4);   // 36 px bar + 4 above and below = a 44 px target (uiaudit)
  sort_load();
  n_sortb = pill(row, "Sort", sort_cb, nullptr);
  lv_obj_set_style_bg_opa(n_sortb, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_color(n_sortb, C(C_SURF_HST), 0);
  lv_obj_set_style_border_width(n_sortb, 1, 0);
  lv_obj_add_flag(n_chip[2], LV_OBJ_FLAG_HIDDEN);   // "People" is the segment now
  n_list = scroll_list(p, SW, CH() - 76);
  lv_obj_set_pos(n_list, 0, 76);
  if (!portrait()) {   // cards two across
    lv_obj_set_flex_flow(n_list, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_all(n_list, 6, 0);
    lv_obj_set_style_pad_top(n_list, 0, 0);
    lv_obj_set_style_pad_row(n_list, 6, 0);
    lv_obj_set_style_pad_column(n_list, 6, 0);
  }
  if (!n_cache) n_cache = (ContactInfo*) heap_caps_calloc(MAX_CONTACTS, sizeof(ContactInfo), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!n_idx) n_idx = (int16_t*) heap_caps_calloc(MAX_CONTACTS, sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!n_km) n_km = (float*) heap_caps_calloc(MAX_CONTACTS, sizeof(float), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!ns) { ns = (NodeSig*) heap_caps_calloc(NS_MAX, sizeof(NodeSig), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); MSUplink::addRawListener(heard_raw); MSUplink::setTapForced(true, 3); }   // every advert heard updates its node's signal
}

static void heard_tap(lv_event_t* e) {
  const uint8_t* p = (const uint8_t*) lv_event_get_user_data(e);
  ContactInfo* c = the_mesh.lookupContactByPubKey(p, 6);
  if (c) open_contact(c->id.pub_key);
  else toast("Not a contact yet", "Its advert was heard, but it is not in your contacts", -1);
}

// "1 hop · 3.4 mi NE" (distance and bearing only when both positions are known)
static void fmt_info(char* out, size_t n, int hops, bool have_path, double km, double mylat, double mylon, int32_t lat, int32_t lon) {
  int o = have_path ? (hops == 0 ? snprintf(out, n, "direct") : snprintf(out, n, "%d hop%s", hops, hops == 1 ? "" : "s")) : snprintf(out, n, "no path yet");
  if (km >= 0 && o < (int)n) {
    char d[16]; fmt_dist_mi(d, sizeof(d), km);
    snprintf(out + o, n - o, " · %s %s", d, compass(bearing_deg(mylat, mylon, lat / 1e6, lon / 1e6)));
  }
}

static void refresh_heard() {
  static AdvertPath* ap = nullptr;   // 16 x ~110 bytes: PSRAM, not the loop task's stack
  if (!ap) ap = (AdvertPath*) heap_caps_calloc(16, sizeof(AdvertPath), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!ap) return;
  int n = T->getRecentlyHeard(ap, 16);
  int ord[16]; int k = 0;
  for (int i = 0; i < n; i++) {
    ContactInfo* c = the_mesh.lookupContactByPubKey(ap[i].pubkey_prefix, 6);
    int type = c ? c->type : heard_type(ap[i].pubkey_prefix);
    if (ap[i].name[0] && (type == ADV_TYPE_CHAT) == (n_seg_i == 0)) ord[k++] = i;   // v2: People or Nodes only
  }
  if (n_sort == 1) std::sort(ord, ord + k, [](int a, int b) { return strcasecmp(ap[a].name, ap[b].name) < 0; });
  else if (n_sort == 3) std::sort(ord, ord + k, [](int a, int b) { return (ap[a].path_len & 63) < (ap[b].path_len & 63); });
  else std::sort(ord, ord + k, [](int a, int b) { return ap[a].recv_timestamp > ap[b].recv_timestamp; });
  char ct[64]; snprintf(ct, sizeof(ct), "Adverts heard lately: %d%s", k, n_sort == 2 ? " (no distance: newest first)" : "");
  caption(ct, C_MUTED);
  double mylat, mylon; bool me = my_position(mylat, mylon);
  char info[64];
  for (int j = 0; j < k; j++) {
    AdvertPath& a = ap[ord[j]];
    ContactInfo* c = the_mesh.lookupContactByPubKey(a.pubkey_prefix, 6);
    int type = c ? c->type : heard_type(a.pubkey_prefix);
    double km = c && me && has_pos(*c) ? km_between(mylat, mylon, c->gps_lat / 1e6, c->gps_lon / 1e6) : -1;
    fmt_info(info, sizeof(info), a.path_len & 63, true, km, mylat, mylon, c ? c->gps_lat : 0, c ? c->gps_lon : 0);
    if (!c) { size_t o = strlen(info); snprintf(info + o, sizeof(info) - o, " · not a contact"); }
    NodeItem it = { a.name, type, c && c->isFav(), c != nullptr, info, false, 0, a.recv_timestamp };
    it.snr_ok = node_snr(a.pubkey_prefix, it.snr4);
    lv_obj_t* r = node_item(n_list, it);
    lv_obj_add_event_cb(r, heard_tap, LV_EVENT_CLICKED, a.pubkey_prefix);
  }
  if (k == 0) { lv_obj_t* l = label(n_list, &ms_font_13, C_MUTED, "Nothing heard yet."); lv_obj_set_style_pad_all(l, 10, 0); }
}

void nodes_release() { if (cur_page != P_NODES && n_list) lv_obj_clean(n_list); }

void refresh_nodes() {
  if (n_mode == 2) n_mode = 0;
  for (int i : { 3, 4 }) { if (n_seg_i) lv_obj_remove_flag(n_chip[i], LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(n_chip[i], LV_OBJ_FLAG_HIDDEN); }
  for (int i = 0; i < 2; i++) {
    lv_obj_set_style_bg_color(n_seg[i], C(i == n_seg_i ? C_AREA_NODES : C_SURF_HI), 0);   // the tab's colour (v2 look)
    lv_obj_set_style_text_color(lv_obj_get_child(n_seg[i], 0), C(i == n_seg_i ? C_ON_ACCENT : C_MUTED), 0);
  }
  for (int i = 0; i < 6; i++) {
    lv_obj_set_style_bg_color(n_chip[i], C(i == n_mode ? C_AREA_NODES : C_SURF_HI), 0);
    lv_obj_set_style_text_color(lv_obj_get_child(n_chip[i], 0), C(i == n_mode ? C_ON_ACCENT : C_MUTED), 0);
  }
  { char t[24]; snprintf(t, sizeof(t), "Sort: %s", SORT_SHORT[n_sort]); lv_label_set_text(lv_obj_get_child(n_sortb, 0), t); }
  lv_obj_clean(n_list);
  if (n_search[0]) {
    char t[48]; snprintf(t, sizeof(t), "Search \"%s\" · tap to clear", n_search);
    lv_obj_t* f = caption(t, C_ACCENT);
    pressable(f);
    lv_obj_add_event_cb(f, [](lv_event_t* e) { (void)e; n_search[0] = 0; refresh_nodes(); }, LV_EVENT_CLICKED, nullptr);
  }
  if (!n_cache || !n_idx || !n_km) return;
  // every contact once: the header counts (all and live), and the ones this filter shows
  n_count = 0;
  int total = 0, live = 0, n_people = 0, n_nodes = 0;
  uint32_t now = rtc_clock.getCurrentTime();
  ContactsIterator it = the_mesh.startContactsIterator();
  ContactInfo c;
  while (it.hasNext(&the_mesh, c)) {
    if (c.type == ADV_TYPE_NONE && !c.name[0]) continue;   // MeshCore's temporary entry for a region request (until restart)
    if (c.type == ADV_TYPE_CHAT) n_people++; else n_nodes++;
    if ((c.type == ADV_TYPE_CHAT) != (n_seg_i == 0)) continue;   // the other segment
    total++;
    if (clock_ok() && c.lastmod && c.lastmod <= now && now - c.lastmod < LIVE_S) live++;
    if (n_count >= MAX_CONTACTS) continue;
    if (n_mode == 1 && !c.isFav()) continue;
    if (n_mode == 2 && c.type != ADV_TYPE_CHAT) continue;
    if (n_mode == 3 && c.type != ADV_TYPE_REPEATER) continue;
    if (n_mode == 4 && c.type != ADV_TYPE_ROOM) continue;
    if (n_search[0] && !strcasestr(c.name, n_search)) continue;
    n_cache[n_count++] = c;
  }
  { char t[32];
    for (int i = 0; i < 2; i++) {   // "People 14" when it fits the half, else "People"
      lv_obj_t* l = lv_obj_get_child(n_seg[i], 0);
      snprintf(t, sizeof(t), "%s %d", i ? "Nodes" : "People", i ? n_nodes : n_people);
      if (lv_text_get_width(t, strlen(t), &ms_font_13, 0) > lv_obj_get_width(n_seg[i]) - 8) snprintf(t, sizeof(t), "%s", i ? "Nodes" : "People");
      set_text(l, t);
    }
    if (clock_ok()) { snprintf(t, sizeof(t), "%d live", live); set_text(n_live, t); }
    else set_text(n_live, "");
    lv_obj_set_style_text_color(n_live, C(live ? C_GOOD : C_MUTED), 0);
    // the title takes what the live count leaves (dots when the screen is narrow, never under it)
    const char* lt = lv_label_get_text(n_live);
    int lw = *lt ? lv_text_get_width(lt, strlen(lt), &ms_font_11, 0) + 8 : 0;
    (void)lw; }
  if (n_mode == 5) { refresh_heard(); return; }   // recently heard adverts, contacts or not
  double mylat, mylon; bool me = my_position(mylat, mylon);
  for (int i = 0; i < n_count; i++) {
    n_idx[i] = i;
    n_km[i] = me && has_pos(n_cache[i]) ? (float) km_between(mylat, mylon, n_cache[i].gps_lat / 1e6, n_cache[i].gps_lon / 1e6) : -1.0f;
  }
  // sort an index, not the 150-byte contacts; unknown distance / no path go last
  switch (n_sort) {
    case 1: std::sort(n_idx, n_idx + n_count, [](int16_t a, int16_t b) { return strcasecmp(n_cache[a].name, n_cache[b].name) < 0; }); break;
    case 2: std::sort(n_idx, n_idx + n_count, [](int16_t a, int16_t b) {
              float x = n_km[a], y = n_km[b];
              if ((x < 0) != (y < 0)) return y < 0;
              return x < 0 ? n_cache[a].lastmod > n_cache[b].lastmod : x < y; }); break;
    case 3: std::sort(n_idx, n_idx + n_count, [](int16_t a, int16_t b) {
              int x = path_hops(n_cache[a]), y = path_hops(n_cache[b]);
              if ((x < 0) != (y < 0)) return y < 0;
              return x == y ? n_cache[a].lastmod > n_cache[b].lastmod : x < y; }); break;
    default: std::sort(n_idx, n_idx + n_count, [](int16_t a, int16_t b) { return n_cache[a].lastmod > n_cache[b].lastmod; }); break;
  }
  {   // contact table use against this build's limit (MeshCore MAX_CONTACTS): only said when it matters
    int used = the_mesh.getNumContacts();
    if (used >= MAX_CONTACTS * 9 / 10) {
      char ct[80];
      snprintf(ct, sizeof(ct), "%d of %d contacts%s", used, MAX_CONTACTS, used >= MAX_CONTACTS ? " · full: the oldest is replaced" : " · nearly full");
      caption(ct, C_BEACON);
    }
  }
  char info[64];
  // built rows are capped (350 contacts would be ~4000 objects): the rest are reached with a filter or search
  int shown = n_count < 60 ? n_count : 60;
  for (int j = 0; j < shown; j++) {
    if (ui_mem_low()) { shown = j; break; }
    int i = n_idx[j];
    ContactInfo& ci = n_cache[i];
    int hops = path_hops(ci);
    fmt_info(info, sizeof(info), hops, hops >= 0, n_km[i], mylat, mylon, ci.gps_lat, ci.gps_lon);
    NodeItem nt = { ci.name, ci.type, ci.isFav(), true, info, false, 0, ci.lastmod };
    nt.snr_ok = node_snr(ci.id.pub_key, nt.snr4);
    lv_obj_t* r = node_item(n_list, nt);
    lv_obj_add_event_cb(r, node_cb, LV_EVENT_CLICKED, (void*)(intptr_t)i);
  }
  if (n_count > shown) {
    lv_obj_t* l = label(n_list, &ms_font_11, C_MUTED, "");
    lv_label_set_text_fmt(l, "%d more: use a filter or search", n_count - shown);
    lv_obj_set_width(l, full_w() - 16); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_pad_all(l, 8, 0);
  }
  if (n_count == 0) {
    lv_obj_t* l = label(n_list, &ms_font_13, C_MUTED, n_search[0] ? "No contact matches." : "None here yet. Tap the radar to discover repeaters nearby.");
    lv_obj_set_width(l, full_w() - 20); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP); lv_obj_set_style_pad_all(l, 10, 0);
  }
}


// ------------------------------------------------------------------ contact page
static uint8_t cd_pub[32]; static bool cd_valid = false;
static lv_obj_t *cd_check, *cd_check_word, *cd_check_lbl;   // MeshSonar check-up card (repeaters and rooms)
static uint32_t cd_seen_ck = 0;
static lv_obj_t *cd_title, *cd_sub, *cd_facts, *cd_actions, *cd_res, *cd_res_lbl, *cd_res_btns, *cd_admin, *cd_admin_grid, *cd_more, *cd_trace_vis;
enum View { V_NONE, V_LOGIN, V_STATUS, V_TELEMETRY, V_NEIGHBOURS, V_TRACE, V_CONSOLE, V_OWNER };
static int cd_view = V_NONE;
static uint32_t cd_seen_seq = 0, cd_seen_tseq = 0, cd_sig = 0, cd_res_sig = 0;
static int cd_seen_secs = -1;
// a plain command whose answer from this radio we wait for before saying it worked (reset path, share, favourite)
static uint8_t ack_wait_cmd = 0; static uint32_t ack_wait_seq = 0, ack_wait_t0 = 0; static char ack_wait_ok[64], ack_wait_title[16];

enum Act { A_MSG, A_LOGIN, A_STATUS, A_TELEM, A_NEIGH, A_TRACE, A_MAP, A_CMD, A_RESET, A_SHARE, A_FAV, A_REMOVE,
           A_NB_MORE, A_MORE, A_ADMIN,
           AD_CLOCK, AD_SYNC, AD_ADVERT, AD_ZEROHOP, AD_VER, AD_RADIO, AD_TX, AD_REPEAT, AD_POS, AD_OWNER, AD_CLEAR, AD_REBOOT };

static bool cd_more_open = false, cd_admin_open = false;   // the folded buttons
static ContactInfo* cd_contact() { return cd_valid ? the_mesh.lookupContactByPubKey(cd_pub, 32) : nullptr; }
static bool cd_admin_now() { bool a = false; return MSCmd::loggedIn(cd_pub, &a) && a; }

void open_contact(const uint8_t* prefix) {
  ContactInfo* c = the_mesh.lookupContactByPubKey(prefix, 6);
  if (!c) return;
  if (!cd_valid || memcmp(cd_pub, c->id.pub_key, 32) != 0) { cd_view = V_NONE; cd_more_open = cd_admin_open = false; }
  memcpy(cd_pub, c->id.pub_key, 32); cd_valid = true;
  cd_sig = 0;   // rebuild the buttons for this contact
  if (c->type == ADV_TYPE_REPEATER || c->type == ADV_TYPE_ROOM) MSNetStats::requestCheckup(c->id.pub_key);
  showPage(P_CONTACT);
}

static void cd_back(lv_event_t* e) { (void)e; nav_back(); }

static void wait_ack(uint8_t cmd, const char* title, const char* ok_text) {
  ack_wait_cmd = cmd; ack_wait_seq = MSCmd::ackSeq(); ack_wait_t0 = millis();
  strncpy(ack_wait_title, title, sizeof(ack_wait_title) - 1); ack_wait_title[sizeof(ack_wait_title) - 1] = 0;
  strncpy(ack_wait_ok, ok_text, sizeof(ack_wait_ok) - 1); ack_wait_ok[sizeof(ack_wait_ok) - 1] = 0;
}

static void cd_login_done(const char* pw) {
  if (!MSCmd::login(cd_pub, pw)) toast("Log in", MSCmd::errText(0xFF), -1);
  cd_view = V_LOGIN; refresh_contact();
}
static void cli_send(const char* cmd) {
  // not blocked when this radio does not know the role (the node may still know us as admin): a reminder only
  if (!cd_admin_now()) toast("Command", "Sent. Only admins get an answer: log in as admin if none comes", -1);
  if (!T->sendCLI(cd_pub, cmd)) { toast("Command", "Not sent: radio busy, try again", -1); return; }
  cd_view = V_CONSOLE; refresh_contact();
}
static void remove_done(void*) {
  MSCmd::removeContact(cd_pub);
  wait_ack(MSCmd::C_REMOVE_CONTACT, "Remove", "Contact removed");
  cd_valid = false;
  showPage(P_NODES);
}
static void reboot_yes(void*) { cli_send("reboot"); }
static void pos_yes(bool yes, void* ud) {
  (void)ud;
  double la, lo;
  if (!yes || !my_position(la, lo)) return;
  char t[40];
  snprintf(t, sizeof(t), "set lat %.6f", la); cli_send(t);
  snprintf(t, sizeof(t), "set lon %.6f", lo); cli_send(t);
}
static int repeat_state();   // -1 unknown, 0 off, 1 on (from its newest answer)
static void repeat_yes(bool yes, void* ud) { if (yes) cli_send(ud ? "set repeat on" : "set repeat off"); }

static void do_trace() {
  ContactInfo* c = cd_contact();
  if (!c) return;
  int hops = path_hops(*c), sz = path_sz(*c);
  if (hops < 0) { toast("Trace", "No path to this node yet: message it or wait for its advert", -1); return; }
  uint8_t path[UITask::TRACE_MAX]; int n = 0;
  bool rpt = c->type == ADV_TYPE_REPEATER;
  // a trace hop is a 1-byte hash: the first byte of each (1 to 3 byte) path hash, which is the first key byte
  if (rpt) {   // out along the stored path, through the repeater itself, and back the same way
    if (2 * hops + 1 > UITask::TRACE_MAX) { toast("Trace", "Path too long to trace (more than 31 hops)", -1); return; }
    for (int i = 0; i < hops; i++) path[n++] = c->out_path[i * sz];
    path[n++] = c->id.pub_key[0];
    for (int i = hops - 1; i >= 0; i--) path[n++] = c->out_path[i * sz];
  } else {     // rooms, companions and sensors do not forward: trace to the last repeater on the path and back
    if (hops == 0) { toast("Trace", "Direct neighbor that does not forward: nothing to trace", -1); return; }
    if (2 * hops - 1 > UITask::TRACE_MAX) { toast("Trace", "Path too long to trace (more than 32 hops)", -1); return; }
    for (int i = 0; i < hops; i++) path[n++] = c->out_path[i * sz];
    for (int i = hops - 2; i >= 0; i--) path[n++] = c->out_path[i * sz];
  }
  if (!T->startTrace(path, n, cd_pub)) { toast("Trace", "Not sent: radio busy, try again", -1); return; }
  cd_view = V_TRACE;
}

// Trace from another screen (the Map card): the result is shown where it always is, on the contact page.
void trace_contact(const uint8_t* key6) {
  ContactInfo* c = the_mesh.lookupContactByPubKey(key6, 6);
  if (!c) { toast("Trace", "That node is not in your contacts", -1); return; }
  open_contact(c->id.pub_key);
  do_trace();
  refresh_contact();
}

static void action_cb(lv_event_t* e) {
  int id = (int)(intptr_t) lv_event_get_user_data(e);
  ContactInfo* c = cd_contact();
  if (!c) return;
  bool rpt = c->type == ADV_TYPE_REPEATER;
  switch (id) {
    case A_MORE: cd_more_open = !cd_more_open; cd_sig = 0; break;
    case A_ADMIN: cd_admin_open = !cd_admin_open; cd_sig = 0; break;
    case A_MSG: open_thread(0, c->id.pub_key, c->name); return;
    case A_CMD: open_cmdline(c->id.pub_key); return;
    case A_LOGIN:
      promptText(c->type == ADV_TYPE_ROOM ? "Room password (blank for guest)" : c->type == ADV_TYPE_SENSOR ? "Sensor password (blank for guest)" : "Repeater admin password (blank for guest)", "", cd_login_done);
      return;
    case A_STATUS: if (!MSCmd::status(cd_pub)) toast("Status", MSCmd::errText(0xFF), -1); cd_view = V_STATUS; break;
    case A_TELEM: if (!MSCmd::telemetry(cd_pub)) toast("Telemetry", MSCmd::errText(0xFF), -1); cd_view = V_TELEMETRY; break;
    case A_NEIGH: if (!MSCmd::neighbours(cd_pub, 0)) toast("Neighbors", MSCmd::errText(0xFF), -1); cd_view = V_NEIGHBOURS; break;
    case A_NB_MORE: {
      const MSCmd::Reply* r = MSCmd::result(MSCmd::RQ_NEIGHBOURS);
      if (r && memcmp(r->prefix, cd_pub, 6) == 0) MSCmd::neighbours(cd_pub, (uint16_t) r->nb_count);
      cd_view = V_NEIGHBOURS; break;
    }
    case A_TRACE: do_trace(); break;
    case A_MAP: map_show_node(c->id.pub_key); return;
    case A_RESET: MSCmd::resetPath(cd_pub); wait_ack(MSCmd::C_RESET_PATH, "Path", "Path reset: the next message goes by flood"); break;
    case A_SHARE: MSCmd::shareContact(cd_pub); wait_ack(MSCmd::C_SHARE_CONTACT, "Shared", "Contact sent to nodes in direct range"); break;
    case A_FAV: MSCmd::setFavourite(*c, !c->isFav()); wait_ack(MSCmd::C_ADD_UPDATE_CONTACT, "Favorite", c->isFav() ? "Removed from favorites" : "Added to favorites"); break;
    case A_REMOVE: askHold("Remove this contact?", "It is deleted from this radio with its path and login. Its chat stays until you delete it.", "remove", remove_done, nullptr); return;
    case AD_CLOCK: cli_send("clock"); return;
    case AD_SYNC: cli_send("clock sync"); return;
    case AD_ADVERT: cli_send("advert"); return;
    case AD_ZEROHOP: cli_send("advert.zerohop"); return;
    case AD_VER: cli_send("ver"); return;
    case AD_RADIO: cli_send("get radio"); return;
    case AD_TX: cli_send("get tx"); return;
    case AD_REPEAT: {
      int st = repeat_state();
      if (st < 0) { cli_send("get repeat"); return; }   // ask first; the button then offers the change
      char t[120];
      snprintf(t, sizeof(t), st ? "%s stops forwarding packets for the mesh until you turn it back on." : "%s starts forwarding packets again.", c->name);
      askYesNo(st ? "Turn repeating off?" : "Turn repeating on?", t, st ? "Turn off" : "Turn on", "Cancel", repeat_yes, st ? nullptr : (void*)1);
      return;
    }
    case AD_POS: {
      double la, lo;
      if (!my_position(la, lo)) { toast("Position", "No GPS fix and no saved position", -1); return; }
      static char t[120];
      snprintf(t, sizeof(t), "Set the position in %s's adverts to %.5f, %.5f (this radio's %s)?", c->name, la, lo,
               T->sensors() && T->sensors()->getLocationProvider() && T->sensors()->getLocationProvider()->isValid() ? "GPS fix" : "saved position");
      askYesNo("Set position", t, "Set", "Cancel", pos_yes, nullptr);
      return;
    }
    case AD_OWNER: {
      uint8_t fw = 0; MSCmd::loginInfo(cd_pub, nullptr, nullptr, nullptr, &fw);
      if (rpt && fw >= 2) { if (!MSCmd::ownerInfo(cd_pub)) toast("Owner info", MSCmd::errText(0xFF), -1); cd_view = V_OWNER; }   // REQ_TYPE_GET_OWNER_INFO
      else { cli_send("get owner.info"); return; }
      break;
    }
    case AD_CLEAR: {
      static char t[100]; snprintf(t, sizeof(t), "%s's packet and airtime counters go back to zero.", c->name);
      askHold("Clear stats?", t, "clear", [](void*) { cli_send("clear stats"); }, nullptr);
      return;
    }
    case AD_REBOOT: {
      static char t[100]; snprintf(t, sizeof(t), "%s restarts and is off the air for a few seconds. It sends no reply.", c->name);
      askHold("Reboot the repeater?", t, "reboot", reboot_yes, nullptr);
      return;
    }
  }
  refresh_contact();
}

void build_contact() {
  lv_obj_t* p = pages[P_CONTACT] = make_page(true);
  header(p, "", cd_back, nullptr, &cd_title, &cd_sub);
  lv_obj_set_width(cd_sub, SW - 56); lv_label_set_long_mode(cd_sub, LV_LABEL_LONG_DOT);
  lv_obj_t* body = scroll_list(p, SW, FH() - 34);
  lv_obj_set_pos(body, 0, 34);
  lv_obj_set_style_pad_all(body, 6, 0);
  lv_obj_set_style_pad_row(body, 6, 0);
  cd_facts = label(body, &ms_font_11, C_TEXT, "");
  lv_obj_set_width(cd_facts, SW - 12);
  lv_label_set_long_mode(cd_facts, LV_LABEL_LONG_WRAP);
  cd_actions = box(body, SW - 12, LV_SIZE_CONTENT, NONE);
  flex(cd_actions, LV_FLEX_FLOW_ROW_WRAP, 5, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  lv_obj_set_style_pad_row(cd_actions, 5, 0);
  // answer card: the current request (pending with a countdown, the answer, or "No answer")
  cd_res = box(body, SW - 12, LV_SIZE_CONTENT, C_SURF, 8);
  lv_obj_set_style_pad_all(cd_res, 8, 0);
  flex(cd_res, LV_FLEX_FLOW_COLUMN, 6, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  cd_res_lbl = label(cd_res, &ms_font_11, C_TEXT, "");
  lv_obj_set_width(cd_res_lbl, SW - 28);
  lv_label_set_long_mode(cd_res_lbl, LV_LABEL_LONG_WRAP);
  cd_trace_vis = trace_vis_create(cd_res, SW - 28);   // the trace as coloured bars per hop (MSUIRfTools.cpp)
  cd_res_btns = box(cd_res, SW - 28, LV_SIZE_CONTENT, NONE);
  flex(cd_res_btns, LV_FLEX_FLOW_ROW, 5, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
  // the website's and app's Check-up card: verdict, headline, what to do (left edge in the verdict colour).
  // Below the buttons: it arrives seconds after the page opens and must not move them under a finger
  cd_check = box(body, SW - 12, LV_SIZE_CONTENT, C_SURF, 8);
  lv_obj_set_style_pad_all(cd_check, 8, 0);
  lv_obj_set_style_border_side(cd_check, LV_BORDER_SIDE_LEFT, 0);
  lv_obj_set_style_border_width(cd_check, 3, 0);
  flex(cd_check, LV_FLEX_FLOW_COLUMN, 3, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  cd_check_word = label(cd_check, &ms_font_11, C_MUTED, "");
  lv_obj_set_width(cd_check_word, SW - 31);
  lv_label_set_long_mode(cd_check_word, LV_LABEL_LONG_WRAP);
  cd_check_lbl = label(cd_check, &ms_font_11, C_TEXT, "");
  lv_obj_set_width(cd_check_lbl, SW - 31);
  lv_label_set_long_mode(cd_check_lbl, LV_LABEL_LONG_WRAP);
  lv_obj_add_flag(cd_check, LV_OBJ_FLAG_HIDDEN);
  // admin commands (logged in as admin): sent as CLI, the answers show here and in the command line
  cd_admin = box(body, SW - 12, LV_SIZE_CONTENT, NONE);
  flex(cd_admin, LV_FLEX_FLOW_COLUMN, 4, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  cd_admin_grid = box(cd_admin, SW - 12, LV_SIZE_CONTENT, NONE);
  flex(cd_admin_grid, LV_FLEX_FLOW_ROW_WRAP, 5, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  lv_obj_set_style_pad_row(cd_admin_grid, 5, 0);
  cd_more = box(body, SW - 12, LV_SIZE_CONTENT, NONE);
  flex(cd_more, LV_FLEX_FLOW_ROW_WRAP, 5, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  lv_obj_set_style_pad_row(cd_more, 5, 0);
  cd_sig = 0; cd_res_sig = 0;
}

static lv_obj_t* add_btn(lv_obj_t* parent, int id, const char* txt, bool primary, bool enabled, int cols = 0) {
  if (!cols) cols = portrait() || font_large ? 2 : 3;
  int w = (SW - 12 - (cols - 1) * 5) / cols;
  lv_obj_t* b = button(parent, w, 32, primary ? C_ACCENT : C_SURF_HI, primary ? C_ON_ACCENT : C_TEXT, txt, action_cb, (void*)(intptr_t)id);
  // three across beside the nav rail is 83 px: a text that does not fit loses its icon, then gets the small font
  lv_obj_t* l = lv_obj_get_child(b, 0);
  if (lv_text_get_width(txt, strlen(txt), &ms_font_13, 0) > w - 8 && (uint8_t)txt[0] >= 0x80) {
    const char* sp = strchr(txt, ' ');
    if (sp) { txt = sp + 1; lv_label_set_text(l, txt); }
  }
  if (lv_text_get_width(txt, strlen(txt), &ms_font_13, 0) > w - 8) lv_obj_set_style_text_font(l, &ms_font_11, 0);
  set_enabled(b, enabled);
  return b;
}

// newest answer about repeating: "> on" / "> off" to "get repeat", or "OK - repeat is now ON/OFF" (CommonCLI.cpp)
static int repeat_state() {
  int seen = 0;
  for (int i = T->messageCount() - 1; i >= 0 && seen < 120; i--, seen++) {
    const MSMessage* m = T->message(i);
    if (memcmp(m->key, cd_pub, 6) != 0) continue;
    if (m->kind == MK_CLI_IN) {
      if (strstr(m->text, "repeat is now ON")) return 1;
      if (strstr(m->text, "repeat is now OFF")) return 0;
      if (strcmp(m->text, "> on") == 0 || strcmp(m->text, "> off") == 0) {
        for (int j = i - 1; j >= 0 && j > i - 40; j--) {   // the command it answers
          const MSMessage* o = T->message(j);
          if (o->kind != MK_CLI_OUT || memcmp(o->key, cd_pub, 6) != 0) continue;
          if (strcmp(o->text, "get repeat") == 0) return m->text[3] == 'n' ? 1 : 0;
          break;
        }
      }
    }
  }
  return -1;
}

// ---- answer card text, one per view
static const char* who() { ContactInfo* c = cd_contact(); return c ? c->name : "the node"; }

// the request state as one line; true when the slot holds an answer to show
static bool req_line(MSCmd::Req r, const char* what, char* buf, size_t n, const MSCmd::Reply** out) {
  const MSCmd::Reply* s = MSCmd::result(r);
  *out = nullptr;
  bool mine = s && s->state != MSCmd::ST_NONE && memcmp(s->prefix, cd_pub, 6) == 0;
  bool queued = MSCmd::pending(r, cd_pub) && !(mine && (s->state == MSCmd::ST_SENDING || s->state == MSCmd::ST_WAITING));
  if (queued) { snprintf(buf, n, "%s: waiting for the radio (another request is on the air)", what); return false; }
  if (!mine) { buf[0] = 0; return false; }
  *out = s;
  switch (s->state) {
    case MSCmd::ST_SENDING: snprintf(buf, n, "%s: sending...", what); return false;
    case MSCmd::ST_WAITING: snprintf(buf, n, "%s: sent %s, waiting for %s... %d s", what, s->sent_flood ? "by flood" : "direct", who(), MSCmd::secondsLeft(r)); return false;
    case MSCmd::ST_DONE: return true;
    case MSCmd::ST_REFUSED: snprintf(buf, n, "%s refused by %s: wrong password", what, who()); return false;
    case MSCmd::ST_ERROR: snprintf(buf, n, "%s not sent: %s", what, MSCmd::errText(s->err)); return false;
    case MSCmd::ST_TIMEOUT:
      snprintf(buf, n, r == MSCmd::RQ_LOGIN ? "No answer from %s: wrong password, or out of range" : "No answer from %s (out of range, or it does not answer this)", who());
      return false;
    default: buf[0] = 0; return false;
  }
}

static int fmt_status(char* buf, size_t n, const MSCmd::RepeaterStatus& s) {
  char up[24]; fmt_duration(up, sizeof(up), s.up_s);
  int o = snprintf(buf, n, "Status · %s\nBattery %.2f V · up %s · queue %u\nNoise %d dBm · last RSSI %d dBm · last SNR %.1f dB\n"
                   "Received %lu (flood %lu, direct %lu)\nSent %lu (flood %lu, direct %lu)\nDuplicates direct %u, flood %u · airtime TX %lus",
                   s.room ? "room server" : "repeater",
                   s.batt_mv / 1000.0f, up, s.queue, s.noise_floor, s.last_rssi, s.last_snr4 / 4.0f,
                   (unsigned long)s.recv, (unsigned long)s.recv_flood, (unsigned long)s.recv_direct,
                   (unsigned long)s.sent, (unsigned long)s.sent_flood, (unsigned long)s.sent_direct,
                   s.dup_direct, s.dup_flood, (unsigned long)s.air_tx_s);
  // err_events is a set of error flags (MeshCore _err_flags), not a count
  if (s.room) o += snprintf(buf + o, n - o, "\nPosts %u, pushes %u", s.n_posted, s.n_post_push);
  else o += snprintf(buf + o, n - o, ", RX %lus\nReceive errors %lu", (unsigned long)s.air_rx_s, (unsigned long)s.recv_errors);
  return o;
}

// Cayenne LPP as MeshCore writes it (helpers/sensors/LPPDataHelpers.h): channel, type, big-endian value
struct LppDef { uint8_t type; uint8_t axes; uint8_t size; uint16_t mult; bool sgn; const char* name; const char* unit; uint8_t dec; };
static const LppDef LPP_DEFS[] = {
  { LPP_DIGITAL_INPUT, 1, 1, 1, false, "digital in", "", 0 }, { LPP_DIGITAL_OUTPUT, 1, 1, 1, false, "digital out", "", 0 },
  { LPP_ANALOG_INPUT, 1, 2, 100, true, "analog in", "", 2 }, { LPP_ANALOG_OUTPUT, 1, 2, 100, true, "analog out", "", 2 },
  { LPP_GENERIC_SENSOR, 1, 4, 1, false, "value", "", 0 }, { LPP_LUMINOSITY, 1, 2, 1, false, "luminosity", "lux", 0 },
  { LPP_PRESENCE, 1, 1, 1, false, "presence", "", 0 }, { LPP_TEMPERATURE, 1, 2, 10, true, "temperature", "C", 1 },
  { LPP_RELATIVE_HUMIDITY, 1, 1, 2, false, "humidity", "%", 1 }, { LPP_ACCELEROMETER, 3, 2, 1000, true, "acceleration", "g", 3 },
  { LPP_BAROMETRIC_PRESSURE, 1, 2, 10, false, "pressure", "hPa", 1 }, { LPP_VOLTAGE, 1, 2, 100, false, "voltage", "V", 2 },
  { LPP_CURRENT, 1, 2, 1000, true, "current", "A", 3 }, { LPP_FREQUENCY, 1, 4, 1, false, "frequency", "Hz", 0 },
  { LPP_PERCENTAGE, 1, 1, 1, false, "percent", "%", 0 }, { LPP_ALTITUDE, 1, 2, 1, true, "altitude", "m", 0 },
  { LPP_CONCENTRATION, 1, 2, 1, false, "concentration", "ppm", 0 }, { LPP_POWER, 1, 2, 1, false, "power", "W", 0 },
  { LPP_DISTANCE, 1, 4, 1000, false, "distance", "m", 3 }, { LPP_ENERGY, 1, 4, 1000, false, "energy", "kWh", 3 },
  { LPP_DIRECTION, 1, 2, 1, false, "direction", "deg", 0 }, { LPP_UNIXTIME, 1, 4, 1, false, "time", "", 0 },
  { LPP_GYROMETER, 3, 2, 100, true, "rotation", "deg/s", 2 }, { LPP_SWITCH, 1, 1, 1, false, "switch", "", 0 },
};
static int fmt_lpp(char* buf, size_t n, const uint8_t* d, int len) {
  int o = snprintf(buf, n, "Telemetry");
  int pos = 0, items = 0;
  while (pos + 2 <= len && o < (int)n - 80) {
    uint8_t ch = d[pos], type = d[pos + 1];
    if (ch == 0) break;   // channel 0 ends the data
    pos += 2;
    char chs[12] = ""; if (ch != 1) snprintf(chs, sizeof(chs), "ch %u ", ch);   // channel 1 is the node itself
    if (type == LPP_GPS) {
      if (pos + 9 > len) break;
      float la = LPPData::getFloat(d + pos, 3, 10000, true), lo = LPPData::getFloat(d + pos + 3, 3, 10000, true), al = LPPData::getFloat(d + pos + 6, 3, 100, true);
      o += snprintf(buf + o, n - o, "\n%sposition %.4f, %.4f · %.0f %s", chs, la, lo, MSUnits::metric() ? al : al * 3.28084f, MSUnits::metric() ? "m" : "ft"); pos += 9; items++; continue;
    }
    if (type == LPP_COLOUR) {
      if (pos + 3 > len) break;
      o += snprintf(buf + o, n - o, "\n%scolor #%02X%02X%02X", chs, d[pos], d[pos + 1], d[pos + 2]); pos += 3; items++; continue;
    }
    const LppDef* def = nullptr;
    for (const LppDef& x : LPP_DEFS) if (x.type == type) { def = &x; break; }
    if (!def) { o += snprintf(buf + o, n - o, "\n%stype %u (not shown, rest skipped)", chs, type); break; }   // unknown size
    if (pos + def->size * def->axes > len) break;
    o += snprintf(buf + o, n - o, "\n%s%s", chs, ch == 1 && type == LPP_VOLTAGE ? "battery" : def->name);
    for (int a = 0; a < def->axes; a++) {
      float v = LPPData::getFloat(d + pos, def->size, def->mult, def->sgn); pos += def->size;
      if (type == LPP_TEMPERATURE && !MSUnits::metric()) v = v * 9 / 5 + 32;   // the unit chosen under Distances
      if (type == LPP_UNIXTIME) { char t[12]; fmt_clock_ampm(t, sizeof(t), (uint32_t)v); o += snprintf(buf + o, n - o, " %s", t); }
      else if (type == LPP_SWITCH || type == LPP_PRESENCE || type == LPP_DIGITAL_INPUT || type == LPP_DIGITAL_OUTPUT) o += snprintf(buf + o, n - o, " %s", v != 0 ? "on" : "off");
      else o += snprintf(buf + o, n - o, "%s%.*f", a ? ", " : " ", def->dec, v);
    }
    if (def->unit[0]) o += snprintf(buf + o, n - o, " %s", type != LPP_TEMPERATURE ? def->unit : MSUnits::metric() ? "°C" : "°F");
    items++;
  }
  if (!items) o += snprintf(buf + o, n - o, ": nothing shared with you");
  return o;
}

// hop i of a trace out and back: the answer has 1 byte of each key, the stored path may have 2 or 3 to tell repeaters apart
static void trace_hop(const ContactInfo* c, const UITask::TraceResult& tr, int i, char* out, size_t n) {
  if (c) {
    int hops = path_hops(*c), sz = path_sz(*c), j = i <= tr.len / 2 ? i : tr.len - 1 - i;
    const uint8_t* h = j < hops ? &c->out_path[j * sz] : c->type == ADV_TYPE_REPEATER && j == hops ? c->id.pub_key : nullptr;
    if (h && h[0] == tr.hashes[i]) { hop_name(h, sz, out, n, ""); return; }
  }
  hop_name(&tr.hashes[i], 1, out, n, "");
}

static bool render_result(char* buf, size_t n, bool* more) {
  *more = false; buf[0] = 0;
  const MSCmd::Reply* s = nullptr;
  switch (cd_view) {
    case V_LOGIN:
      if (req_line(MSCmd::RQ_LOGIN, "Log in", buf, n, &s)) snprintf(buf, n, "Logged in to %s as %s%s", who(), MSCmd::roleName(s->role), s->role == 3 ? ": Commands is open to you" : "");
      break;
    case V_STATUS: if (req_line(MSCmd::RQ_STATUS, "Status", buf, n, &s)) fmt_status(buf, n, s->status); break;
    case V_TELEMETRY: if (req_line(MSCmd::RQ_TELEMETRY, "Telemetry", buf, n, &s)) fmt_lpp(buf, n, s->lpp, s->lpp_len); break;
    case V_OWNER:
      if (req_line(MSCmd::RQ_OWNER, "Owner info", buf, n, &s)) {
        // "firmware\nname\nowner info" (simple_repeater REQ_TYPE_GET_OWNER_INFO)
        char t[164]; strncpy(t, s->owner, sizeof(t) - 1); t[sizeof(t) - 1] = 0;
        char* l1 = t; char* l2 = strchr(l1, '\n'); if (l2) *l2++ = 0;
        char* l3 = l2 ? strchr(l2, '\n') : nullptr; if (l3) *l3++ = 0;
        snprintf(buf, n, "Owner info\nFirmware %s · name %s\n%s", l1, l2 ? l2 : "", l3 && *l3 ? l3 : "(no owner info set)");
      }
      break;
    case V_NEIGHBOURS:
      if (req_line(MSCmd::RQ_NEIGHBOURS, "Neighbors", buf, n, &s) || (s && s->nb_count && s->kind == MSCmd::RK_NEIGHBOURS)) {
        // a "More" request in flight keeps showing what came already, with its countdown on top
        char head[120]; strncpy(head, buf, sizeof(head) - 1); head[sizeof(head) - 1] = 0;
        bool waiting = s->state != MSCmd::ST_DONE;
        int o = 0;
        if (waiting && head[0]) o += snprintf(buf + o, n - o, "%s\n", head);
        o += snprintf(buf + o, n - o, "Neighbors: %d of %d, strongest first", s->nb_count, s->nb_total);
        for (int i = 0; i < s->nb_count && o < (int)n - 80; i++) {
          const MSCmd::Neighbour& nb = s->nb[i];
          ContactInfo* k = the_mesh.lookupContactByPubKey(nb.prefix, 4);
          char ago[16]; fmt_duration(ago, sizeof(ago), nb.heard_ago_s);
          o += snprintf(buf + o, n - o, "\n%+5.1f dB  %s  (%02X%02X, %s ago)", nb.snr4 / 4.0f, k ? k->name : "not a contact", nb.prefix[0], nb.prefix[1], ago);
        }
        bool on_air = s->state == MSCmd::ST_SENDING || s->state == MSCmd::ST_WAITING || MSCmd::pending(MSCmd::RQ_NEIGHBOURS, cd_pub);
        *more = !on_air && s->nb_count < s->nb_total && s->nb_count < MSCmd::MAX_NB;   // also after a page timed out: try again
      }
      break;
    case V_TRACE: {
      const UITask::TraceResult& tr = T->lastTrace();
      if (!tr.started_ms || memcmp(tr.key, cd_pub, 6) != 0) break;
      ContactInfo* c = cd_contact();
      bool to_last = c && c->type != ADV_TYPE_REPEATER;
      if (tr.at_ms && tr.len) {
        int o = snprintf(buf, n, "Trace%s, %d hop%s out and back · %.1f s\nYou", to_last ? " to the last repeater" : "", tr.len, tr.len == 1 ? "" : "s", (tr.at_ms - tr.started_ms) / 1000.0f);
        for (int i = 0; i < tr.len && o < (int)n - 100; i++) {
          char nm[56]; trace_hop(c, tr, i, nm, sizeof(nm));
          o += snprintf(buf + o, n - o, "\n  %+5.1f dB -> %s", tr.snrs[i] / 4.0f, nm);
        }
        snprintf(buf + o, n - o, "\n  %+5.1f dB -> You", tr.snrs[tr.len] / 4.0f);
      } else if (T->traceWaiting()) {
        snprintf(buf, n, "Trace sent (%d hop%s out and back), waiting... %d s", tr.sent_len, tr.sent_len == 1 ? "" : "s", (int)((tr.timeout_ms - (millis() - tr.started_ms) + 999) / 1000));
      } else snprintf(buf, n, "No answer to the trace: a hop is out of range or does not forward");
      break;
    }
    case V_CONSOLE: {
      int o = snprintf(buf, n, "Command log (newest last)");
      int count = 0, from = T->messageCount();
      for (int i = T->messageCount() - 1; i >= 0 && count < 8; i--) {
        const MSMessage* m = T->message(i);
        if ((m->kind == MK_CLI_IN || m->kind == MK_CLI_OUT) && memcmp(m->key, cd_pub, 6) == 0) { count++; from = i; }
      }
      for (int i = from; i < T->messageCount() && o < (int)n - 200; i++) {
        const MSMessage* m = T->message(i);
        if ((m->kind != MK_CLI_IN && m->kind != MK_CLI_OUT) || memcmp(m->key, cd_pub, 6) != 0) continue;
        if (m->kind == MK_CLI_OUT) { char st[40]; cli_state(m, st, sizeof(st)); o += snprintf(buf + o, n - o, "\n> %s  (%s)", m->text, st); }
        else o += snprintf(buf + o, n - o, "\n  %s", m->text);
      }
      if (count == 0) snprintf(buf + o, n - o, cd_admin_now() ? "\nNo commands yet." : "\nLog in as admin first, then send a command.");
      break;
    }
    default: break;
  }
  return buf[0] != 0;
}

// what the buttons depend on: rebuild them only when one of these changes
static uint32_t action_sig(const ContactInfo* c, bool li, bool admin, bool req_ok, bool trace_ok) {
  uint32_t h = 2166136261u;
  auto mix = [&](uint32_t v) { h = (h ^ v) * 16777619u; };
  mix(c->type); mix(li); mix(admin); mix(req_ok); mix(trace_ok); mix(c->isFav()); mix(has_pos(*c)); mix(path_hops(*c) + 1);
  mix(clock_ok()); mix(repeat_state() + 1); mix(portrait()); mix(cd_pub[0] | cd_pub[1] << 8 | cd_pub[2] << 16);
  return h;
}

// MeshSonar's check-up of this repeater or room (MSNetStats::checkup), in the same words as the website and the app
static void refresh_check(const ContactInfo* c) {
  bool show = c && (c->type == ADV_TYPE_REPEATER || c->type == ADV_TYPE_ROOM);
  const MSNetStats::Checkup& k = MSNetStats::checkup();
  cd_seen_ck = k.seq;
  if (!show || memcmp(k.pub, c->id.pub_key, 32) != 0 || k.state == 0) { lv_obj_add_flag(cd_check, LV_OBJ_FLAG_HIDDEN); return; }
  lv_obj_clear_flag(cd_check, LV_OBJ_FLAG_HIDDEN);
  uint32_t col = C_MUTED; const char* word = "Not heard yet";
  if (!strcmp(k.verdict, "healthy")) { col = C_GOOD; word = "Healthy"; }
  else if (!strcmp(k.verdict, "attention")) { col = C_BEACON; word = "Needs a look"; }
  else if (!strcmp(k.verdict, "down")) { col = C_DANGER; word = "Down"; }
  char w[48], t[560];
  t[0] = 0;
  switch (k.state) {
    case 1: snprintf(w, sizeof(w), "Check-up: waiting for Wi-Fi"); col = C_MUTED; break;
    case 2: snprintf(w, sizeof(w), "Check-up: checking..."); col = C_MUTED; break;
    case 4: snprintf(w, sizeof(w), "Check-up: not on MeshSonar"); snprintf(t, sizeof(t), "No MeshSonar listener has heard it yet."); col = C_MUTED; break;
    case 5: snprintf(w, sizeof(w), "Check-up: could not reach MeshSonar"); col = C_MUTED; break;
    default:
      if (col == C_MUTED && k.headline[0]) snprintf(w, sizeof(w), "Check-up");   // no verdict, but a finding: "Not heard yet" above a signal value is wrong
      else snprintf(w, sizeof(w), "Check-up: %s", word);
      snprintf(t, sizeof(t), "%s%s%s", k.headline, cd_more_open && k.fix[0] ? "\nWhat to do: " : "", cd_more_open ? k.fix : "");   // the advice only when More is open
  }
  set_text(cd_check_word, w);
  lv_obj_set_style_text_color(cd_check_word, C(col), 0);
  set_text(cd_check_lbl, t);
  if (t[0]) lv_obj_clear_flag(cd_check_lbl, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(cd_check_lbl, LV_OBJ_FLAG_HIDDEN);
  lv_obj_set_style_border_color(cd_check, C(col), 0);
}

void refresh_contact() {
  ContactInfo* c = cd_contact();
  if (!c) { lv_label_set_text(cd_title, "Contact removed"); lv_label_set_text(cd_sub, ""); return; }
  cd_seen_seq = MSCmd::seq(); cd_seen_tseq = T->changeSeq();
  set_text(cd_title, c->name);
  bool rpt = c->type == ADV_TYPE_REPEATER, room = c->type == ADV_TYPE_ROOM, chat = c->type == ADV_TYPE_CHAT, sensor = c->type == ADV_TYPE_SENSOR;
  bool can_login = rpt || room || sensor;
  uint8_t role = 0, fw = 0; uint32_t age_s = 0; bool stale = false;
  bool known = MSCmd::loginInfo(cd_pub, &role, &age_s, &stale, &fw);
  bool li = known && !stale, admin = li && role == 3;

  // header: name, then type and login state with its age
  char sub[96], ag[16];
  if (!can_login) snprintf(sub, sizeof(sub), "%s%s", type_name(c->type), c->isFav() ? " · favorite" : "");
  else if (!known) snprintf(sub, sizeof(sub), "%s · not logged in", type_name(c->type));
  else {
    fmt_duration(ag, sizeof(ag), age_s);
    if (stale) snprintf(sub, sizeof(sub), "%s · log in again", type_name(c->type));
    else snprintf(sub, sizeof(sub), "%s · %s · %s ago", type_name(c->type), MSCmd::roleName(role), ag);
  }
  const char* st = sub;
  lv_obj_update_layout(cd_sub);
  if (known && lv_text_get_width(sub, strlen(sub), lv_obj_get_style_text_font(cd_sub, LV_PART_MAIN), 0) > lv_obj_get_width(cd_sub))
    if (const char* cut = strstr(sub, " · ")) st = cut + strlen(" · ");   // no room (large text): the login state matters more than the type
  set_text(cd_sub, st);
  lv_obj_set_style_text_color(cd_sub, C(admin ? C_ACCENT : stale ? C_BEACON : type_area(c->type)), 0);

  // facts: last heard, hops and path, distance and bearing, position, key
  static char facts[1700], path[1400]; char age[12];
  fmt_age(age, sizeof(age), c->lastmod);
  int hops = path_hops(*c), sz = path_sz(*c);
  if (hops < 0) snprintf(path, sizeof(path), "no path yet: messages go by flood");
  else if (hops == 0) snprintf(path, sizeof(path), "direct");
  else {
    int o = snprintf(path, sizeof(path), "via %d repeater%s:", hops, hops == 1 ? "" : "s");
    for (int i = 0; i < hops && o < (int)sizeof(path) - 80; i++) {   // by name, as on a message's Details
      char nm[56]; hop_name(&c->out_path[i * sz], sz, nm, sizeof(nm));
      o += snprintf(path + o, sizeof(path) - o, "\n> %s", nm);
    }
  }
  char pos[96] = "No position shared";
  if (has_pos(*c)) {
    double mylat, mylon, la = c->gps_lat / 1e6, lo = c->gps_lon / 1e6;
    if (my_position(mylat, mylon)) {
      char d[16]; fmt_dist_mi(d, sizeof(d), km_between(mylat, mylon, la, lo));
      double b = bearing_deg(mylat, mylon, la, lo);
      snprintf(pos, sizeof(pos), "%s %s · %.5f, %.5f", d, compass(b), la, lo);
    } else snprintf(pos, sizeof(pos), "%.5f, %.5f (no own position for distance)", la, lo);
  }
  if (pos[0]) {   // too wide (large text): the coordinates get their own line rather than a break inside a number
    lv_obj_update_layout(cd_facts);
    char* sep = strstr(pos, " · ");
    if (sep && lv_text_get_width(pos, strlen(pos), lv_obj_get_style_text_font(cd_facts, LV_PART_MAIN), 0) > lv_obj_get_content_width(cd_facts)) { *sep = '\n'; memmove(sep + 1, sep + strlen(" · "), strlen(sep + strlen(" · ")) + 1); }
  }
  char heard[24];
  if (strcmp(age, "now") == 0) snprintf(heard, sizeof(heard), "just now"); else snprintf(heard, sizeof(heard), "%s ago", age);
  char snr[48] = "";
  { int s4; if (node_snr(c->id.pub_key, s4)) { static const char* q[5] = { "", "weak", "fair", "fair", "good" }; snprintf(snr, sizeof(snr), "Last SNR %.1f dB (%s)\n", s4 / 4.0f, q[sig_level(s4)]); } }
  int fo = snprintf(facts, sizeof(facts), "Heard %s · %s\n%s%s", heard, path, snr, pos);
  if (cd_more_open) snprintf(facts + fo, sizeof(facts) - fo, "\nKey %02X%02X%02X%02X%02X%02X",
                             c->id.pub_key[0], c->id.pub_key[1], c->id.pub_key[2], c->id.pub_key[3], c->id.pub_key[4], c->id.pub_key[5]);
  set_text(cd_facts, facts);
  refresh_check(c);

  // buttons: request buttons off while a request is queued or on the air (MeshCore keeps one pending)
  bool req_ok = !MSCmd::busy() && !ping_active(cd_pub);
  bool trace_ok = !T->traceWaiting();
  uint32_t sig = action_sig(c, li, admin, req_ok, trace_ok);
  if (sig != cd_sig) {
    cd_sig = sig;
    lv_obj_clean(cd_actions);
    bool trace_ok_here = trace_ok && hops >= 0 && (rpt || hops > 0);
    if (rpt) {
      add_btn(cd_actions, A_LOGIN, li ? LV_SYMBOL_REFRESH " Log in again" : LV_SYMBOL_KEYBOARD " Log in", !li, req_ok);
      add_btn(cd_actions, A_STATUS, LV_SYMBOL_LIST " Status", li, req_ok);   // v2: Ping dropped (it was a status request)
      add_btn(cd_actions, A_TELEM, LV_SYMBOL_CHARGE " Telemetry", false, req_ok);
      add_btn(cd_actions, A_NEIGH, LV_SYMBOL_SHUFFLE " Neighbors", false, req_ok);
      add_btn(cd_actions, A_TRACE, LV_SYMBOL_GPS " Trace", false, trace_ok_here);
    } else if (room) {
      add_btn(cd_actions, A_MSG, LV_SYMBOL_ENVELOPE " Message", true, true);
      add_btn(cd_actions, A_LOGIN, li ? LV_SYMBOL_REFRESH " Log in again" : LV_SYMBOL_KEYBOARD " Log in", false, req_ok);
      add_btn(cd_actions, A_STATUS, LV_SYMBOL_LIST " Status", false, req_ok);
      if (hops > 0) add_btn(cd_actions, A_TRACE, LV_SYMBOL_GPS " Trace path", false, trace_ok_here);
    } else if (sensor) {
      add_btn(cd_actions, A_LOGIN, li ? LV_SYMBOL_REFRESH " Log in again" : LV_SYMBOL_KEYBOARD " Log in", !li, req_ok);
      add_btn(cd_actions, A_TELEM, LV_SYMBOL_CHARGE " Telemetry", li, req_ok);
      if (hops > 0) add_btn(cd_actions, A_TRACE, LV_SYMBOL_GPS " Trace path", false, trace_ok_here);
    } else {   // companion (or unknown type)
      add_btn(cd_actions, A_MSG, LV_SYMBOL_ENVELOPE " Message", true, chat || c->type == ADV_TYPE_NONE);
      add_btn(cd_actions, A_TELEM, LV_SYMBOL_CHARGE " Telemetry", false, req_ok);
      if (hops > 0) add_btn(cd_actions, A_TRACE, LV_SYMBOL_GPS " Trace path", false, trace_ok_here);
      if (has_pos(*c)) add_btn(cd_actions, A_MAP, LV_SYMBOL_GPS " On map", false, true);
    }

    if (can_login) add_btn(cd_actions, A_CMD, LV_SYMBOL_KEYBOARD " Commands", admin, true);

    // admin panel (repeaters and rooms run MeshCore's CommonCLI). Serial-only commands are not offered.
    if ((rpt || room) && admin) {
      lv_obj_remove_flag(cd_admin, LV_OBJ_FLAG_HIDDEN);
      lv_obj_clean(cd_admin_grid);
      add_btn(cd_admin_grid, A_ADMIN, cd_admin_open ? LV_SYMBOL_DOWN " Quick commands" : LV_SYMBOL_RIGHT " Quick commands", false, true, 1);
      if (cd_admin_open) {
      add_btn(cd_admin_grid, AD_CLOCK, "Clock", false, true);
      if (clock_ok()) add_btn(cd_admin_grid, AD_SYNC, "Sync clock", false, true);
      add_btn(cd_admin_grid, AD_ADVERT, "Flood advert", false, true);
      add_btn(cd_admin_grid, AD_ZEROHOP, "Zero-hop", false, true);
      add_btn(cd_admin_grid, AD_VER, "Version", false, true);
      add_btn(cd_admin_grid, AD_RADIO, "Radio", false, true);
      add_btn(cd_admin_grid, AD_TX, "TX power", false, true);
      if (rpt) { int st = repeat_state(); add_btn(cd_admin_grid, AD_REPEAT, st < 0 ? "Repeat" : st ? "Repeat: on" : "Repeat: off", st == 0, true); }
      add_btn(cd_admin_grid, AD_POS, "Set position", false, true);
      add_btn(cd_admin_grid, AD_OWNER, "Owner info", false, !rpt || fw < 2 || req_ok);
      add_btn(cd_admin_grid, AD_CLEAR, "Clear stats", false, true);
      lv_obj_t* rb = add_btn(cd_admin_grid, AD_REBOOT, "Reboot", false, true);
      lv_obj_set_style_text_color(lv_obj_get_child(rb, 0), C(C_DANGER), 0);
      }
    } else lv_obj_add_flag(cd_admin, LV_OBJ_FLAG_HIDDEN);

    // secondary actions
    lv_obj_clean(cd_more);
    add_btn(cd_more, A_MORE, cd_more_open ? LV_SYMBOL_DOWN " Less" : LV_SYMBOL_RIGHT " More", false, true, 1);
    if (cd_more_open) {
    if (!can_login) add_btn(cd_more, A_CMD, LV_SYMBOL_KEYBOARD " Commands", false, true);
    if (!chat && c->type != ADV_TYPE_NONE && has_pos(*c)) add_btn(cd_more, A_MAP, LV_SYMBOL_GPS " On map", false, true);
    add_btn(cd_more, A_RESET, LV_SYMBOL_REFRESH " Reset path", false, hops >= 0);
    add_btn(cd_more, A_SHARE, LV_SYMBOL_UPLOAD " Share", false, true);
    add_btn(cd_more, A_FAV, c->isFav() ? LV_SYMBOL_CLOSE " Unfavorite" : LV_SYMBOL_OK " Favorite", false, true);
    lv_obj_t* rm = add_btn(cd_more, A_REMOVE, LV_SYMBOL_TRASH " Remove", false, true);
    lv_obj_set_style_text_color(lv_obj_get_child(rm, 0), C(C_DANGER), 0);
    }
  }

  // answer card
  static char* buf = nullptr;   // 3 KB (a trace over many hops, by name): PSRAM, not the loop task's stack
  if (!buf) buf = (char*) heap_caps_malloc(3000, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!buf) return;
  bool more = false;
  bool any = render_result(buf, 3000, &more);
  if (any) {
    set_text(cd_res_lbl, buf);
    lv_obj_remove_flag(cd_res, LV_OBJ_FLAG_HIDDEN);
    trace_vis_update(cd_trace_vis, cd_view == V_TRACE ? cd_pub : nullptr);
  } else lv_obj_add_flag(cd_res, LV_OBJ_FLAG_HIDDEN);
  uint32_t rsig = (uint32_t)more << 1 | (uint32_t)req_ok;
  if (rsig != cd_res_sig) {
    cd_res_sig = rsig;
    lv_obj_clean(cd_res_btns);
    if (more) button(cd_res_btns, 96, 28, C_SURF_HI, C_TEXT, LV_SYMBOL_DOWN " More", action_cb, (void*)(intptr_t)A_NB_MORE);
  }
  if (more) lv_obj_remove_flag(cd_res_btns, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(cd_res_btns, LV_OBJ_FLAG_HIDDEN);
}

// seconds shown on the answer card, so the countdown ticks without rebuilding anything
static int cd_countdown() {
  switch (cd_view) {
    case V_LOGIN: return MSCmd::secondsLeft(MSCmd::RQ_LOGIN);
    case V_STATUS: return MSCmd::secondsLeft(MSCmd::RQ_STATUS);
    case V_TELEMETRY: return MSCmd::secondsLeft(MSCmd::RQ_TELEMETRY);
    case V_NEIGHBOURS: return MSCmd::secondsLeft(MSCmd::RQ_NEIGHBOURS);
    case V_OWNER: return MSCmd::secondsLeft(MSCmd::RQ_OWNER);
    case V_TRACE: { const UITask::TraceResult& tr = T->lastTrace(); return T->traceWaiting() ? (int)((tr.timeout_ms - (millis() - tr.started_ms)) / 1000) : -1; }
    default: return -1;
  }
}

// ------------------------------------------------------------------ discovery
// A run listens 8 s for answers to one zero-hop discovery request (UITask::startDiscovery, also used by the signal
// probe). Each finished run goes into a 10-entry history (PSRAM). Nodes never seen in any run and not contacts are
// "new"; the keys seen are kept in NVS (msdisc/seen, 128 x 8 bytes) so "new" survives a restart.
static const uint32_t DV_LISTEN_MS = 8000;
struct DvRun { uint32_t ts; uint8_t count, new_count, new_rpt; };
static DvRun* dv_hist = nullptr; static int dv_hist_n = 0;          // ring of 10
static uint8_t (*dv_seen)[8] = nullptr; static int dv_seen_n = 0;   // 128, oldest replaced
static uint8_t (*dv_new)[8] = nullptr; static int dv_new_n = 0;     // new in the newest finished run (24)
static uint32_t dv_done_start = 0;   // start time of the run already put in the history
static int dv_new_unacked = 0;
static bool dv_seen_loaded = false;
static lv_obj_t *dv_list, *dv_status, *dv_bar, *dv_bar_fill;
static uint8_t dv_trace_prefix[8]; static bool dv_trace_mine = false;

static void dv_alloc() {
  if (!dv_hist) dv_hist = (DvRun*) heap_caps_calloc(10, sizeof(DvRun), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!dv_seen) dv_seen = (uint8_t (*)[8]) heap_caps_calloc(128, 8, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!dv_new) dv_new = (uint8_t (*)[8]) heap_caps_calloc(24, 8, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (dv_seen && !dv_seen_loaded) {
    dv_seen_loaded = true;
    Preferences p;
    if (p.begin("msdisc", true)) {
      size_t n = p.getBytesLength("seen");
      if (n && n <= 128 * 8 && n % 8 == 0) { p.getBytes("seen", dv_seen, n); dv_seen_n = n / 8; }
      p.end();
    }
  }
}
static bool dv_is_seen(const uint8_t* k) { if (dv_seen) for (int i = 0; i < dv_seen_n && i < 128; i++) if (memcmp(dv_seen[i], k, 8) == 0) return true; return false; }
static bool dv_in_new(const uint8_t* k) { if (dv_new) for (int i = 0; i < dv_new_n; i++) if (memcmp(dv_new[i], k, 8) == 0) return true; return false; }
static bool dv_running() { uint32_t s = T->discoveryStartedMs(); return s && s != dv_done_start && millis() - s < DV_LISTEN_MS; }
static bool dv_is_new(const uint8_t* k) {
  if (the_mesh.lookupContactByPubKey(k, 8)) return false;
  return dv_running() || T->discoveryStartedMs() != dv_done_start ? !dv_is_seen(k) : dv_in_new(k);
}

int discover_new_count() { return dv_new_unacked; }
void discover_ack_new() { dv_new_unacked = 0; }

static void dv_begin() {
  dv_alloc();
  if (!T->startDiscovery()) toast("Discover", "Not sent: radio busy, try again", -1);
}

static void dv_finish(uint32_t start) {
  dv_done_start = start;
  if (!dv_hist || !dv_seen || !dv_new) return;
  UITask::Discovered d[24];
  int n = T->discovered(d, 24);
  int nn = 0, nr = 0; bool changed = false;
  dv_new_n = 0;
  for (int i = 0; i < n; i++) {
    bool contact = the_mesh.lookupContactByPubKey(d[i].prefix, 8) != nullptr;
    if (!dv_is_seen(d[i].prefix)) {
      if (!contact) { memcpy(dv_new[dv_new_n++], d[i].prefix, 8); nn++; if (d[i].type == ADV_TYPE_REPEATER) nr++; }
      memcpy(dv_seen[dv_seen_n % 128], d[i].prefix, 8); dv_seen_n++; changed = true;
      if (dv_seen_n >= 256) dv_seen_n = 128;   // keep the index small; the table is full from here on
    }
  }
  DvRun& r = dv_hist[dv_hist_n % 10]; r.ts = rtc_clock.getCurrentTime(); r.count = n; r.new_count = nn; r.new_rpt = nr; dv_hist_n++;
  if (changed) {
    Preferences p;
    if (p.begin("msdisc", false)) { p.putBytes("seen", dv_seen, (dv_seen_n < 128 ? dv_seen_n : 128) * 8); p.end(); }
  }
  // the person looking at Discover sees the "new" marks; otherwise the status bar can show them
  if (cur_page != P_DISCOVER) dv_new_unacked += nr;
  list_dirty = true;
}

static void dv_back(lv_event_t* e) { (void)e; nav_back(); }
static void dv_again(lv_event_t* e) { (void)e; discover_ack_new(); dv_begin(); refresh_discover(); }

void build_discover() {
  lv_obj_t* p = pages[P_DISCOVER] = make_page(true);
  lv_obj_t* h = header(p, "Discover", dv_back, nullptr, nullptr, &dv_status);
  lv_obj_t* b = button(h, 76, 28, C_ACCENT, C_ON_ACCENT, LV_SYMBOL_LOOP " Scan", dv_again, nullptr);
  lv_obj_align(b, LV_ALIGN_RIGHT_MID, -4, 0);
  lv_obj_set_width(lv_obj_get_child(h, 1), SW - 130);
  lv_obj_set_width(dv_status, SW - 134); lv_label_set_long_mode(dv_status, LV_LABEL_LONG_DOT);
  // progress of the 8 s listening window
  dv_bar = box(p, SW, 3, C_SURF_HI);
  lv_obj_set_pos(dv_bar, 0, 34);
  dv_bar_fill = box(dv_bar, 0, 3, C_ACCENT);
  dv_list = scroll_list(p, SW, FH() - 37);
  lv_obj_set_pos(dv_list, 0, 37);
  dv_alloc();
}

static void dv_status_update() {
  uint32_t s = T->discoveryStartedMs();
  UITask::Discovered d[24];
  int n = T->discovered(d, 24);
  if (dv_running()) {
    uint32_t el = millis() - s;
    lv_label_set_text_fmt(dv_status, "%d s · %d answered", (int)((DV_LISTEN_MS - el + 999) / 1000), n);
    lv_obj_set_width(dv_bar_fill, (int32_t)((uint64_t)SW * el / DV_LISTEN_MS));
    lv_obj_remove_flag(dv_bar, LV_OBJ_FLAG_HIDDEN);
  } else {
    lv_obj_add_flag(dv_bar, LV_OBJ_FLAG_HIDDEN);
    if (!s) lv_label_set_text(dv_status, "Direct range");
    else {
      int nn = 0; for (int i = 0; i < n; i++) if (dv_is_new(d[i].prefix)) nn++;
      if (nn) lv_label_set_text_fmt(dv_status, "%d answered · %d new", n, nn);
      else lv_label_set_text_fmt(dv_status, "%d answered", n);
    }
  }
}

// link quality from SNR (dB); bars 0-4
static int snr_bars(int snr4) { float s = snr4 / 4.0f; return s >= 5 ? 4 : s >= 0 ? 3 : s >= -7 ? 2 : s >= -12 ? 1 : 0; }
static const char* snr_word(int snr4) { static const char* w[5] = { "Edge", "Weak", "Fair", "Good", "Excellent" }; return w[snr_bars(snr4)]; }
static lv_obj_t* bars(lv_obj_t* parent, int snr4) {
  lv_obj_t* g = box(parent, 4 * 4, 12, NONE);
  int k = snr_bars(snr4);
  for (int i = 0; i < 4; i++) {
    int hgt = 3 + i * 3;
    lv_obj_t* b = box(g, 3, hgt, i < k ? (k >= 3 ? C_GOOD : k == 2 ? C_BEACON : C_DANGER) : C_SURF_HST, 1);
    lv_obj_set_pos(b, i * 4, 12 - hgt);
  }
  return g;
}

static void dv_open(lv_event_t* e) {
  const uint8_t* k = (const uint8_t*) lv_event_get_user_data(e);
  ContactInfo* c = the_mesh.lookupContactByPubKey(k, 8);
  if (c) open_contact(c->id.pub_key);
  else toast("Not a contact yet", "It answered, but it is not in your contacts yet", -1);
}
static void dv_ping(lv_event_t* e) {
  const uint8_t* k = (const uint8_t*) lv_event_get_user_data(e);
  ContactInfo* c = the_mesh.lookupContactByPubKey(k, 8);
  if (!c) return;
  ping_repeater(c->id.pub_key); open_cmdline(c->id.pub_key);   // the result is a line there
}
static void dv_trace(lv_event_t* e) {
  const uint8_t* k = (const uint8_t*) lv_event_get_user_data(e);
  ContactInfo* c = the_mesh.lookupContactByPubKey(k, 8);
  if (c) { open_contact(c->id.pub_key); do_trace(); refresh_contact(); return; }
  // not a contact: it answered a zero-hop request, so it is a direct neighbour; trace to it and back
  uint8_t path[1] = { k[0] };
  if (!T->startTrace(path, 1, k)) { toast("Trace", "Not sent: radio busy, try again", -1); return; }
  memcpy(dv_trace_prefix, k, 8); dv_trace_mine = true;
  refresh_discover();
}

void discover_release() { if (cur_page != P_DISCOVER && dv_list) lv_obj_clean(dv_list); }
void refresh_discover() {
  dv_alloc();
  static UITask::Discovered* d = nullptr;   // the rows' user data points in here: it must outlive this call
  if (!d) d = (UITask::Discovered*) heap_caps_calloc(24, sizeof(UITask::Discovered), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!d) return;
  int n = T->discovered(d, 24);
  // strongest link first: a link is as good as its weaker direction
  std::sort(d, d + n, [](const UITask::Discovered& a, const UITask::Discovered& b) {
    return (a.snr_out4 < a.snr_in4 ? a.snr_out4 : a.snr_in4) > (b.snr_out4 < b.snr_in4 ? b.snr_out4 : b.snr_in4); });
  dv_status_update();
  lv_obj_clean(dv_list);

  // trace started here for a node that is not a contact
  const UITask::TraceResult& tr = T->lastTrace();
  if (dv_trace_mine && tr.started_ms && memcmp(tr.key, dv_trace_prefix, 6) == 0) {
    char t[140], nm[56]; hop_name(dv_trace_prefix, 3, nm, sizeof(nm), "");
    if (tr.at_ms && tr.len) snprintf(t, sizeof(t), "Trace to %s: it heard us %+.1f dB, we heard it back %+.1f dB", nm, tr.snrs[0] / 4.0f, tr.snrs[tr.len] / 4.0f);
    else if (T->traceWaiting()) snprintf(t, sizeof(t), "Trace to %s: waiting...", nm);
    else snprintf(t, sizeof(t), "Trace to %s: no answer", nm);
    lv_obj_t* l = label(dv_list, &ms_font_11, C_ACCENT, t); lv_obj_set_width(l, SW); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP); lv_obj_set_style_pad_all(l, 6, 0);
  }

  for (int i = 0; i < n; i++) {
    ContactInfo* c = the_mesh.lookupContactByPubKey(d[i].prefix, 8);
    bool rpt = d[i].type == ADV_TYPE_REPEATER, nw = dv_is_new(d[i].prefix);
    int weak = d[i].snr_out4 < d[i].snr_in4 ? d[i].snr_out4 : d[i].snr_in4;
    bool tall = rpt;   // the name has the whole first line, Ping and Trace stand under it
    lv_obj_t* r = box(dv_list, SW, tall ? 68 : 54, NONE);
    pressable(r);
    lv_obj_set_style_border_side(r, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_color(r, C(C_SURF_HI), 0);
    lv_obj_set_style_border_width(r, 1, 0);
    lv_obj_add_event_cb(r, dv_open, LV_EVENT_CLICKED, d[i].prefix);
    lv_obj_t* tg = box(r, 32, 32, c ? C_SURF_HI : C_SURF, 7);
    lv_obj_align(tg, LV_ALIGN_LEFT_MID, 6, 0);
    lv_obj_t* tl = label(tg, &ms_font_11, type_color(d[i].type), type_tag(d[i].type)); lv_obj_center(tl);
    int tw = SW - 46 - (rpt ? 104 : 8);   // repeaters: Ping and Trace side by side on the right
    char title[48], line2[64];
    if (c) snprintf(title, sizeof(title), "%s%s", nw ? "NEW " : "", c->name);
    else snprintf(title, sizeof(title), "%s%02X%02X%02X%02X · not a contact", nw ? "NEW " : "", d[i].prefix[0], d[i].prefix[1], d[i].prefix[2], d[i].prefix[3]);
    lv_obj_t* t = label(r, &ms_font_13, nw ? C_GOOD : C_TEXT, title);
    lv_obj_set_size(t, tall ? SW - 54 : tw, lv_font_get_line_height(&ms_font_13)); lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    lv_obj_set_pos(t, 46, 2);
    // the verdict weighs both directions against what this SF can still decode (MSRfMath, the old "Hear me" test)
    MSRf::Verdict vd = MSRf::hearVerdict(d[i].snr_out4 / 4.0f, d[i].snr_in4 / 4.0f, T->prefs()->sf);
    if (tall) snprintf(line2, sizeof(line2), "%s", MSRf::verdictShort(vd));   // the RPT tag already says what it is
    else snprintf(line2, sizeof(line2), "%s · %s", type_name(d[i].type), MSRf::verdictText(vd));
    (void)weak;
    lv_obj_t* s2 = label(r, &ms_font_11, C_MUTED, line2);
    lv_obj_set_size(s2, tw, lv_font_get_line_height(&ms_font_11)); lv_label_set_long_mode(s2, LV_LABEL_LONG_DOT);
    lv_obj_set_pos(s2, 46, tall ? 26 : 20);
    // both directions: how well it heard us, how well we heard it
    lv_obj_t* row = box(r, SW - 50, 14, NONE);
    lv_obj_set_pos(row, 46, tall ? 50 : 36);
    flex(row, LV_FLEX_FLOW_ROW, 4, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END);
    label(row, &ms_font_11, C_MUTED, "us");
    bars(row, d[i].snr_out4);
    lv_obj_t* v1 = label(row, &ms_font_11, C_TEXT, ""); lv_label_set_text_fmt(v1, "%+.1f", d[i].snr_out4 / 4.0f);
    label(row, &ms_font_11, C_MUTED, " we");
    bars(row, d[i].snr_in4);
    lv_obj_t* v2 = label(row, &ms_font_11, C_TEXT, ""); lv_label_set_text_fmt(v2, "%+.1f dB", d[i].snr_in4 / 4.0f);
    if (rpt) {   // shortcuts: Ping needs it as a contact (login + status); Trace works for any direct neighbour
      bool can = !MSCmd::busy();
      lv_obj_t* pb = button(r, 48, 26, C_SURF_HI, C_TEXT, "Ping", dv_ping, d[i].prefix);
      lv_obj_align(pb, LV_ALIGN_TOP_RIGHT, -54, tall ? 21 : 3);
      set_enabled(pb, c != nullptr && can && !ping_active(c->id.pub_key));
      lv_obj_t* tb = button(r, 48, 26, C_SURF_HI, C_TEXT, "Trace", dv_trace, d[i].prefix);
      lv_obj_align(tb, LV_ALIGN_TOP_RIGHT, -4, tall ? 21 : 3);
      set_enabled(tb, !T->traceWaiting());
    }
  }
  if (n == 0) {
    lv_obj_t* l = label(dv_list, &ms_font_13, C_MUTED, dv_running() ? "Asking nodes in direct range to answer (no hops). Answers arrive within a few seconds."
                                                                   : T->discoveryStartedMs() ? "No node answered. Move to open ground or higher up, then tap Scan." : "Tap Scan to ask nodes in direct range to answer.");
    lv_obj_set_width(l, SW - 20); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP); lv_obj_set_style_pad_all(l, 10, 0);
  }
  // earlier runs, newest first
  int hn = dv_hist ? (dv_hist_n < 10 ? dv_hist_n : 10) : 0;
  if (hn) {
    char t[400]; int o = snprintf(t, sizeof(t), "Recent runs");
    for (int i = 0; i < hn; i++) {
      const DvRun& r = dv_hist[(dv_hist_n - 1 - i) % 10];
      char clk[12]; fmt_clock_ampm(clk, sizeof(clk), r.ts);
      o += snprintf(t + o, sizeof(t) - o, "\n%s  %u answered%s", clk, r.count, "");
      if (r.new_count) o += snprintf(t + o, sizeof(t) - o, " · %u new (%u repeater%s)", r.new_count, r.new_rpt, r.new_rpt == 1 ? "" : "s");
    }
    lv_obj_t* l = label(dv_list, &ms_font_11, C_MUTED, t);
    lv_obj_set_width(l, SW - 20); lv_obj_set_style_pad_all(l, 10, 0);
  }
}

// ------------------------------------------------------------------ loop
void nodes_loop(uint32_t now) {
  // a discovery run's window ended: put it in the history (whoever started it)
  uint32_t ds = T->discoveryStartedMs();
  if (ds && ds != dv_done_start && now - ds >= DV_LISTEN_MS) { dv_alloc(); dv_finish(ds); }

  // the answer to a plain command (reset path, share, favourite, remove)
  if (ack_wait_cmd) {
    if (MSCmd::ackSeq() != ack_wait_seq && MSCmd::ackCmd() == ack_wait_cmd) {
      if (MSCmd::ackOk()) toast(ack_wait_title, ack_wait_ok, -1);
      else if (ack_wait_cmd == MSCmd::C_SHARE_CONTACT && MSCmd::ackErr() == 3) toast("Not shared", "This radio has not heard an advert from it yet", -1);   // MeshCore sends the last advert it kept
      else { char t[64]; snprintf(t, sizeof(t), "Not done: %s", MSCmd::errText(MSCmd::ackErr())); toast(ack_wait_title, t, -1); }
      ack_wait_cmd = 0; list_dirty = true; cd_sig = 0;
    } else if (now - ack_wait_t0 > 3000) { toast(ack_wait_title, "No answer from the radio", -1); ack_wait_cmd = 0; }
  }
  static uint32_t seen_drop = 0;
  if (MSCmd::dropped() != seen_drop) { seen_drop = MSCmd::dropped(); toast("Radio busy", "A command was dropped (queue full). Try again.", -1); }

  static uint32_t last = 0;
  if (now - last < 200) return;
  last = now;
  if (cur_page == P_CONTACT && cd_valid) {
    int secs = cd_countdown();
    // refresh as soon as an answer arrives (or a countdown second passes), not only on the 2 s timer
    if (MSCmd::seq() != cd_seen_seq || T->changeSeq() != cd_seen_tseq || secs != cd_seen_secs || MSNetStats::checkup().seq != cd_seen_ck) { cd_seen_secs = secs; refresh_contact(); }
  } else if (cur_page == P_DISCOVER) {
    static bool was_running = false;
    bool r = dv_running();
    if (r || was_running) dv_status_update();
    if (was_running && !r) list_dirty = true;   // final state: "N answered", new marks
    was_running = r;
    // Ping / Trace shortcuts and the trace line change with these: rebuild the rows when they flip
    static bool was_busy = false, was_tracing = false;
    bool b = MSCmd::busy(), tw = T->traceWaiting();
    if (b != was_busy || tw != was_tracing) list_dirty = true;
    was_busy = b; was_tracing = tw;
  }
}

}  // namespace MSUI
