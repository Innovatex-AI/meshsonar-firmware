// Nodes: contact list (type filters, favourites, search, sort, recently heard including nodes that are not contacts yet),
// the contact page (facts, actions by node type, the answer to the current request, admin commands for repeaters and
// rooms, path / share / favourite / remove) and Discover (zero-hop discovery with a countdown, signal bars, shortcuts
// and a history of runs).
//
// Every request to another node goes through MSCmd's queue (MeshCore keeps one pending request), so the request buttons
// are disabled while one is queued or on the air, and the answer card shows a countdown until MSCmd's deadline.
#include "MSBig.h"
#include "MSRfMath.h"
#include "MSUIPriv.h"
#include "MSUnits.h"
#include "MSCmd.h"
#include "MSUplink.h"
#include "MSNetStats.h"
#include "MSIcons.h"
#ifdef MS_TDECK_UI
#include "MSKit.h"
#include "MSUIPeople.h"
#include "MSUIFocus.h"
#endif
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
    int h = l13 + l11 + KEYSZ(12, 6); if (h < KEYSZ(40, 36)) h = KEYSZ(40, 36);
    const int pad = KEYSZ(5, 3);
    lv_obj_t* r = box(list, SW, h, NONE);
    pressable(r);
    lv_obj_set_style_border_side(r, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_color(r, C(C_SURF_HI), 0);
    lv_obj_set_style_border_width(r, 1, 0);
    lv_obj_t* b = icon_badge(r, type_icon(it.type), col, KEYSZ(28, 26));
    lv_obj_align(b, LV_ALIGN_LEFT_MID, 8, 0);
    int x = 44, tw = SW - x - 50;
    if (it.fav) { lv_obj_t* st = label(r, &ms_icons_14, C_BEACON, MSI_STAR); lv_obj_set_pos(st, x, pad + (l13 - 14) / 2); }
    lv_obj_t* t = label(r, &ms_font_13, it.contact ? C_TEXT : C_MUTED, it.name);
    lv_obj_set_size(t, tw - (it.fav ? 17 : 0), l13); lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    lv_obj_set_pos(t, x + (it.fav ? 17 : 0), pad);
    lv_obj_t* s = label(r, &ms_font_11, C_MUTED, it.info);
    lv_obj_set_size(s, tw, l11); lv_label_set_long_mode(s, LV_LABEL_LONG_DOT);
    lv_obj_set_pos(s, x, h - pad - 1 - l11);
    lv_obj_t* g = sig_bars(r, lvl);
    lv_obj_align(g, LV_ALIGN_TOP_RIGHT, -10, KEYSZ(6, 3));
    lv_obj_t* a = label(r, &ms_font_11, age_color(it.heard), age);
    lv_obj_align(a, LV_ALIGN_BOTTOM_RIGHT, -9, KEYSZ(-6, -2));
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

#ifndef MS_TDECK_UI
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
  lv_obj_t* b = button(parent, LV_SIZE_CONTENT, KEYSZ(28, 22), C_SURF_HI, C_MUTED, txt, cb, ud);
  lv_obj_set_style_pad_hor(b, 10, 0);
  lv_obj_set_style_radius(b, 14, 0);
  lv_obj_set_ext_click_area(b, 6);   // 40 px touch target
  lv_obj_set_style_text_font(lv_obj_get_child(b, 0), &ms_font_11, 0);
  return b;
}

void build_nodes() {
  lv_obj_t* p = pages[P_NODES] = make_page(false);
  // v2 Contacts header (40 px): [People | Nodes] segment, live count (when there is room), search, discover
  const int top = KEYSZ(40, 30), bh = KEYSZ(34, 24), fh = KEYSZ(36, 28);   // header, its buttons, filter row
  lv_obj_t* h = box(p, SW, top, C_BG);
  (void)nodes_back;   // Contacts is a tab: no back arrow
  lv_obj_t* db = button(h, 40, bh, C_AREA_NODES, C_ON_ACCENT, nullptr, disc_cb, nullptr);   // the tab's purple
  lv_obj_center(label(db, &ms_icons_22, C_ON_ACCENT, MSI_DISCOVER));
  lv_obj_align(db, LV_ALIGN_RIGHT_MID, -4, 0);
  lv_obj_set_ext_click_area(db, 3);
  lv_obj_t* sb = button(h, 40, bh, C_SURF_HI, C_TEXT, nullptr, search_cb, nullptr);
  lv_obj_center(label(sb, &ms_font_13, C_TEXT, "Find"));
  lv_obj_align(sb, LV_ALIGN_RIGHT_MID, -48, 0);
  lv_obj_set_ext_click_area(sb, 3);
  int segw = SW >= 260 ? 172 : 140;
  lv_obj_t* seg = box(h, segw, bh, C_SURF_HI, 17);
  lv_obj_align(seg, LV_ALIGN_LEFT_MID, 6, 0);
  for (int i = 0; i < 2; i++) {
    lv_obj_t* b = button(seg, segw / 2 - 2, bh - 4, C_SURF_HI, C_MUTED, i ? "Nodes" : "People", seg_cb, (void*)(intptr_t)i);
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
  lv_obj_t* row = box(p, SW, fh, NONE);
  lv_obj_set_pos(row, 0, top);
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
  n_list = scroll_list(p, SW, CH() - top - fh);
  lv_obj_set_pos(n_list, 0, top + fh);
  if (!portrait()) {   // cards two across
    lv_obj_set_flex_flow(n_list, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_all(n_list, 6, 0);
    lv_obj_set_style_pad_top(n_list, 0, 0);
    lv_obj_set_style_pad_row(n_list, KEYSZ(6, 1), 0);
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
    char t[48]; snprintf(t, sizeof(t), "Search \"%s\" · " MS_TAP_L " to clear", n_search);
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
    lv_obj_t* l = label(n_list, &ms_font_13, C_MUTED, n_search[0] ? "No contact matches." : "None here yet. " MS_TAP " the radar to discover repeaters nearby.");
    lv_obj_set_width(l, full_w() - 20); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP); lv_obj_set_style_pad_all(l, 10, 0);
  }
}


#else
// ------------------------------------------------------------------ list (T-Deck): one page, Contacts | Heard
static lv_obj_t *n_list = nullptr, *n_bar, *n_bar2, *n_selt, *n_seg, *n_chips, *n_find, *n_findt;
static int n_view = 0;            // 0 contacts, 1 heard
static int n_mode = 0;            // 0 all, 1 favorites, 2 people, 3 repeaters, 4 rooms, 5 sensors
static int n_sort = 0;            // 0 last heard, 1 name, 2 distance, 3 hops (NVS msnodes/sort)
static char n_search[24] = ""; static bool n_finding = false;
static ContactInfo* n_cache = nullptr; static int n_count = 0;
static int16_t* n_idx = nullptr; static float* n_km = nullptr;   // PSRAM: sort order, distance (km, -1 unknown)
static uint8_t (*sel)[32] = nullptr; static int sel_n = 0;       // chosen with a hold
static const int ROWS_MAX = 150;
Page discover_back = P_NODES;
static void dv_begin();
void open_discover(Page back_to) { discover_back = back_to; discover_ack_new(); dv_begin(); showPage(P_DISCOVER); }

static void sort_load() { Preferences p; if (p.begin("msnodes", true)) { n_sort = p.getUChar("sort", 0) % 4; p.end(); } }
static void sort_save() { Preferences p; if (p.begin("msnodes", false)) { p.putUChar("sort", n_sort); p.end(); } }
static void view_set(int v) { if (n_view == 1 && v != 1) heard().seenAll(); n_view = v; sel_n = 0; if (v == 1 && n_mode == 1) n_mode = 0; }
void nodes_view(int v) { view_set(v); n_search[0] = 0; n_finding = false; if (cur_page != P_NODES) showPage(P_NODES); else { refresh_nodes(); lv_obj_scroll_to_y(n_list, 0, LV_ANIM_OFF); } }
void nodes_segment(int s) { view_set(0); n_mode = s ? 3 : 0; if (pages[P_NODES] && cur_page == P_NODES) refresh_nodes(); }
void contacts_find() { view_set(0); n_mode = 0; n_search[0] = 0; n_finding = true; if (cur_page != P_NODES) { nav_root(P_NODES); showPage(P_NODES); } else refresh_nodes(); }
static void top() { lv_obj_scroll_to_y(n_list, 0, LV_ANIM_OFF); refresh_nodes(); }
static int sel_at(const uint8_t* k) { for (int i = 0; i < sel_n; i++) if (!memcmp(sel[i], k, 32)) return i; return -1; }
static void sel_flip(const uint8_t* k) {
  if (!sel) sel = (uint8_t (*)[32]) heap_caps_calloc(MAX_CONTACTS, 32, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!sel) return;
  int i = sel_at(k); if (i >= 0) { memcpy(sel[i], sel[sel_n - 1], 32); sel_n--; } else if (sel_n < MAX_CONTACTS) memcpy(sel[sel_n++], k, 32);
  refresh_nodes();
}
// typing looks for a name; Backspace takes a letter off, then closes the search
bool nodes_key(uint8_t c) {
  if (sel_n && (c == K_DEL || c == K_BACK)) { sel_n = 0; refresh_nodes(); return true; }
  size_t n = strlen(n_search);
  if (c == K_DEL && n) { n_search[n - 1] = 0; top(); return true; }
  if ((c == K_DEL || c == K_BACK) && n_finding) { n_search[0] = 0; n_finding = false; top(); return true; }
  if (c < 0x20 || c >= 0x7F || (c == ' ' && !n)) return false;
  if (n < sizeof(n_search) - 1) { n_search[n] = c; n_search[n + 1] = 0; }
  n_finding = true; top();
  return true;
}
static void sort_ask(lv_event_t*) {
  static const KAct K[4] = { { 0, MSI_CLOCK, "Last heard", K_NORMAL }, { 1, MSI_USER, "Name", K_NORMAL }, { 2, MSI_GPS, "Distance", K_NORMAL }, { 3, MSI_TRACE, "Hops", K_NORMAL } };
  KAct k[4]; memcpy(k, K, sizeof(k)); k[n_sort].st = K_MAIN;
  kit_sheet("Sort by", nullptr, k, 4, [](int i) { n_sort = i; sort_save(); top(); });
}
void build_nodes() {
  lv_obj_t* p = pages[P_NODES] = make_page(false);
  n_bar = kit_bar(p, SW, "", false);
  kit_bar_btn(n_bar, LV_SYMBOL_PLUS, K_MAIN, [](lv_event_t*) { add_contact_sheet(); });
  kit_bar_btn(n_bar, LV_SYMBOL_LIST, K_NORMAL, sort_ask);
  static const char* const V[2] = { "Contacts", "Heard" };
  n_seg = kit_chips(n_bar, SW - 74, V, 2, n_view, [](int i) { nodes_view(i); }); lv_obj_set_pos(n_seg, 0, -1);
  n_bar2 = kit_bar(p, SW, "", false, &n_selt);
  kit_bar_btn(n_bar2, LV_SYMBOL_CLOSE, K_NORMAL, [](lv_event_t*) { sel_n = 0; refresh_nodes(); });
  kit_bar_btn(n_bar2, LV_SYMBOL_TRASH, K_DANGER, [](lv_event_t*) { contacts_op(sel, sel_n, OP_REMOVE); sel_n = 0; refresh_nodes(); });
  kit_bar_btn(n_bar2, MSI_STAR, K_NORMAL, [](lv_event_t*) {
    bool all = true; for (int i = 0; i < sel_n; i++) { ContactInfo* c = the_mesh.lookupContactByPubKey(sel[i], 32); if (c && !c->isFav()) all = false; }
    contacts_op(sel, sel_n, all ? OP_UNFAV : OP_FAV); char t[40]; snprintf(t, sizeof(t), "%d contact%s", sel_n, sel_n == 1 ? "" : "s"); toast(all ? "No longer favorites" : "Favorites", t, -1); sel_n = 0; refresh_nodes();
  });
  static const char* const names[6] = { "All", "Favorites", "People", "Repeaters", "Rooms", "Sensors" };
  n_chips = kit_chips(p, SW, names, 6, n_mode, [](int i) { n_mode = i; top(); }); lv_obj_set_pos(n_chips, 0, 30);
  n_find = box(p, SW - 12, 24, C_SURF_HI, KIT_R); lv_obj_set_pos(n_find, 6, 33); lv_obj_set_style_border_width(n_find, 1, 0); lv_obj_set_style_border_color(n_find, C(C_ACCENT), 0);
  n_findt = label(n_find, &ms_font_13, C_TEXT, ""); lv_obj_set_size(n_findt, SW - 60, lv_font_get_line_height(&ms_font_13)); lv_label_set_long_mode(n_findt, LV_LABEL_LONG_DOT); lv_obj_align(n_findt, LV_ALIGN_LEFT_MID, 8, 0);
  lv_obj_t* x = kit_icon_btn(n_find, LV_SYMBOL_CLOSE, K_PLAIN, [](lv_event_t*) { n_search[0] = 0; n_finding = false; top(); }); lv_obj_set_height(x, 20); lv_obj_align(x, LV_ALIGN_RIGHT_MID, 0, 0);
  sort_load();
  n_list = scroll_list(p, SW, CH() - 60); lv_obj_set_pos(n_list, 0, 60);
  if (!n_cache) n_cache = (ContactInfo*) heap_caps_calloc(MAX_CONTACTS, sizeof(ContactInfo), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!n_idx) n_idx = (int16_t*) heap_caps_calloc(MAX_CONTACTS, sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!n_km) n_km = (float*) heap_caps_calloc(MAX_CONTACTS, sizeof(float), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!ns) { ns = (NodeSig*) heap_caps_calloc(NS_MAX, sizeof(NodeSig), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); MSUplink::addRawListener(heard_raw); MSUplink::setTapForced(true, 3); }   // every advert heard updates its node's signal
}
static bool type_fits(int t) { static const int TY[6] = { 0, 0, ADV_TYPE_CHAT, ADV_TYPE_REPEATER, ADV_TYPE_ROOM, ADV_TYPE_SENSOR }; return n_mode < 2 || t == TY[n_mode]; }
static bool name_fits(const uint8_t* k, const char* real) { return !n_search[0] || strcasestr(real, n_search) || strcasestr(person_name(k, ""), n_search); }
// "2 hops · 3.4 mi · 5m"
static void fmt_right(char* out, size_t n, int hops, float km, uint32_t at) {
  char a[12] = ""; if (at) fmt_age(a, sizeof(a), at); int o = 0; out[0] = 0;
  if (km >= 0 && n_sort == 2) { char d[16]; fmt_dist(d, sizeof(d), km); o += snprintf(out + o, n - o, "%s · ", d); }
  else if (hops >= 0) { if (hops) o += snprintf(out + o, n - o, "%d hop%s · ", hops, hops == 1 ? "" : "s"); else o += snprintf(out + o, n - o, "direct · "); }
  snprintf(out + o, n - o, "%s", a[0] ? a : "never");
}
// one person, repeater or room. btn: a button at the right end
static lv_obj_t* who_row(const char* icon, uint32_t col, const uint8_t* key, const char* real, bool fav, const char* right, uint32_t at, lv_event_cb_t cb, int i, const char* btn = nullptr, lv_event_cb_t bcb = nullptr) {
  const char* shown = person_name(key, real); char t[72];
  if (shown != real) snprintf(t, sizeof(t), "%s · %s", shown, real); else snprintf(t, sizeof(t), "%s", real[0] ? real : "No name");
  lv_obj_t* r = kit_row(n_list, icon, col, t, nullptr, right, cb, (void*)(intptr_t)i);
  lv_obj_t *tl = kit_row_title(r), *v = kit_row_right(r); int cut = 0, vw = lv_obj_get_style_width(v, 0);
  lbl_color(v, age_color(at));
  if (btn) { lv_obj_t* b = kit_btn(r, 44, nullptr, btn, K_MAIN, bcb, (void*)(intptr_t)i); lv_obj_set_height(b, 21); lv_obj_align(b, LV_ALIGN_RIGHT_MID, -5, 0); lv_obj_align(v, LV_ALIGN_RIGHT_MID, -55, 0); cut += 48; }
  if (fav) { lv_obj_t* s = label(r, &ms_icons_14, C_BEACON, MSI_STAR); lv_obj_align(s, LV_ALIGN_RIGHT_MID, -(vw + 13), 0); cut += 17; }
  if (cut) lv_obj_set_width(tl, lv_obj_get_style_width(tl, 0) - cut);
  return r;
}
static void contact_tap(lv_event_t* e) {
  static uint32_t held = 0;
  int i = (int)(intptr_t) lv_event_get_user_data(e); if (i < 0 || i >= n_count) return;
  if (lv_event_get_code(e) == LV_EVENT_LONG_PRESSED) { held = millis(); sel_flip(n_cache[i].id.pub_key); return; }
  if (millis() - held < 900) { held = 0; return; }   // the finger of the hold goes up
  if (sel_n) sel_flip(n_cache[i].id.pub_key); else open_contact(n_cache[i].id.pub_key);
}
static Who h_who;
static bool h_get(lv_event_t* e) {
  int i = (int)(intptr_t) lv_event_get_user_data(e); if (i < 0 || i >= heard().count()) return false;
  const MSPeople::Heard& h = heard().at(n_idx[i]); memset(&h_who, 0, sizeof(h_who)); memcpy(h_who.key, h.key, 32); strlcpy(h_who.name, h.name, 32); h_who.type = h.type; h_who.hops = h.hops; h_who.last = h.last; h_who.lat = h.lat; h_who.lon = h.lon; h_who.src = 1;
  return true;
}
static void heard_add_tap(lv_event_t* e) { if (h_get(e)) who_add(h_who, false); }
static void heard_tap(lv_event_t* e) {
  if (!h_get(e)) return;
  if (is_contact(h_who.key)) { open_contact(h_who.key); return; }
  char s[80], a[12], k[13]; fmt_age(a, sizeof(a), h_who.last); hex6(h_who.key, k); k[8] = 0;
  snprintf(s, sizeof(s), "%s · heard %s%s · key %s", type_name(h_who.type), a, strcmp(a, "now") ? " ago" : "", k);
  bool chat = h_who.type == ADV_TYPE_CHAT || h_who.type == ADV_TYPE_ROOM;
  const MSPeople::Rec* r = people().find(h_who.key); KAct A[5]; int n = 0;
  A[n++] = { 0, LV_SYMBOL_PLUS, "Add contact", K_MAIN };
  if (chat) A[n++] = { 1, MSI_CHATS, "Add and message", K_NORMAL };
  if (h_who.lat || h_who.lon) A[n++] = { 2, MSI_MAP, "Show on map", K_NORMAL };
  A[n++] = { 3, LV_SYMBOL_EDIT, "Nickname", K_NORMAL };
  if (chat) A[n++] = { 4, LV_SYMBOL_CLOSE, r && r->blocked ? "Unblock" : "Block", K_DANGER };
  kit_sheet(person_name(h_who.key, h_who.name), s, A, n, [](int i) {
    if (i < 2) who_add(h_who, i == 1);
    else if (i == 2) map_show_point(h_who.lat / 1e6, h_who.lon / 1e6, h_who.name);
    else if (i == 3) ask_nick(h_who.key, h_who.name); else ask_block(h_who.key, h_who.name);
  });
}
void nodes_release() { if (cur_page != P_NODES && n_list) { lv_obj_clean(n_list); sel_n = 0; if (n_view == 1) heard().seenAll(); } }

// A long list is made in small pieces: what is in view now, the rest a few rows at a time, so a tap is never kept waiting. The list is
// left alone while nothing shown on it changed.
static int lz_i = 0, lz_n = 0, lz_left = 0, lz_used = 0; static uint32_t lz_sig = 0;
static uint32_t lz_mix(uint32_t h, const void* d, size_t n) { const uint8_t* b = (const uint8_t*)d; while (n--) h = (h ^ *b++) * 16777619u; return h; }
static int nodes_row_h() { return look_.row == 2 ? 0 : LV_MAX((CH() - 60) / 6, lv_font_get_line_height(&ms_font_13) + 7); }   // six in view
static void lz_row(int j) {
  char r[48];
  if (n_view) {
    const MSPeople::Heard& x = heard().at(n_idx[j]); fmt_right(r, sizeof(r), x.hops == 0xFF ? -1 : x.hops, n_km[n_idx[j]], x.last);
    bool in = is_contact(x.key);
    who_row(type_icon(x.type), x.seen ? (in ? type_area(x.type) : C_MUTED) : C_GOOD, x.key, x.name, false, r, x.last, heard_tap, j, in ? nullptr : "Add", heard_add_tap);
    return;
  }
  int i = n_idx[j]; ContactInfo& ci = n_cache[i]; bool on = sel_n && sel_at(ci.id.pub_key) >= 0;
  fmt_right(r, sizeof(r), path_hops(ci), n_km[i], ci.lastmod);
  const MSPeople::Rec* pr = people().find(ci.id.pub_key);
  lv_obj_t* o = who_row(on ? MSI_CHECK : type_icon(ci.type), on ? C_ACCENT : pr && pr->blocked ? C_DANGER : type_area(ci.type), ci.id.pub_key, ci.name, ci.isFav(), r, ci.lastmod, contact_tap, i);
  lv_obj_add_event_cb(o, contact_tap, LV_EVENT_LONG_PRESSED, (void*)(intptr_t)i);
  if (on) { lv_obj_set_style_bg_color(o, C(C_SURF_HI), 0); lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0); }
}
static uint32_t lz_hash(int j) {
  char r[48]; uint32_t h = 2166136261u;
  if (n_view) { const MSPeople::Heard& x = heard().at(n_idx[j]); fmt_right(r, sizeof(r), x.hops, n_km[n_idx[j]], x.last); uint8_t f[2] = { x.seen, (uint8_t)is_contact(x.key) }; h = lz_mix(h, x.key, 6); h = lz_mix(h, f, 2); const char* n = person_name(x.key, x.name); h = lz_mix(h, n, strlen(n)); }
  else { int i = n_idx[j]; ContactInfo& c = n_cache[i]; fmt_right(r, sizeof(r), path_hops(c), n_km[i], c.lastmod); const MSPeople::Rec* pr = people().find(c.id.pub_key);
    uint8_t f[4] = { (uint8_t)c.isFav(), (uint8_t)(sel_n && sel_at(c.id.pub_key) >= 0), (uint8_t)(pr && pr->blocked), c.type }; h = lz_mix(h, c.id.pub_key, 6); h = lz_mix(h, f, 4); h = lz_mix(h, &i, sizeof(i)); const char* n = person_name(c.id.pub_key, c.name); h = lz_mix(h, n, strlen(n)); }
  return lz_mix(h, r, strlen(r));
}
static void lz_step(int rows) {
  kit_row_fit(nodes_row_h());
  while (lz_i < lz_n && rows-- > 0) { if (ui_mem_low()) { lz_left += lz_n - lz_i; lz_n = lz_i; break; } lz_row(lz_i++); }
  kit_row_fit(0);
  if (lz_i < lz_n || lz_n < 0) return;
  char t[64]; if (lz_left > 0) { snprintf(t, sizeof(t), "%d more: type a name", lz_left); kit_caption(n_list, t); }
  if (!n_view) { snprintf(t, sizeof(t), "%d of %d. Hold one to choose several.", lz_used, MAX_CONTACTS); lbl_color(kit_caption(n_list, t), C_MUTED); }
  lz_n = -1;   // done
}
// true: the list on the screen already shows this
static bool lz_same(int shown, int total) {
  uint32_t h = 2166136261u; int v[9] = { shown, total, n_view, n_mode, n_sort, lz_used, look_.row, theme_id, look_.accent }; h = lz_mix(h, v, sizeof(v)); h = lz_mix(h, n_search, strlen(n_search));
  for (int j = 0; j < shown; j++) { uint32_t x = lz_hash(j); h = lz_mix(h, &x, 4); }
  if (h == lz_sig && lv_obj_get_child_count(n_list)) return true;
  lz_sig = h; return false;
}
static void lz_start(int shown, int total, int y) {
  static lv_timer_t* t = nullptr;
  lz_i = 0; lz_n = shown; lz_left = total - shown;
  lz_step((y + CH()) / LV_MAX(nodes_row_h(), 20) + 2);
  if (!t) t = lv_timer_create([](lv_timer_t* q) { if (lz_n < 0 || cur_page != P_NODES || !n_list || !lv_obj_get_child_count(n_list)) { lv_timer_pause(q); return; } lz_step(5); }, 20, nullptr);
  lv_timer_resume(t);
}

static void fill_heard(bool me, double la, double lo, int y) {
  MSPeople::HeardList& h = heard(); int n = 0;
  for (int i = 0; i < h.count() && n < MAX_CONTACTS; i++) {
    const MSPeople::Heard& x = h.at(i); if (!type_fits(x.type) || !name_fits(x.key, x.name)) continue;
    n_km[i] = me && (x.lat || x.lon) ? (float) km_between(la, lo, x.lat / 1e6, x.lon / 1e6) : -1.0f; n_idx[n++] = i;
  }
  static MSPeople::HeardList* H; H = &h;
  if (n_sort == 1) std::stable_sort(n_idx, n_idx + n, [](int16_t a, int16_t b) { return strcasecmp(H->at(a).name, H->at(b).name) < 0; });
  else if (n_sort == 2) std::stable_sort(n_idx, n_idx + n, [](int16_t a, int16_t b) { float x = n_km[a], y = n_km[b]; return (x < 0) != (y < 0) ? y < 0 : x < y; });
  else if (n_sort == 3) std::stable_sort(n_idx, n_idx + n, [](int16_t a, int16_t b) { return H->at(a).hops < H->at(b).hops; });
  int shown = LV_MIN(n, n_finding ? 20 : ROWS_MAX);
  if (lz_same(shown, n)) return;
  lv_obj_clean(n_list);
  if (!n) { lz_n = -1; kit_empty(n_list, n_search[0] ? "Nobody by that name" : "Nothing heard yet", n_search[0] ? "Only names heard in an advert are here." : "Everyone whose advert reaches this radio is listed here, in your contacts or not."); }
  else lz_start(shown, n, y);
  lv_obj_update_layout(n_list); lv_obj_scroll_to_y(n_list, y, LV_ANIM_OFF);
}
void refresh_nodes() {
  if (!n_list || !n_cache || !n_idx || !n_km) return;
  auto show = [](lv_obj_t* o, bool on) { if (on) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN); };
  show(n_bar, !sel_n); show(n_bar2, sel_n); show(n_chips, !n_finding); show(n_find, n_finding);
  char t[64];
  if (sel_n) { snprintf(t, sizeof(t), "%d selected", sel_n); lbl_set(n_selt, t); }
  int used = 0;
  n_count = 0; ContactsIterator it = the_mesh.startContactsIterator(); ContactInfo c;
  while (it.hasNext(&the_mesh, c)) {
    if ((c.type == ADV_TYPE_NONE && !c.name[0]) || contact_going(c.id.pub_key)) continue;   // MeshCore's temporary entry for a region request
    used++;
    if (n_view || n_count >= MAX_CONTACTS || (n_mode == 1 && !c.isFav()) || !type_fits(c.type) || !name_fits(c.id.pub_key, c.name)) continue;
    n_cache[n_count++] = c;
  }
  snprintf(t, sizeof(t), "Contacts %d", used); kit_chips_text(n_seg, 0, t);
  int un = heard().unseen(); if (un) snprintf(t, sizeof(t), "Heard %d new", un); else strcpy(t, "Heard"); kit_chips_text(n_seg, 1, t);
  show(lv_obj_get_child(n_chips, 1), !n_view);   // nobody in Heard is a favorite
  kit_chips_set(n_seg, n_view); kit_chips_set(n_chips, n_mode);
  snprintf(t, sizeof(t), n_search[0] ? "%s_" : "Type a name", n_search); lbl_set(n_findt, t); lbl_color(n_findt, n_search[0] ? C_TEXT : C_MUTED);
  int y = lv_obj_get_scroll_y(n_list); lz_used = used;
  double la, lo; bool me = my_position(la, lo);
  if (n_view) { fill_heard(me, la, lo, y); return; }
  for (int i = 0; i < n_count; i++) { n_idx[i] = i; n_km[i] = me && has_pos(n_cache[i]) ? (float) km_between(la, lo, n_cache[i].gps_lat / 1e6, n_cache[i].gps_lon / 1e6) : -1.0f; }
  // sort an index, not the 150-byte contacts; unknown distance / no path go last
  switch (n_sort) {
    case 1: std::sort(n_idx, n_idx + n_count, [](int16_t a, int16_t b) { return strcasecmp(person_name(n_cache[a].id.pub_key, n_cache[a].name), person_name(n_cache[b].id.pub_key, n_cache[b].name)) < 0; }); break;
    case 2: std::sort(n_idx, n_idx + n_count, [](int16_t a, int16_t b) { float x = n_km[a], y = n_km[b]; if ((x < 0) != (y < 0)) return y < 0; return x < 0 ? n_cache[a].lastmod > n_cache[b].lastmod : x < y; }); break;
    case 3: std::sort(n_idx, n_idx + n_count, [](int16_t a, int16_t b) { int x = path_hops(n_cache[a]), y = path_hops(n_cache[b]); if ((x < 0) != (y < 0)) return y < 0; return x == y ? n_cache[a].lastmod > n_cache[b].lastmod : x < y; }); break;
    default: std::sort(n_idx, n_idx + n_count, [](int16_t a, int16_t b) { return n_cache[a].lastmod > n_cache[b].lastmod; }); break;
  }
  int shown = LV_MIN(n_count, n_finding ? 20 : ROWS_MAX);   // the rest is reached by typing: 350 rows would be 2,000 objects
  if (lz_same(shown, n_count)) return;
  lv_obj_clean(n_list);
  kit_row_fit(nodes_row_h());
  if (used >= MAX_CONTACTS * 9 / 10 && !n_finding) {
    snprintf(t, sizeof(t), used >= MAX_CONTACTS ? "Full: %d of %d" : "Nearly full: %d of %d", used, MAX_CONTACTS);
    lv_obj_t* r = kit_row(n_list, MSI_ALERT, C_BEACON, t, nullptr, "Clean up", [](lv_event_t*) { people_page(1); }); lbl_color(kit_row_right(r), C_ACCENT);
  }
  kit_row_fit(0);
  if (!n_count) {
    lz_n = -1;
    if (n_search[0]) kit_empty(n_list, "No contact by that name", "Look among everyone this radio has heard.", "Search Heard", [](lv_event_t*) { view_set(1); n_mode = 0; refresh_nodes(); });
    else if (n_mode == 1) kit_empty(n_list, "No favorites yet", "Hold a contact and press the star. Favorites are never replaced or cleaned up.");
    else kit_empty(n_list, "None here yet", "Contacts come from adverts. You can add anyone from Heard, by key or by link.", "Add contact", [](lv_event_t*) { add_contact_sheet(); });
  } else lz_start(shown, n_count, y);
  lv_obj_update_layout(n_list); lv_obj_scroll_to_y(n_list, y, LV_ANIM_OFF);
}

#endif
// ------------------------------------------------------------------ contact page
static uint8_t cd_pub[32]; static bool cd_valid = false;
static lv_obj_t *cd_ms, *cd_ms_head, *cd_ms_lbl;   // what MeshSonar knows (repeaters and rooms)
static uint32_t cd_seen_ms = 0;
#ifdef MS_TDECK_UI
static bool cd_top = true;   // another contact: its page starts at the top
#endif
static lv_obj_t *cd_title, *cd_sub, *cd_facts, *cd_actions, *cd_res, *cd_res_lbl, *cd_res_btns, *cd_admin, *cd_admin_grid, *cd_more, *cd_trace_vis;
enum View { V_NONE, V_LOGIN, V_STATUS, V_TELEMETRY, V_NEIGHBOURS, V_TRACE, V_CONSOLE, V_OWNER };
static int cd_view = V_NONE;
static uint32_t cd_seen_seq = 0, cd_seen_tseq = 0, cd_sig = 0, cd_res_sig = 0;
static int cd_seen_secs = -1;
// a plain command whose answer from this radio we wait for before saying it worked (reset path, share, favourite)
static uint8_t ack_wait_cmd = 0; static uint32_t ack_wait_seq = 0, ack_wait_t0 = 0; static char ack_wait_ok[64], ack_wait_title[16];

enum Act { A_MSG, A_LOGIN, A_STATUS, A_TELEM, A_NEIGH, A_TRACE, A_MAP, A_CMD, A_RESET, A_SHARE, A_FAV, A_REMOVE,
           A_NB_MORE, A_MORE, A_ADMIN,
           AD_CLOCK, AD_SYNC, AD_ADVERT, AD_ZEROHOP, AD_VER, AD_RADIO, AD_TX, AD_REPEAT, AD_POS, AD_OWNER, AD_CLEAR, AD_REBOOT
#ifdef MS_TDECK_UI
           , T_PATH, T_PING, T_PERM, T_NICK, T_NOTE, T_BLOCK, T_SHARE, T_DEL, T_QUICK
#endif
           };
#ifdef MS_TDECK_UI
static void path_sheet(); static void perm_sheet(); static void quick_sheet();
#endif

static bool cd_more_open = false, cd_admin_open = false;   // the folded buttons
static ContactInfo* cd_contact() { return cd_valid ? the_mesh.lookupContactByPubKey(cd_pub, 32) : nullptr; }
static bool cd_admin_now() { bool a = false; return MSCmd::loggedIn(cd_pub, &a) && a; }

void open_contact(const uint8_t* prefix) {
  ContactInfo* c = the_mesh.lookupContactByPubKey(prefix, 6);
  if (!c) return;
  if (!cd_valid || memcmp(cd_pub, c->id.pub_key, 32) != 0) {
    cd_view = V_NONE; cd_more_open = cd_admin_open = false;
#ifdef MS_TDECK_UI
    cd_top = true;
#endif
  }
  memcpy(cd_pub, c->id.pub_key, 32); cd_valid = true;
  cd_sig = 0;   // rebuild the buttons for this contact
  if (c->type == ADV_TYPE_REPEATER || c->type == ADV_TYPE_ROOM) MSNetStats::requestNodeFacts(c->id.pub_key);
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
#ifdef MS_TDECK_UI
    case T_PATH: path_sheet(); return;
    case T_PING: ping_repeater(cd_pub); open_cmdline(cd_pub); return;   // the answer is a line there
    case T_PERM: perm_sheet(); return;
    case T_QUICK: quick_sheet(); return;
    case T_NICK: ask_nick(cd_pub, c->name); return;
    case T_NOTE: ask_note(cd_pub, c->name); return;
    case T_BLOCK: ask_block(cd_pub, c->name); return;
    case T_SHARE: share_sheet(cd_pub); return;
    case T_DEL: { uint8_t k[1][32]; memcpy(k[0], cd_pub, 32); contacts_op(k, 1, OP_REMOVE); cd_valid = false; nav_back(); return; }
#endif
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

#ifndef MS_TDECK_UI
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
  // last heard, traffic, neighbors, share and battery from MeshSonar (Wi-Fi), as on the website and in the app.
  // Below the buttons: it arrives seconds after the page opens and must not move them under a finger
  cd_ms = box(body, SW - 12, LV_SIZE_CONTENT, C_SURF, 8);
  lv_obj_set_style_pad_all(cd_ms, 8, 0);
  flex(cd_ms, LV_FLEX_FLOW_COLUMN, 3, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  cd_ms_head = label(cd_ms, &ms_font_11, C_MUTED, "From MeshSonar");
  lv_obj_set_width(cd_ms_head, SW - 31);
  lv_label_set_long_mode(cd_ms_head, LV_LABEL_LONG_WRAP);
  cd_ms_lbl = label(cd_ms, &ms_font_11, C_TEXT, "");
  lv_obj_set_width(cd_ms_lbl, SW - 31);
  lv_label_set_long_mode(cd_ms_lbl, LV_LABEL_LONG_WRAP);
  lv_obj_add_flag(cd_ms, LV_OBJ_FLAG_HIDDEN);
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
  lv_obj_t* b = button(parent, w, KEYSZ(32, 25), primary ? C_ACCENT : C_SURF_HI, primary ? C_ON_ACCENT : C_TEXT, txt, action_cb, (void*)(intptr_t)id);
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

#else
static lv_obj_t *cd_body, *cd_rows; static lv_obj_t* cd_star;
void build_contact() {
  lv_obj_t* p = pages[P_CONTACT] = make_page(true);
  lv_obj_t* h = kit_bar(p, SW, "", true, &cd_title);
  cd_star = kit_bar_btn(h, MSI_STAR, K_PLAIN, action_cb, (void*)(intptr_t)A_FAV);
  lv_obj_t* body = cd_body = scroll_list(p, SW, FH() - 30); lv_obj_set_pos(body, 0, 30);
  lv_obj_set_style_pad_row(body, 0, 0); lv_obj_set_style_pad_top(body, 4, 0);
  auto para = [&](lv_obj_t*& l, uint32_t col) { l = label(body, &ms_font_11, col, ""); lv_obj_set_width(l, SW); lv_obj_set_style_pad_hor(l, 8, 0); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP); };
  para(cd_sub, C_MUTED); para(cd_facts, C_TEXT);
  cd_actions = box(body, SW, 42, NONE); lv_obj_set_style_pad_hor(cd_actions, 6, 0);
  flex(cd_actions, LV_FLEX_FLOW_ROW, 5, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
  auto card = [&](lv_obj_t*& c) { lv_obj_t* o = box(body, SW, LV_SIZE_CONTENT, NONE); lv_obj_set_style_pad_hor(o, 6, 0); lv_obj_set_style_pad_bottom(o, 5, 0); c = box(o, SW - 12, LV_SIZE_CONTENT, C_SURF, KIT_R); lv_obj_set_style_pad_all(c, 7, 0); flex(c, LV_FLEX_FLOW_COLUMN, 4, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START); };
  // answer card: the current request (pending with a countdown, the answer, or "No answer")
  card(cd_res);
  cd_res_lbl = label(cd_res, &ms_font_11, C_TEXT, ""); lv_obj_set_width(cd_res_lbl, SW - 28); lv_label_set_long_mode(cd_res_lbl, LV_LABEL_LONG_WRAP);
  cd_trace_vis = trace_vis_create(cd_res, SW - 28);
  cd_res_btns = box(cd_res, SW - 28, LV_SIZE_CONTENT, NONE); flex(cd_res_btns, LV_FLEX_FLOW_ROW, 5, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
  cd_rows = box(body, SW, LV_SIZE_CONTENT, NONE); flex(cd_rows, LV_FLEX_FLOW_COLUMN, 0, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  // last, because it arrives seconds after the page opens and must not move the rows under a finger
  card(cd_ms);
  cd_ms_head = label(cd_ms, &ms_font_11, C_ACCENT, "From MeshSonar");
  cd_ms_lbl = label(cd_ms, &ms_font_11, C_TEXT, ""); lv_obj_set_width(cd_ms_lbl, SW - 31); lv_label_set_long_mode(cd_ms_lbl, LV_LABEL_LONG_WRAP);
  lv_obj_add_flag(lv_obj_get_parent(cd_ms), LV_OBJ_FLAG_HIDDEN);
  cd_sig = 0; cd_res_sig = 0;
}
static void card_show(lv_obj_t* c, bool on) { lv_obj_t* o = lv_obj_get_parent(c); if (on) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN); }

#endif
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

// last heard, traffic, neighbors, share and battery of this repeater or room, as MeshSonar knows them (MSNodeFacts)
static void refresh_ms(const ContactInfo* c) {
  bool show = c && (c->type == ADV_TYPE_REPEATER || c->type == ADV_TYPE_ROOM);
  const MSNetStats::NodeFacts& k = MSNetStats::nodeFacts();
  cd_seen_ms = k.seq;
  if (!show || memcmp(k.pub, c->id.pub_key, 32) != 0 || k.state == 0) {
#ifdef MS_TDECK_UI
    card_show(cd_ms, false); return;
  }
  card_show(cd_ms, true);
#else
    lv_obj_add_flag(cd_ms, LV_OBJ_FLAG_HIDDEN); return;
  }
  lv_obj_clear_flag(cd_ms, LV_OBJ_FLAG_HIDDEN);
#endif
  char t[280];
  switch (k.state) {
    case 1: snprintf(t, sizeof(t), "Waiting for Wi-Fi"); break;
    case 2: snprintf(t, sizeof(t), "Loading..."); break;
    case 4: snprintf(t, sizeof(t), "No observer has heard it yet"); break;
    case 5: snprintf(t, sizeof(t), "Could not reach MeshSonar"); break;
    default: MSNodeFacts::text(t, sizeof(t), k.f, rtc_clock.getCurrentTime());
  }
  set_text(cd_ms_lbl, t);
  lv_obj_set_style_text_color(cd_ms_lbl, C(k.state == 3 ? C_TEXT : C_MUTED), 0);
}

#ifndef MS_TDECK_UI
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
  { int s4; if (node_snr(c->id.pub_key, s4)) { static const char* q[5] = { "", "weak", "fair", "fair", "good" }; if (rpt || room) snprintf(snr, sizeof(snr), "Last SNR %.1f dB\n", s4 / 4.0f); else snprintf(snr, sizeof(snr), "Last SNR %.1f dB (%s)\n", s4 / 4.0f, q[sig_level(s4)]); } }
  int fo = snprintf(facts, sizeof(facts), "Heard %s · %s\n%s%s", heard, path, snr, pos);
  if (cd_more_open) snprintf(facts + fo, sizeof(facts) - fo, "\nKey %02X%02X%02X%02X%02X%02X",
                             c->id.pub_key[0], c->id.pub_key[1], c->id.pub_key[2], c->id.pub_key[3], c->id.pub_key[4], c->id.pub_key[5]);
  set_text(cd_facts, facts);
  refresh_ms(c);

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
    if (more) button(cd_res_btns, 96, KEYSZ(28, 24), C_SURF_HI, C_TEXT, LV_SYMBOL_DOWN " More", action_cb, (void*)(intptr_t)A_NB_MORE);
  }
  if (more) lv_obj_remove_flag(cd_res_btns, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(cd_res_btns, LV_OBJ_FLAG_HIDDEN);
}

#else
// ---- path: the repeaters by name, reset, or chosen by hand
static uint8_t pk_path[64]; static int pk_n = 0, pk_sz = 1; static lv_obj_t* pk_lbl = nullptr; static uint8_t (*pk_keys)[32] = nullptr;
static void path_text(char* out, size_t n, const uint8_t* path, int hops, int sz, const char* sep) {
  int o = 0; out[0] = 0;
  for (int i = 0; i < hops && o < (int)n - 62; i++) { char nm[56]; hop_name(&path[i * sz], sz, nm, sizeof(nm)); o += snprintf(out + o, n - o, "%s%s", i ? sep : "", nm); }
}
static void pk_show() {
  MS_BIG(char, t, [420]); if (!pk_n) strcpy(t, "You > them, no repeater between"); else { int o = snprintf(t, sizeof(t), "You > "); path_text(t + o, sizeof(t) - o - 10, pk_path, pk_n, pk_sz, " > "); strlcat(t, " > them", sizeof(t)); }
  lbl_set(pk_lbl, t);
}
static void path_pick() {
  if (!pk_keys) pk_keys = (uint8_t (*)[32]) heap_caps_calloc(40, 32, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!pk_keys) return;
  pk_n = 0; pk_sz = the_mesh.getNodePrefs()->path_hash_mode + 1; if (pk_sz > 3) pk_sz = 1;
  lv_obj_t* l = kit_sheet_open("Choose the path", "In order, the one nearest to you first", 184);
  pk_lbl = label(l, &ms_font_11, C_ACCENT, ""); lv_obj_set_width(pk_lbl, kit_sheet_w()); lv_label_set_long_mode(pk_lbl, LV_LABEL_LONG_WRAP);
  lv_obj_t* g = box(l, kit_sheet_w(), 32, NONE); flex(g, LV_FLEX_FLOW_ROW, 6, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
  kit_btn(g, 0, LV_SYMBOL_BACKSPACE, "Take one off", K_NORMAL, [](lv_event_t*) { if (pk_n) pk_n--; pk_show(); });
  kit_btn(g, 0, MSI_CHECK, "Use this path", K_MAIN, [](lv_event_t*) {
    ContactInfo* c = cd_contact(); kit_sheet_close(); if (!c) return;
    MSCmd::setRoute(*c, (uint8_t)(pk_n | (pk_sz - 1) << 6), pk_path); wait_ack(MSCmd::C_ADD_UPDATE_CONTACT, "Path", "Messages go this way now"); cd_sig = 0;
  });
  pk_show();
  // the 40 repeaters heard last
  static uint32_t at[40]; int n = 0; ContactsIterator it = the_mesh.startContactsIterator(); ContactInfo c;
  while (it.hasNext(&the_mesh, c)) {
    if (c.type != ADV_TYPE_REPEATER) continue;
    int i = n < 40 ? n++ : 39; if (i == 39 && n == 40 && at[39] > c.lastmod && at[39]) continue;
    while (i > 0 && at[i - 1] < c.lastmod) { at[i] = at[i - 1]; memcpy(pk_keys[i], pk_keys[i - 1], 32); i--; }
    at[i] = c.lastmod; memcpy(pk_keys[i], c.id.pub_key, 32);
  }
  for (int i = 0; i < n && !ui_mem_low(); i++) {
    ContactInfo* r = the_mesh.lookupContactByPubKey(pk_keys[i], 32); if (!r) continue;
    char a[12]; fmt_age(a, sizeof(a), at[i]);
    kit_row(l, MSI_TOWER, C_AREA_RADIO, person_name(pk_keys[i], r->name), nullptr, a, [](lv_event_t* e) {
      const uint8_t* k = pk_keys[(int)(intptr_t)lv_event_get_user_data(e)];
      if ((pk_n + 1) * pk_sz > 64) { toast("Path", "It cannot be longer", -1); return; }
      memcpy(&pk_path[pk_n++ * pk_sz], k, pk_sz); pk_show();
    }, (void*)(intptr_t)i);
  }
  if (!n) kit_empty(l, "No repeaters in your contacts", nullptr);
}
static void path_sheet() {
  ContactInfo* c = cd_contact(); if (!c) return; int hops = path_hops(*c), sz = path_sz(*c);
  lv_obj_t* l = kit_sheet_open("Path", person_name(c->id.pub_key, c->name), LV_MIN(150, 64 + LV_MAX(1, hops) * 17));
  lv_obj_set_style_pad_row(l, 7, 0);
  MS_BIG(char, t, [1400]);
  if (hops < 0) strcpy(t, "Not known yet. Messages go by flood until one is answered."); else if (!hops) strcpy(t, "Direct: no repeater between you."); else path_text(t, sizeof(t), c->out_path, hops, sz, "\n");
  lv_obj_t* p = label(l, &ms_font_13, C_TEXT, t); lv_obj_set_width(p, kit_sheet_w()); lv_label_set_long_mode(p, LV_LABEL_LONG_WRAP);
  lv_obj_t* g = box(l, kit_sheet_w(), 32, NONE); flex(g, LV_FLEX_FLOW_ROW, 6, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
  int w = (kit_sheet_w() - 6) / 2;
  set_enabled(kit_btn(g, w, MSI_REFRESH, "Reset path", K_NORMAL, [](lv_event_t*) { kit_sheet_close(); MSCmd::resetPath(cd_pub); wait_ack(MSCmd::C_RESET_PATH, "Path", "Path reset: the next message goes by flood"); }), hops >= 0);
  kit_btn(g, w, MSI_TRACE, "Choose path", K_NORMAL, [](lv_event_t*) { path_pick(); });
}
// ---- what this contact may read from this radio (MeshCore's contact flags; the first bit is the favorite)
static void perm_sheet() {
  ContactInfo* c = cd_contact(); if (!c) return;
  lv_obj_t* l = kit_sheet_open("May read from this radio", person_name(c->id.pub_key, c->name), 3 * kit_row_h() + 54); lv_obj_set_style_pad_row(l, 0, 0);
  static const char* const N[3] = { "Battery", "Position", "Sensors" }; static const char* const I[3] = { MSI_BATTERY, MSI_GPS, MSI_SENSORS };
  for (int i = 0; i < 3; i++) kit_switch_row(l, I[i], N[i], nullptr, c->flags & (2 << i), [](lv_event_t* e) {
    ContactInfo* c = cd_contact(); if (!c) return; int bit = 2 << (int)(intptr_t)lv_event_get_user_data(e);
    ContactInfo n = *c; n.flags ^= bit; if (!MSCmd::putContact(n)) { toast("Permissions", "The radio is busy. Try again", -1); return; }
    kit_switch_set((lv_obj_t*)lv_event_get_current_target(e), n.flags & bit);
  }, (void*)(intptr_t)i);
  lv_obj_t* t = label(l, &ms_font_11, C_MUTED, "They count where telemetry in Settings is set to allowed contacts."); lv_obj_set_width(t, kit_sheet_w()); lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP); lv_obj_set_style_pad_top(t, 8, 0);
}
static void quick_sheet() {
  ContactInfo* c = cd_contact(); if (!c) return; int st = repeat_state(); KAct A[12]; int n = 0;
  A[n++] = { AD_CLOCK, MSI_CLOCK, "Clock", K_NORMAL }; if (clock_ok()) A[n++] = { AD_SYNC, MSI_REFRESH, "Set its clock", K_NORMAL };
  A[n++] = { AD_ADVERT, MSI_ADVERT, "Flood advert", K_NORMAL }; A[n++] = { AD_ZEROHOP, MSI_ADVERT, "Zero hop advert", K_NORMAL };
  A[n++] = { AD_VER, MSI_INFO, "Version", K_NORMAL }; A[n++] = { AD_RADIO, MSI_RADIO, "Radio", K_NORMAL }; A[n++] = { AD_TX, MSI_FLOOD, "TX power", K_NORMAL };
  if (c->type == ADV_TYPE_REPEATER) A[n++] = { AD_REPEAT, MSI_TOWER, st < 0 ? "Repeat?" : st ? "Repeat: on" : "Repeat: off", st == 0 ? K_MAIN : K_NORMAL };
  A[n++] = { AD_POS, MSI_GPS, "Set position", K_NORMAL }; A[n++] = { AD_OWNER, MSI_USER, "Owner info", K_NORMAL };
  A[n++] = { AD_CLEAR, LV_SYMBOL_TRASH, "Clear stats", K_NORMAL }; A[n++] = { AD_REBOOT, MSI_POWER, "Reboot", K_DANGER };
  kit_sheet("Quick commands", person_name(c->id.pub_key, c->name), A, n, [](int id) {   // the same actions as the buttons had
    lv_obj_t* o = lv_obj_create(nullptr); lv_obj_add_event_cb(o, action_cb, LV_EVENT_CLICKED, (void*)(intptr_t)id); lv_obj_send_event(o, LV_EVENT_CLICKED, nullptr); lv_obj_delete(o);
  });
}

void refresh_contact() {
  ContactInfo* c = cd_contact();
  if (!c) { lbl_set(cd_title, "Contact deleted"); lbl_set(cd_sub, ""); return; }
  cd_seen_seq = MSCmd::seq(); cd_seen_tseq = T->changeSeq();
  const char* shown = person_name(c->id.pub_key, c->name); bool nick = strcmp(shown, c->name) != 0;
  set_text(cd_title, shown[0] ? shown : "No name");
  bool rpt = c->type == ADV_TYPE_REPEATER, room = c->type == ADV_TYPE_ROOM, can_login = rpt || room || c->type == ADV_TYPE_SENSOR;
  uint8_t role = 0; uint32_t age_s = 0; bool stale = false, known = MSCmd::loginInfo(cd_pub, &role, &age_s, &stale), li = known && !stale, admin = li && role == 3;
  const MSPeople::Rec* pr = people().find(cd_pub); bool blocked = pr && pr->blocked;
  char sub[160]; int o = 0;
  if (nick) o += snprintf(sub + o, sizeof(sub) - o, "%s · ", c->name);
  o += snprintf(sub + o, sizeof(sub) - o, "%s", type_name(c->type));
  if (can_login) o += snprintf(sub + o, sizeof(sub) - o, " · %s", !known ? "not logged in" : stale ? "log in again" : MSCmd::roleName(role));
  if (blocked) snprintf(sub + o, sizeof(sub) - o, " · blocked");
  set_text(cd_sub, sub); lbl_color(cd_sub, blocked ? C_DANGER : admin ? C_ACCENT : C_MUTED);

  int hops = path_hops(*c), sz = path_sz(*c);
  MS_BIG(char, facts, [420]); char age[12], h[20], d[40] = "", s1[28] = "";
  fmt_age(age, sizeof(age), c->lastmod);
  if (hops < 0) strcpy(h, "no path yet"); else if (!hops) strcpy(h, "direct"); else snprintf(h, sizeof(h), "%d hop%s", hops, hops == 1 ? "" : "s");
  double la, lo; if (has_pos(*c) && my_position(la, lo)) { char k[16]; double x = c->gps_lat / 1e6, y = c->gps_lon / 1e6; fmt_dist(k, sizeof(k), km_between(la, lo, x, y)); snprintf(d, sizeof(d), " · %s %s", k, compass(bearing_deg(la, lo, x, y))); }
  int s4; if (node_snr(cd_pub, s4)) snprintf(s1, sizeof(s1), " · SNR %.1f dB", s4 / 4.0f);
  char k[13]; hex6(cd_pub, k); k[8] = 0;
  o = c->lastmod ? snprintf(facts, sizeof(facts), !strcmp(age, "now") ? "Heard just now" : "Heard %s ago", age) : snprintf(facts, sizeof(facts), "Never heard");
  o += snprintf(facts + o, sizeof(facts) - o, " · %s%s\nKey %s%s", h, d, k, s1);
  if (pr && pr->note[0]) snprintf(facts + o, sizeof(facts) - o, "\nNote: %s", pr->note);
  set_text(cd_facts, facts);
  refresh_ms(c);

  bool req_ok = !MSCmd::busy() && !ping_active(cd_pub), trace_ok = !T->traceWaiting() && hops >= 0 && (rpt || hops > 0);
  uint32_t sig = action_sig(c, li, admin, req_ok, trace_ok);
  for (const char* q : { pr ? pr->nick : "", pr ? pr->note : "" }) for (; *q; q++) sig = (sig ^ (uint8_t)*q) * 16777619u;
  for (int i = 0; i < hops * sz; i++) sig = (sig ^ c->out_path[i]) * 16777619u;
  sig = (sig ^ (blocked | c->flags << 1)) * 16777619u;
  if (sig != cd_sig) {
    cd_sig = sig; int y = cd_top ? 0 : lv_obj_get_scroll_y(cd_body); cd_top = false;
    kit_btn_style(cd_star, K_PLAIN); lbl_color(lv_obj_get_child(cd_star, 0), c->isFav() ? C_BEACON : C_MUTED);
    lv_obj_clean(cd_actions); lv_obj_clean(cd_rows);
    auto big = [&](int id, const char* ic, const char* t, KStyle st, bool on) { set_enabled(kit_btn(cd_actions, (SW - 22) / 3, ic, t, st, action_cb, (void*)(intptr_t)id), on); };
    if (rpt || c->type == ADV_TYPE_SENSOR) big(A_LOGIN, MSI_LOCK, li ? "Log in again" : "Log in", li ? K_NORMAL : K_MAIN, req_ok); else big(A_MSG, MSI_CHATS, "Message", K_MAIN, true);
    big(T_NICK, LV_SYMBOL_EDIT, "Nickname", K_NORMAL, true);
    big(A_MAP, MSI_MAP, "Map", K_NORMAL, has_pos(*c));
    auto row = [&](int id, const char* ic, const char* t, const char* sb, const char* r, bool on = true) { lv_obj_t* x = kit_row(cd_rows, ic, NONE, t, sb, r, on ? action_cb : nullptr, (void*)(intptr_t)id); if (!on) lbl_color(kit_row_title(x), C_MUTED); return x; };
    row(A_FAV, MSI_STAR, "Favorite", "Stays when contacts are cleaned up", c->isFav() ? "on" : "off");
    if (can_login) {
      kit_caption(cd_rows, "Manage");
      if (room) row(A_LOGIN, MSI_LOCK, li ? "Log in again" : "Log in", "To read and post", li ? MSCmd::roleName(role) : nullptr, req_ok);
      if (rpt || room) row(A_STATUS, MSI_CHART, "Status", "Battery, uptime, packets", nullptr, req_ok);
      if (rpt) row(A_NEIGH, MSI_NODES, "Neighbors", "Who it hears", nullptr, req_ok);
      row(A_CMD, LV_SYMBOL_KEYBOARD, "Command line", admin ? "You are admin" : "Needs an admin login", nullptr);
      if ((rpt || room) && admin) row(T_QUICK, MSI_TOOLS, "Quick commands", "Clock, adverts, radio, reboot", nullptr);
    }
    kit_caption(cd_rows, "Link");
    static char pt[200]; if (hops < 0) strcpy(pt, "Messages go by flood"); else if (!hops) strcpy(pt, "No repeater between you"); else path_text(pt, sizeof(pt), c->out_path, hops, sz, " > ");
    row(T_PATH, MSI_TRACE, "Path", pt, h);
    row(A_TRACE, MSI_ACTIVITY, "Trace", hops == 0 && !rpt ? "Direct: nothing to trace" : hops < 0 ? "Needs a path first" : "Signal at every hop", nullptr, trace_ok);
    if (rpt) row(T_PING, MSI_SEND, "Ping", "Is it there, and how long it takes", nullptr, req_ok);
    row(A_TELEM, MSI_SENSORS, "Telemetry", "Battery and sensors, if shared", nullptr, req_ok);
    kit_caption(cd_rows, "Contact");
    if (!rpt && !room) row(T_PERM, MSI_LOCK, "Permissions", "What they may read from you", nullptr);
    row(T_SHARE, MSI_ADVERT, "Share", "QR code or zero hop", nullptr);
    row(T_NOTE, LV_SYMBOL_EDIT, "Note", pr && pr->note[0] ? pr->note : "Only on this radio", nullptr);
    if (!rpt) row(T_BLOCK, LV_SYMBOL_CLOSE, blocked ? "Unblock" : "Block", blocked ? "Their messages are hidden" : "Hides their messages", nullptr);
    lbl_color(kit_row_title(row(T_DEL, LV_SYMBOL_TRASH, "Delete contact", "Its chat stays", nullptr)), C_DANGER);
    lv_obj_update_layout(cd_body); lv_obj_scroll_to_y(cd_body, y, LV_ANIM_OFF);
  }

  static char* buf = nullptr; if (!buf) buf = (char*) heap_caps_malloc(3000, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!buf) return;
  bool more = false, any = render_result(buf, 3000, &more), was = !lv_obj_has_flag(lv_obj_get_parent(cd_res), LV_OBJ_FLAG_HIDDEN);
  if (any) { set_text(cd_res_lbl, buf); trace_vis_update(cd_trace_vis, cd_view == V_TRACE ? cd_pub : nullptr); }
  card_show(cd_res, any);
  if (any && !was) lv_obj_scroll_to_y(cd_body, 0, LV_ANIM_OFF);   // the answer shows at the top
  uint32_t rsig = (uint32_t)more << 1 | (uint32_t)req_ok;
  if (rsig != cd_res_sig) { cd_res_sig = rsig; lv_obj_clean(cd_res_btns); if (more) kit_btn(cd_res_btns, 0, nullptr, "More", K_NORMAL, action_cb, (void*)(intptr_t)A_NB_MORE); }
  if (more) lv_obj_remove_flag(cd_res_btns, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(cd_res_btns, LV_OBJ_FLAG_HIDDEN);
}

#endif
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
  lv_obj_t* b = button(h, 76, KEYSZ(28, 24), C_ACCENT, C_ON_ACCENT, LV_SYMBOL_LOOP " Scan", dv_again, nullptr);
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
                                                                   : T->discoveryStartedMs() ? "No node answered. Move to open ground or higher up, then " MS_TAP_L " Scan." : MS_TAP " Scan to ask nodes in direct range to answer.");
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
    if (MSCmd::seq() != cd_seen_seq || T->changeSeq() != cd_seen_tseq || secs != cd_seen_secs || MSNetStats::nodeFacts().seq != cd_seen_ms) { cd_seen_secs = secs; refresh_contact(); }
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
