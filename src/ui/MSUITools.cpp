// Tools: the launcher entries (shared with the Home grid), the Tools tab grid, Packets (every packet heard, decoded header, filter chips), radio statistics, and the radio / node settings
// (name, preset, frequency, bandwidth, spreading factor, coding rate, TX power, adverts).
#include "MSBig.h"
#include "MSBoard.h"
#include "MSUIPriv.h"
#include "MSDrive.h"
#include "MSIcons.h"
#include "MSCmd.h"
#include "MSUplink.h"
#include "MSWifi.h"
#include "MSOta.h"
#include "MSHomeData.h"
#include <esp_heap_caps.h>
#include <Packet.h>
#include <Utils.h>
#include <helpers/AdvertDataHelpers.h>
#include "MSMapNet.h"
#include "MSBand.h"
#include "MSPresets.h"
#include "MSUnits.h"
#include <Preferences.h>
#ifdef MS_TDECK_UI
#include "MSKit.h"
#include "MSUIAnalyze.h"
#include "MSUIHwCheck.h"
#include "MSRfTools.h"
#include "MSSd.h"
#endif

namespace MSUI {

#ifdef MS_TDECK_UI
// the T-Deck's page parts (MSKit.h) for the pages made here: one bar of 30 px with the live line at its right, buttons of one shape
#undef KEYSZ
#define KEYSZ(touch, keys) (keys)
static const int HDR = 30;
static lv_obj_t* tool_header(lv_obj_t* page, const char* title, lv_event_cb_t, void*, lv_obj_t** title_out, lv_obj_t** sub_out) {
  lv_obj_t* t; lv_obj_t* h = kit_bar(page, SW, title, true, &t); if (title_out) *title_out = t;
  if (sub_out) {
    int tw = lv_text_get_width(title, strlen(title), &ms_font_15b, 0) + 6;
    lv_obj_t* s = *sub_out = label(h, &ms_font_11, C_MUTED, ""); lv_obj_set_size(s, SW - 44 - tw - 8, lv_font_get_line_height(&ms_font_11));
    lv_label_set_long_mode(s, LV_LABEL_LONG_DOT); lv_obj_set_style_text_align(s, LV_TEXT_ALIGN_RIGHT, 0); lv_obj_align(s, LV_ALIGN_RIGHT_MID, -8, 1);
  }
  return h;
}
static lv_obj_t* tool_button(lv_obj_t* parent, int w, int h, uint32_t bg, uint32_t fg, const char* txt, lv_event_cb_t cb, void* ud) {
  lv_obj_t* b = button(parent, w, h, bg, fg, txt, cb, ud); lv_obj_set_style_radius(b, KIT_R, 0);
  if (bg != C_ACCENT) { lv_obj_set_style_border_width(b, BORDER_W, 0); lv_obj_set_style_border_color(b, C(C_OUTLINE_V), 0); }
  return b;
}
#define header tool_header
#define button tool_button
#else
static const int HDR = 34;
#endif

static const char* PTYPE[16] = { "Request", "Response", "Text", "ACK", "Advert", "Channel", "Chan data", "Anon req",
                                 "Path", "Trace", "Multipart", "Control", "Type 12", "Type 13", "Type 14", "Raw" };
static const char* ROUTE[4] = { "flood*", "flood", "direct", "direct*" };

// ------------------------------------------------------------------ launcher entries (Home grid and Tools grid)
static const char* L_ICON[L_COUNT] = {   // each tile's icon says what the tool is (MSIcons.h)
  MSI_CHATS, MSI_NODES, MSI_MAP, MSI_DISCOVER, MSI_PACKETS, MSI_RADIO, MSI_STATS,
  MSI_GPS, MSI_SENSORS, MSI_SONAR, MSI_WIFI, MSI_UPDATES, MSI_SETTINGS, MSI_ADVERT, MSI_FLOOD, MSI_POWER };
static const char* L_NAME[L_COUNT] = {
  "Chats", "Contacts", "Map", "Discover", "Rx log", "Radio", "Radio stats", "GPS",
  "Sensors", "MeshSonar", "Wi-Fi", "Updates", "Settings", "Advert", "Flood advert", "Screen off" };   // app words (2.1.0)
const char* launch_icon(int id) { return (id >= 0 && id < L_COUNT) ? L_ICON[id] : "?"; }
const char* launch_name(int id) { return (id >= 0 && id < L_COUNT) ? L_NAME[id] : "?"; }

static lv_obj_t *tl_body, *tl_stats;
enum { TS_NOISE, TS_LAST, TS_TX, TS_RX, TS_RECV, TS_ERR, TS_SENT, TS_BUDGET, TS_COUNT };
static lv_obj_t* ts_v[TS_COUNT];
static lv_obj_t* tl_st[L_COUNT];
// v2 (5 Dec 2026): field tools only. Discover, Advert, Packets, then Noise floor (MSUIRfTools.cpp), Radio stats, GPS,
// Sensors, and SOS last. Link budget, Channel scan and the Trace shortcut (it only jumped to Nodes) were dropped; Trace
// is on each contact's page. A grid of tiles, or a list (the header button; NVS msui/tlist).
static const uint8_t TOOLS[] = { L_DISCOVER, L_ADVERT, L_RFMON };
static const uint8_t TOOLS2[] = { L_STATS, L_GPS, L_SENSORS };

// Advert: one tile, two choices (nearby = zero hop, whole mesh = flood)
static lv_obj_t* adv_pop = nullptr;
static void adv_close() { if (adv_pop) { lv_obj_delete(adv_pop); adv_pop = nullptr; } }
static void adv_pick(lv_event_t* e) {
  int k = (int)(intptr_t) lv_event_get_user_data(e);
  adv_close();
  if (k == 1) { MSCmd::advert(false); toast("Zero-hop advert", "Sent to nodes in direct range", -1); }
  else if (k == 2) { MSCmd::advert(true); toast("Flood advert", "Sent across the mesh", -1); }
}
static void adv_open() {
  adv_close();
#ifdef MS_TDECK_UI
  static const KAct A[2] = { { 1, MSI_ADVERT, "Zero hop", K_MAIN }, { 2, MSI_FLOOD, "Flood", K_NORMAL } };
  kit_sheet("Send an advert", "Zero hop: direct range. Flood: the whole mesh.", A, 2, [](int k) {
    MSCmd::advert(k == 2); toast("Advert", k == 2 ? "Sent across the mesh" : "Sent to radios in direct range", -1);
  });
  return;
#endif
  adv_pop = box(lv_layer_top(), DW, SH, NONE);
  lv_obj_set_style_bg_color(adv_pop, lv_color_black(), 0); lv_obj_set_style_bg_opa(adv_pop, LV_OPA_50, 0);
  lv_obj_add_flag(adv_pop, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(adv_pop, [](lv_event_t* ev) { if (lv_event_get_target_obj(ev) == adv_pop) adv_close(); }, LV_EVENT_CLICKED, nullptr);
  lv_obj_t* c = box(adv_pop, SW - 40, LV_SIZE_CONTENT, C_SURF_HI, 12);
  lv_obj_center(c); lv_obj_set_style_pad_all(c, 8, 0);
  flex(c, LV_FLEX_FLOW_COLUMN, 6, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
  label(c, &ms_font_13, C_TEXT, "Send an advert");
  int bw = SW - 56;
  button(c, bw, KEYSZ(38, 28), C_ACCENT, C_ON_ACCENT, "Zero-hop (direct range)", adv_pick, (void*)1);
  button(c, bw, KEYSZ(38, 28), C_SURF_HST, C_TEXT, "Flood (whole mesh)", adv_pick, (void*)2);
  button(c, bw, KEYSZ(34, 26), C_SURF_HST, C_MUTED, "Cancel", adv_pick, (void*)0);
}

static void show_stats() {   // Radio stats: ask the radio, open Tools and bring the stats card into view
  MSCmd::stats(1); MSCmd::stats(2); MSCmd::stats(0);
#ifdef MS_TDECK_UI
  analyze_open(AV_RADIO); return;   // the figures are on Analyze, with their history
#endif
  if (cur_page != P_TOOLS) showPage(P_TOOLS);
  if (tl_body && tl_stats) { lv_obj_update_layout(tl_body); lv_obj_scroll_to_view(tl_stats, LV_ANIM_ON); }
}

void launch_go(int id) {
  switch (id) {
    case L_CHATS: showPage(P_CHATS); break;
    case L_NODES: showPage(P_NODES); break;
    case L_MAP: showPage(P_MAP); break;
    case L_DISCOVER: open_discover(P_TOOLS); break;
    case L_RFMON: showPage(P_RFMON); break;
    case L_RADIO: showPage(P_RADIO); break;
    case L_STATS: show_stats(); break;
    case L_GPS: showPage(P_GPS); break;
    case L_SENSORS: showPage(P_SENSORS); break;
    case L_SONAR: showPage(P_SONAR); break;
    case L_WIFI: if (MSWifi::enabled()) MSWifi::startScan(); showPage(P_WIFI); break;
    case L_UPDATE: showPage(P_UPDATE); break;
    case L_SETTINGS: showPage(P_SETTINGS); break;
    case L_ADVERT: adv_open(); break;
    case L_FLOOD: MSCmd::advert(true); toast("Flood advert", "Sent across the mesh", -1); break;
    case L_SCREEN_OFF: ui_sleep(); break;
  }
}
void launch_cb(lv_event_t* e) { launch_go((int)(intptr_t) lv_event_get_user_data(e)); }

static UITask::Discovered* disc_buf = nullptr;   // PSRAM (24 x 16 bytes)

void launch_status(int id, char* out, size_t n, bool* hot) {
  *hot = false; out[0] = 0;
  NodePrefs* pr = T->prefs();
  switch (id) {
    case L_CHATS: { int u = T->unread(); if (u) { snprintf(out, n, "%d unread", u); *hot = true; } else snprintf(out, n, "No unread"); break; }
    case L_NODES: snprintf(out, n, "%d contacts", the_mesh.getNumContacts()); break;
    case L_MAP: {   // the Drive tab is the map with the drive controls: say which matters now
      MSDrive::Stats st; MSDrive::stats(st);
      if (MSDrive::state() != MSDrive::IDLE) { snprintf(out, n, "%u pings, %u%%", (unsigned)st.pings, st.heard_pct); *hot = true; }
      else snprintf(out, n, "Map and drive");
      break;
    }
    case L_DISCOVER: {
      if (!disc_buf) disc_buf = (UITask::Discovered*) heap_caps_calloc(24, sizeof(UITask::Discovered), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
      int k = disc_buf ? T->discovered(disc_buf, 24) : 0;
      if (k) snprintf(out, n, "%d found", k); else snprintf(out, n, "Find nodes");
      break;
    }
    case L_RFMON: {
      if (!MSUplink::captureOn()) { snprintf(out, n, "Logging off"); break; }
      MSUplink::RfPkt pk;
      if (MSUplink::recentPackets(&pk, 1) > 0) { char a[12]; fmt_age(a, sizeof(a), pk.ts); snprintf(out, n, "Heard %s ago", a); *hot = true; }
      else snprintf(out, n, "Nothing yet");
      break;
    }
    case L_RADIO: snprintf(out, n, "%.3f MHz", pr->freq); break;
    case L_STATS: snprintf(out, n, "Airtime, packets"); break;
    case L_GPS: {
      LocationProvider* lp = T->sensors() ? T->sensors()->getLocationProvider() : nullptr;
      if (!pr->gps_enabled || !lp) snprintf(out, n, "Off");
      else if (lp->isValid()) { snprintf(out, n, "Fix · %ld sats", lp->satellitesCount()); *hot = true; }
      else snprintf(out, n, "Searching");
      break;
    }
    case L_SENSORS: {
      const MSSensorLog::Sample* sm = MSSensorLog::count() ? MSSensorLog::at(MSSensorLog::count() - 1) : nullptr;
      if (sm && (sm->flags & MSSensorLog::F_TEMP)) { float t = sm->temp10 / 10.0f; snprintf(out, n, "%.0f %s", MSUnits::metric() ? t : t * 9 / 5 + 32, MSUnits::metric() ? "°C" : "°F"); }
      else snprintf(out, n, "Readings");
      break;
    }
    case L_SONAR:
      if (MSUplink::shareMode() == MSUplink::SHARE_LIVE) { snprintf(out, n, "%s", MSUplink::mqttConnected() ? "Live" : "Live waiting"); *hot = MSUplink::mqttConnected(); }
      else if (MSUplink::shareMode() == MSUplink::SHARE_HANDOFF) { snprintf(out, n, "On"); *hot = true; }
      else snprintf(out, n, "%s", MSUplink::captureOn() ? "Logging" : "Off");
      break;
    case L_WIFI:
      if (MSWifi::connected()) { snprintf(out, n, "%s", MSWifi::ssid()); *hot = true; }
      else snprintf(out, n, "%s", MSWifi::enabled() ? "On" : "Off");
      break;
    case L_UPDATE:
      if (MSOta::busy()) { snprintf(out, n, "%d %%", MSOta::progress()); *hot = true; }
      else if (MSOta::offer().valid && MSOta::offer().newer) { snprintf(out, n, "New %s", MSOta::offer().version); *hot = true; }
      else snprintf(out, n, "v" MS_FW_VERSION);
      break;
    case L_SETTINGS: snprintf(out, n, "All settings"); break;
    case L_ADVERT: snprintf(out, n, "Zero-hop or flood"); break;
    case L_FLOOD: snprintf(out, n, "Whole mesh"); break;
    case L_SCREEN_OFF: snprintf(out, n, "Saves power"); break;
  }
}

#ifdef MS_TDECK_UI
// ------------------------------------------------------------------ Tools tab: every tool in two columns, in four groups
enum TlId : uint8_t { TT_DISCOVER, TT_ADVERT, TT_PING, TT_TRACE, TT_LINK, TT_HEAR, TT_SCAN, TT_RADIO, TT_NOISE, TT_LOG, TT_STATS, TT_BUDGET, TT_GPS, TT_WAY, TT_SENSORS, TT_CMD, TT_FILES, TT_BACKUP, TT_VOICE, TT_HW, TT_SOS, TT_COUNT };
struct Tool { uint8_t id; const char* icon; const char* name; };
static const Tool G_AIR[] = { { TT_DISCOVER, MSI_DISCOVER, "Discover" }, { TT_ADVERT, MSI_ADVERT, "Advert" }, { TT_PING, MSI_SEND, "Ping" }, { TT_TRACE, MSI_TRACE, "Trace" }, { TT_LINK, MSI_ACTIVITY, "Link test" }, { TT_HEAR, MSI_BELL, "Hear me" }, { TT_SCAN, MSI_FLOOD, "Scan" } };
static const Tool G_RADIO[] = { { TT_RADIO, MSI_RADIO, "Radio" }, { TT_NOISE, MSI_CHART, "Noise floor" }, { TT_LOG, MSI_PACKETS, "Packet log" }, { TT_STATS, MSI_STATS, "Radio stats" }, { TT_BUDGET, MSI_ANTENNA, "Link budget" } };
static const Tool G_PLACE[] = { { TT_GPS, MSI_SAT, "GPS" }, { TT_WAY, MSI_GPS, "Waypoints" }, { TT_SENSORS, MSI_SENSORS, "Sensors" } };
static const Tool G_DEV[] = { { TT_CMD, MSI_CPU, "Commands" }, { TT_FILES, LV_SYMBOL_DIRECTORY, "Files" }, { TT_BACKUP, MSI_UPDATES, "Backup" }, { TT_VOICE, LV_SYMBOL_AUDIO, "Voice notes" }, { TT_HW, MSI_CHECKS, "Hardware" }, { TT_SOS, MSI_ALERT, "SOS" } };
static lv_obj_t* tt_st[TT_COUNT];
static uint8_t tt_for = 0; static uint8_t (*tt_keys)[32] = nullptr;
// a tool that needs a node: the repeaters first heard last, then open the tool with the chosen one
static void tt_pick(uint8_t tool) {
  struct R { ContactInfo c; }; static const int MX = 40; static char (*nm)[40] = nullptr; static const char* rows[MX];
  if (!tt_keys) { tt_keys = (uint8_t (*)[32]) heap_caps_malloc(MX * 32, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); nm = (char (*)[40]) heap_caps_malloc(MX * 40, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
  if (!tt_keys || !nm) return;
  tt_for = tool; static uint32_t at[MX]; int n = 0;
  ContactsIterator it = the_mesh.startContactsIterator(); ContactInfo c;
  while (it.hasNext(&the_mesh, c)) {
    if (c.type != ADV_TYPE_REPEATER && !(c.type == ADV_TYPE_ROOM && tool != TT_LINK)) continue;
    int i = n < MX ? n++ : MX; while (i > 0 && at[i - 1] < c.lastmod) { if (i < MX) { at[i] = at[i - 1]; memcpy(tt_keys[i], tt_keys[i - 1], 32); memcpy(nm[i], nm[i - 1], 40); } i--; }
    if (i < MX) { at[i] = c.lastmod; memcpy(tt_keys[i], c.id.pub_key, 32); char a[12]; fmt_age(a, sizeof(a), c.lastmod); char s[28]; utf8_copy(s, c.name, sizeof(s)); snprintf(nm[i], 40, "%s · %s", s, a); }
  }
  for (int i = 0; i < n; i++) rows[i] = nm[i];
  if (!n) { toast("Tools", "No repeaters in your contacts yet. Use Discover first.", -1); return; }
  pickList(tool == TT_PING ? "Ping which repeater?" : tool == TT_TRACE ? "Trace to which repeater?" : "Command line of which repeater?", rows, n, -1, [](int i) {
    if (i < 0) return; const uint8_t* k = tt_keys[i];
    if (tt_for == TT_PING) { open_cmdline(k); ping_repeater(k); } else if (tt_for == TT_TRACE) trace_contact(k); else open_cmdline(k);
  });
}
static void adv_open();
static void tt_cb(lv_event_t* e) {
  uint8_t id = (uint8_t)(intptr_t)lv_event_get_user_data(e);
  switch (id) {
    case TT_DISCOVER: launch_go(L_DISCOVER); break;  case TT_ADVERT: adv_open(); break;
    case TT_PING: case TT_TRACE: case TT_CMD: tt_pick(id); break;
    case TT_LINK: tool2_open(T2_LINK); break;        case TT_HEAR: rftools_open(2); break;
    case TT_SCAN: rftools_open(1); break;            case TT_RADIO: showPage(P_RADIO); break;
    case TT_NOISE: rftools_open(0); break;           case TT_LOG: showPage(P_RFMON); break;
    case TT_STATS: launch_go(L_STATS); break;        case TT_BUDGET: rftools_open(3); break;
    case TT_GPS: showPage(P_GPS); break;             case TT_WAY: tool2_open(T2_WAY); break;
    case TT_SENSORS: showPage(P_SENSORS); break;     case TT_FILES: tool2_open(T2_FILES); break;
    case TT_BACKUP: tool2_open(T2_BACKUP); break;    case TT_VOICE: tool2_open(T2_VOICE); break;
    case TT_HW: hwcheck_open(); break;               case TT_SOS: sos_go(); break;
  }
}
static void tt_group(const char* name, const Tool* t, int n) {
  kit_caption(tl_body, name);
  lv_obj_t* g = box(tl_body, SW, LV_SIZE_CONTENT, NONE); lv_obj_set_style_pad_hor(g, 6, 0); flex(g, LV_FLEX_FLOW_ROW_WRAP, 5, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START); lv_obj_set_style_pad_row(g, 5, 0);
  int w = (SW - 12 - 5) / 2, h = kit_row_h() + 4, l13 = lv_font_get_line_height(&ms_font_13), l11 = lv_font_get_line_height(&ms_font_11); bool two = h >= l13 + l11;
  for (int i = 0; i < n; i++) {
    lv_obj_t* b = box(g, w, h, C_SURF, KIT_R); pressable(b); lv_obj_set_style_border_width(b, BORDER_W, 0); lv_obj_set_style_border_color(b, C(C_SURF_HI), 0);
    lv_obj_add_event_cb(b, tt_cb, LV_EVENT_CLICKED, (void*)(intptr_t)t[i].id);
    const char* ic = t[i].icon; lv_obj_t* k = label(b, (uint8_t)ic[0] == 0xEF && (uint8_t)ic[1] >= 0x80 && ic != MSI_DISCOVER && ic != MSI_ANTENNA && ic != MSI_FLOOD && ic != MSI_TOWER ? &ms_font_15b : &ms_icons_14, t[i].id == TT_SOS ? C_DANGER : C_ACCENT, ic);
    lv_obj_align(k, LV_ALIGN_LEFT_MID, 7, 0);
    lv_obj_t* m = label(b, &ms_font_13, C_TEXT, t[i].name); lv_obj_set_size(m, w - 30, l13); lv_label_set_long_mode(m, LV_LABEL_LONG_DOT);
    lv_obj_t* s = tt_st[t[i].id] = label(b, &ms_font_11, C_MUTED, ""); lv_obj_set_size(s, w - 30, l11); lv_label_set_long_mode(s, LV_LABEL_LONG_DOT);
    if (two) { int y = (h - l13 - l11) / 2 - BORDER_W; lv_obj_set_pos(m, 27, y); lv_obj_set_pos(s, 27, y + l13); } else { lv_obj_align(m, LV_ALIGN_LEFT_MID, 27, 0); lv_obj_add_flag(s, LV_OBJ_FLAG_HIDDEN); }
  }
}
void build_tools() {
  lv_obj_t* p = pages[P_TOOLS] = make_page(false);
  kit_bar(p, SW, "Tools", false);
  tl_body = scroll_list(p, SW, CH() - 30); lv_obj_set_pos(tl_body, 0, 30); lv_obj_set_style_pad_row(tl_body, 3, 0); lv_obj_set_style_pad_bottom(tl_body, 6, 0);
  tt_group("On the air", G_AIR, 7); tt_group("Radio", G_RADIO, 5); tt_group("Places", G_PLACE, 3); tt_group("Device", G_DEV, 6);
  static const struct { uint8_t id; const char* t; } FIX[] = { { TT_ADVERT, "Zero hop, flood" }, { TT_PING, "Is it there?" }, { TT_TRACE, "Signal per hop" }, { TT_LINK, "Success, SNR" }, { TT_HEAR, "Who hears you" }, { TT_SCAN, "Quiet channels" }, { TT_STATS, "Noise, battery" }, { TT_BUDGET, "Expected range" }, { TT_CMD, "Of a repeater" }, { TT_HW, "Check parts" } };
  for (auto& f : FIX) lv_label_set_text(tt_st[f.id], f.t);
}
void refresh_tools() {
  if (!tl_body) return;
  char s[40]; bool hot; auto set = [&](int id, const char* t, bool h) { lbl_set(tt_st[id], t); lbl_color(tt_st[id], h ? C_GOOD : C_MUTED); };
  launch_status(L_DISCOVER, s, sizeof(s), &hot); set(TT_DISCOVER, s, hot); launch_status(L_RFMON, s, sizeof(s), &hot); set(TT_LOG, s, hot);
  launch_status(L_RADIO, s, sizeof(s), &hot); set(TT_RADIO, s, hot); launch_status(L_GPS, s, sizeof(s), &hot); set(TT_GPS, s, hot); launch_status(L_SENSORS, s, sizeof(s), &hot); set(TT_SENSORS, s, hot);
  int nf = MSRfTools::noiseNow(); if (nf) snprintf(s, sizeof(s), "%d dBm", nf); else strcpy(s, "Measuring"); set(TT_NOISE, s, false);
  int n = waypoint_count(); snprintf(s, sizeof(s), n ? "%d saved" : "Save a place", n); set(TT_WAY, s, false);
  bool card = MSSd::mounted(); set(TT_FILES, card ? "On the card" : "Needs a card", false); set(TT_BACKUP, card ? "Save and restore" : "Needs a card", false); set(TT_VOICE, card ? "Record and play" : "Needs a card", false);
  set(TT_SOS, "To a channel", false);
}
#else
// ------------------------------------------------------------------ Tools tab: every tool as a tile (or a row), radio stats below
static bool tl_list = false;
static lv_obj_t* tl_mode_lbl = nullptr;
static void tools_fill();
static void tools_mode_cb(lv_event_t*) {
  tl_list = !tl_list;
  Preferences p; if (p.begin("msui", false)) { p.putBool("tlist", tl_list); p.end(); }
  tools_fill();
  refresh_tools();
}
void build_tools() {
  { Preferences p; if (p.begin("msui", true)) { tl_list = p.getBool("tlist", false); p.end(); } }
  lv_obj_t* p = pages[P_TOOLS] = make_page(false);
  const int top = KEYSZ(40, 30);
  lv_obj_t* h = box(p, SW, top, C_BG);
  lv_obj_t* t = label(h, &ms_font_15b, C_TEXT, "Tools");
  lv_obj_align(t, LV_ALIGN_LEFT_MID, 10, 0);
  lv_obj_t* mb = button(h, KEYSZ(76, 60), KEYSZ(34, 24), C_SURF_HI, C_TEXT, "", tools_mode_cb, nullptr);
  lv_obj_align(mb, LV_ALIGN_RIGHT_MID, -4, 0);
  lv_obj_set_ext_click_area(mb, 3);
  tl_mode_lbl = lv_obj_get_child(mb, 0);
  lv_obj_set_style_text_font(tl_mode_lbl, &ms_font_13, 0);
  tl_body = scroll_list(p, SW, CH() - top);
  lv_obj_set_pos(tl_body, 0, top);
  lv_obj_set_style_pad_all(tl_body, 6, 0);
  lv_obj_set_style_pad_top(tl_body, 0, 0);
  lv_obj_set_style_pad_row(tl_body, 6, 0);
  tools_fill();
}
static void tools_fill() {
  lv_label_set_text(tl_mode_lbl, tl_list ? LV_SYMBOL_IMAGE " Grid" : LV_SYMBOL_LIST " List");
  lv_obj_clean(tl_body);
  for (int i = 0; i < L_COUNT; i++) tl_st[i] = nullptr;
  tiles_as_rows = tl_list;
  lv_obj_t* grid = tile_grid(tl_body, SW - 12);
  if (tl_list) lv_obj_set_style_pad_row(grid, 4, 0);
  int w = tl_list ? SW - 12 : tile_w(SW - 12);
  // each tool its own colour, so the grid is not one teal block (v2 look)
  auto tcol = [](int id) -> uint32_t { return id == L_GPS ? C_AREA_DRIVE : C_ACCENT; };   // orange, GPS green (Andy: orange and green)
  for (int id : TOOLS) tile(grid, w, L_ICON[id], L_NAME[id], launch_cb, (void*)(intptr_t)id, &tl_st[id], &ms_icons_22, tcol(id));
  rftools_tiles(grid, w);   // Noise floor (MSUIRfTools.cpp)
  for (int id : TOOLS2) tile(grid, w, L_ICON[id], L_NAME[id], launch_cb, (void*)(intptr_t)id, &tl_st[id], &ms_icons_22, tcol(id));
  sos_tile(grid, w);        // last: rarely used
  tiles_as_rows = false;
  // radio statistics: a dense fact grid (the Radio stats tile scrolls it into view)
  tl_stats = box(tl_body, SW - 12, LV_SIZE_CONTENT, NONE);
  flex(tl_stats, LV_FLEX_FLOW_COLUMN, 4, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  fact_caption(tl_stats, "RADIO STATS");
  lv_obj_t* g = fact_grid(tl_stats, SW - 12);
  ts_v[TS_NOISE] = fact(g, F_HALF, "Noise floor");   ts_v[TS_ERR] = fact(g, F_HALF, "Receive errors");
  ts_v[TS_TX] = fact(g, F_HALF, "TX airtime");       ts_v[TS_RX] = fact(g, F_HALF, "RX airtime");
  ts_v[TS_LAST] = fact(g, F_FULL, "Last packet");
  ts_v[TS_RECV] = fact(g, F_FULL, "Packets received"); ts_v[TS_SENT] = fact(g, F_FULL, "Packets sent");
  ts_v[TS_BUDGET] = fact(g, F_FULL, "Transmit limit");
}

void refresh_tools() {
  char st[40]; bool hot;
  for (int id : TOOLS) { launch_status(id, st, sizeof(st), &hot); tile_set_status(tl_st[id], st, hot); }
  for (int id : TOOLS2) { launch_status(id, st, sizeof(st), &hot); tile_set_status(tl_st[id], st, hot); }
  rftools_tiles_refresh();
  const MSCmd::Reply* rr = MSCmd::lastRadio();
  const MSCmd::Reply* pp = MSCmd::lastPackets();
  bool have_radio = rr != nullptr, have_pk = pp != nullptr;
  const MSCmd::Reply& radio_rep = rr ? *rr : MSCmd::last();
  const MSCmd::Reply& pk_rep = pp ? *pp : MSCmd::last();
  static uint32_t asked = 0;
  if (millis() - asked > 15000) { asked = millis(); MSCmd::stats(1); MSCmd::stats(2); }
  char b[80];
  if (have_radio) {
    uint32_t up = millis() / 1000; if (!up) up = 1;
    snprintf(b, sizeof(b), "%d dBm", radio_rep.noise_floor); lbl_set(ts_v[TS_NOISE], b);
    { int8_t lr, ls; uint32_t la;
      if (MSUplink::lastHeard(lr, ls, la)) snprintf(b, sizeof(b), "%d dBm · SNR %+.1f", lr, ls / 4.0f);
      else if (MSUplink::tapOn()) snprintf(b, sizeof(b), "None yet");
      else snprintf(b, sizeof(b), "%d dBm · SNR %+.1f", radio_rep.last_rssi, radio_rep.last_snr4 / 4.0f); } lbl_set(ts_v[TS_LAST], b);
    snprintf(b, sizeof(b), "%lus · %.2f %%", (unsigned long)radio_rep.air_tx_s, radio_rep.air_tx_s * 100.0f / up); lbl_set(ts_v[TS_TX], b);
    snprintf(b, sizeof(b), "%lus · %.1f %%", (unsigned long)radio_rep.air_rx_s, radio_rep.air_rx_s * 100.0f / up); lbl_set(ts_v[TS_RX], b);
  } else for (int i = TS_NOISE; i <= TS_RX; i++) lbl_set(ts_v[i], "Asking...");
  float af = T->prefs()->airtime_factor;
  if (af > 0) snprintf(b, sizeof(b), "At most %.0f %% of the time", 100.0f / (1.0f + af));
  else snprintf(b, sizeof(b), "None (airtime factor 0)");
  lbl_set(ts_v[TS_BUDGET], b);
  if (have_pk) {
    snprintf(b, sizeof(b), "%lu · %lu flood · %lu direct", (unsigned long)pk_rep.pk_recv, (unsigned long)pk_rep.pk_recv_flood, (unsigned long)pk_rep.pk_recv_direct); lbl_set(ts_v[TS_RECV], b);
    snprintf(b, sizeof(b), "%lu", (unsigned long)pk_rep.pk_recv_err); lbl_set(ts_v[TS_ERR], b);
    lbl_color(ts_v[TS_ERR], pk_rep.pk_recv_err ? C_BEACON : C_TEXT);
    snprintf(b, sizeof(b), "%lu · %lu flood · %lu direct", (unsigned long)pk_rep.pk_sent, (unsigned long)pk_rep.pk_sent_flood, (unsigned long)pk_rep.pk_sent_direct); lbl_set(ts_v[TS_SENT], b);
  } else { lbl_set(ts_v[TS_RECV], "Asking..."); lbl_set(ts_v[TS_ERR], "Asking..."); lbl_set(ts_v[TS_SENT], "Asking..."); }
}

#endif

// ------------------------------------------------------------------ Packets (RF monitor)
// Header with the pause button; a row of filter chips with how many of each type were heard (All, Advert,
// Text = direct and channel text, ACK, Path, Trace, Other), counted by a raw-packet listener; then the newest packets
// (MSUplink's ring of 48, newest first), one dense two-line row each: type, route (flood / direct), hops and age on the
// first line, SNR, RSSI, size and the last hop on the second. The rows are made once and only their text changes; the
// page refreshes with the 2 s label refresh (and at once when a chip is tapped).
enum { G_ALL, G_ADVERT, G_TEXT, G_ACK, G_PATH, G_TRACE, G_OTHER, G_COUNT };
static const char* G_NAME[G_COUNT] = { "All", "Advert", "Text", "ACK", "Path", "Trace", "Other" };
static volatile uint32_t rf_count[G_COUNT];
static int rf_filter = G_ALL;
static int pkt_group(int type) {
  switch (type) { case 4: return G_ADVERT; case 2: case 5: return G_TEXT; case 3: return G_ACK; case 8: return G_PATH; case 9: return G_TRACE; default: return G_OTHER; }
}
static uint32_t group_color(int g) {
  switch (g) { case G_ADVERT: return C_BEACON; case G_TEXT: return C_ACCENT; case G_ACK: return C_GOOD; case G_PATH: case G_TRACE: return C_HEARD; default: return C_TEXT; }
}
static void rf_raw(const uint8_t* raw, size_t len, int8_t snr4) {
  (void)snr4;
  if (len < 1) return;
  rf_count[G_ALL]++;
  rf_count[pkt_group((raw[0] >> 2) & 15)]++;
}

static const int RF_ROWS = 30, RF_RING = 48;
static lv_obj_t *rf_list, *rf_sub, *rf_empty, *rf_chip[G_COUNT];
static lv_obj_t *rf_row[RF_ROWS], *rf_type[RF_ROWS], *rf_route[RF_ROWS], *rf_age[RF_ROWS], *rf_sig[RF_ROWS];
static int rf_map[RF_ROWS];   // row -> index in rf_buf
static MSUplink::RfPkt* rf_buf = nullptr;   // PSRAM (48 x 52 bytes is too much for the loop task's stack)

// ------------------------------------------------------------------ Packets: tap a row for the packet's analysis
// Type, route, every hop with its repeater name (contacts, then MeshSonar's repeater list), signal, size; adverts:
// name, kind and position; group text: shown only for channels this radio has the key for (the packet's MAC must
// check out with that key, so nothing is guessed); direct messages stay encrypted (only their two ends can read them).
static MSUplink::RfPkt pa_pkt;
static lv_obj_t* pa_sheet = nullptr;
#ifdef MS_TDECK_UI
static void pa_close() { kit_sheet_close(); }
#else
static void pa_close() { if (pa_sheet) { lv_obj_delete(pa_sheet); pa_sheet = nullptr; } }
#endif
// sender or receiver of a direct message by its 1-byte hash: any contact, a person as well as a repeater
static void pa_end(const uint8_t* h, int sz, char* out, size_t n) {
  char hex[8]; int k = 0; for (int i = 0; i < sz && i < 3; i++) k += snprintf(hex + k, sizeof(hex) - k, "%02X", h[i]);
  ContactsIterator it = the_mesh.startContactsIterator(); ContactInfo c; int hits = 0; char first[33] = "";
  while (it.hasNext(&the_mesh, c)) if (memcmp(c.id.pub_key, h, sz) == 0) { if (!hits) strncpy(first, c.name, 32); hits++; }
  if (hits) { snprintf(out, n, hits > 1 ? "%s %s (+%d)" : "%s %s", hex, first, hits - 1); return; }
  const MSMapNet::Rpt* rp = MSMapNet::rpts();
  for (int i = 0; rp && i < MSMapNet::rptCount() && sz <= 4; i++) if (memcmp(rp[i].key, h, sz) == 0 && rp[i].name[0]) { snprintf(out, n, "%s %s", hex, rp[i].name); return; }
  snprintf(out, n, "%s (unknown)", hex);
}
static void pa_row(lv_obj_t* c, const char* k, const char* v) {
  lv_obj_t* r = box(c, LV_PCT(100), LV_SIZE_CONTENT, NONE);
  flex(r, LV_FLEX_FLOW_COLUMN, 0, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  label(r, &ms_font_11, C_MUTED, k);
  lv_obj_t* l = label(r, &ms_font_13, C_TEXT, v);
  lv_obj_set_width(l, LV_PCT(100)); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
}
static const char* PA_TYPE[16] = { "Request", "Response", "Direct message", "Acknowledgement", "Advert", "Channel message",
  "Channel data", "Anonymous request", "Path", "Trace", "Multipart", "Control", "Type 12", "Type 13", "Type 14", "Raw custom" };
static const char* PA_ROUTE[4] = { "Flood with transport codes", "Flood", "Direct", "Direct with transport codes" };
static void pa_show() {
  pa_close();
  const MSUplink::RfPkt& p = pa_pkt;
  int len = p.len < (int)sizeof(p.raw) ? p.len : (int)sizeof(p.raw);
  mesh::Packet pk;
  bool ok = len >= 2 && pk.readFrom(p.raw, (uint8_t)len);
  int type = (p.raw[0] >> 2) & 15, route = p.raw[0] & 3;
#ifdef MS_TDECK_UI
  lv_obj_t* c = kit_sheet_open(PA_TYPE[type], nullptr, 190); lv_obj_set_style_pad_row(c, 6, 0);
#else
  pa_sheet = box(lv_layer_top(), DW, SH, NONE);
  lv_obj_set_style_bg_color(pa_sheet, lv_color_black(), 0); lv_obj_set_style_bg_opa(pa_sheet, LV_OPA_60, 0);
  lv_obj_add_flag(pa_sheet, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_t* pnl = box(pa_sheet, SW - 12, SH - 12, C_SURF_HI, 12);
  lv_obj_center(pnl); lv_obj_set_style_pad_all(pnl, 8, 0);
  flex(pnl, LV_FLEX_FLOW_COLUMN, 6, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  lv_obj_t* hd = box(pnl, LV_PCT(100), 30, NONE);
  lv_obj_t* tl = label(hd, &ms_font_13, C_ACCENT, PA_TYPE[type]); lv_obj_align(tl, LV_ALIGN_LEFT_MID, 0, 0);
  lv_obj_t* cb = button(hd, KEYSZ(40, 32), KEYSZ(30, 24), C_SURF_HST, C_TEXT, LV_SYMBOL_CLOSE, [](lv_event_t*) { pa_close(); }, nullptr);
  lv_obj_align(cb, LV_ALIGN_RIGHT_MID, 0, 0);
  lv_obj_t* c = box(pnl, LV_PCT(100), SH - 12 - 16 - 36, NONE);
  lv_obj_add_flag(c, LV_OBJ_FLAG_SCROLLABLE); lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_scroll_dir(c, LV_DIR_VER);
  flex(c, LV_FLEX_FLOW_COLUMN, 6, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
#endif
  MS_BIG(char, v, [1400]);
  time_t tt = p.ts; struct tm lt; localtime_r(&tt, &lt); strftime(v, sizeof(v), (clock_24 ? "%a %b %d, %H:%M:%S" : lt.tm_hour % 12 && lt.tm_hour % 12 < 10 ? "%a %b %d,%l:%M:%S %p" : "%a %b %d, %I:%M:%S %p"), &lt);
  pa_row(c, "Heard", p.ts > 1700000000UL ? v : "Time not set");
  pa_row(c, "Route", PA_ROUTE[route]);
  if (!ok) { snprintf(v, sizeof(v), "Could not decode this packet (%d bytes kept)", len); pa_row(c, "Packet", v); return; }
  int hops = pk.getPathHashCount(), hsz = pk.getPathHashSize();
  // the same packet by other repeaters, as far as the log goes back
  static MSPathCore::Rec* ways = nullptr;
  if (!ways) ways = (MSPathCore::Rec*) heap_caps_malloc(sizeof(MSPathCore::Rec), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (ways) memset(ways, 0, sizeof(*ways));
  if (ways && pk.isRouteFlood() && len == p.len && rf_buf) {
    uint8_t h[MAX_HASH_SIZE], h2[MAX_HASH_SIZE]; pk.calculatePacketHash(h);
    int n = MSUplink::recentPackets(rf_buf, RF_RING);
    for (int i = n - 1; i >= 0; i--) {   // oldest first
      const MSUplink::RfPkt& q = rf_buf[i]; mesh::Packet o;
      if (q.len > sizeof(q.raw) || !o.readFrom(q.raw, q.len) || !o.isRouteFlood() || o.getPayloadType() != pk.getPayloadType()) continue;
      o.calculatePacketHash(h2);
      if (memcmp(h, h2, sizeof(h)) != 0) continue;
      if (!ways->n) ways->t0 = q.ms;
      MSPathCore::add(*ways, o.path_len, o.path, q.snr4, q.rssi, q.ms);
    }
  }
  if (ways && ways->n && (hops || ways->n > 1)) paths_list(c, *ways, false, pa_close);
  else if (!hops) pa_row(c, "Hops", pk.isRouteDirect() ? "0: no repeaters left in the path" : "0: heard straight from the sender");
  else {
    int k = snprintf(v, sizeof(v), "%d repeater%s, in order:", hops, hops == 1 ? "" : "s");
    for (int i = 0; i < hops && k < (int)sizeof(v) - 80; i++) { char nm[56]; hop_name(&pk.path[i * hsz], hsz, nm, sizeof(nm)); k += snprintf(v + k, sizeof(v) - k, "\n> %s", nm); }
    if (pk.isRouteFlood()) snprintf(v + k, sizeof(v) - k, "\n> this radio");
    pa_row(c, pk.isRouteDirect() ? "Path still to go (direct)" : "Path so far", v);
  }
  snprintf(v, sizeof(v), "SNR %+.1f dB · RSSI %d dBm · %d bytes (payload %d)", p.snr4 / 4.0f, p.rssi, p.len, pk.payload_len);
  pa_row(c, "Signal and size", v);
  if (type == PAYLOAD_TYPE_ADVERT && pk.payload_len > PUB_KEY_SIZE + 4 + SIGNATURE_SIZE) {
    const uint8_t* ad = pk.payload + PUB_KEY_SIZE + 4 + SIGNATURE_SIZE;
    AdvertDataParser ap(ad, pk.payload_len - (PUB_KEY_SIZE + 4 + SIGNATURE_SIZE));
    static const char* KIND[5] = { "?", "Companion", "Repeater", "Room", "Sensor" };
    int kd = ap.getType(); if (kd > 4) kd = 0;
    char key[16]; snprintf(key, sizeof(key), "%02X%02X%02X%02X%02X%02X", pk.payload[0], pk.payload[1], pk.payload[2], pk.payload[3], pk.payload[4], pk.payload[5]);
    int k = snprintf(v, sizeof(v), "%s · %s · key %s", ap.hasName() ? ap.getName() : "(no name)", KIND[kd], key);
    if (ap.hasLatLon()) snprintf(v + k, sizeof(v) - k, "\nPosition %.5f, %.5f", ap.getLat(), ap.getLon());
    pa_row(c, "Advert", v);
  } else if (type == PAYLOAD_TYPE_GRP_TXT && pk.payload_len > PATH_HASH_SIZE + CIPHER_MAC_SIZE) {
    bool shown = false;
    for (int i = 0; i < MAX_GROUP_CHANNELS && !shown; i++) {
      ChannelDetails d;
      if (!the_mesh.getChannel(i, d) || d.name[0] == 0 || memcmp(pk.payload, d.channel.hash, PATH_HASH_SIZE) != 0) continue;
      uint8_t plain[MAX_PACKET_PAYLOAD + 1];
      int n = mesh::Utils::MACThenDecrypt(d.channel.secret, plain, &pk.payload[PATH_HASH_SIZE], pk.payload_len - PATH_HASH_SIZE);
      if (n <= 5) continue;   // MAC failed: not this channel (hashes are only 1 byte)
      plain[n] = 0;
      snprintf(v, sizeof(v), "%s\n%s", d.name, (const char*)&plain[5]);
      pa_row(c, "Message", v); shown = true;
    }
    if (!shown) pa_row(c, "Message", "Encrypted for a channel this radio does not have");
  } else if (type == PAYLOAD_TYPE_TXT_MSG || type == PAYLOAD_TYPE_REQ || type == PAYLOAD_TYPE_RESPONSE || type == PAYLOAD_TYPE_PATH) {
    if (pk.payload_len >= 2) {
      char to[48], fr[48]; pa_end(&pk.payload[0], 1, to, sizeof(to)); pa_end(&pk.payload[1], 1, fr, sizeof(fr));
      bool mine = pk.payload[0] == the_mesh.self_id.pub_key[0];
      snprintf(v, sizeof(v), "To %s%s\nFrom %s\nEncrypted: only these two can read it%s", to, mine ? " (maybe this radio)" : "", fr, mine ? ". Messages to you are in Chats." : "");
      pa_row(c, "Addressed", v);
    }
  } else if (type == PAYLOAD_TYPE_ACK && pk.payload_len >= 4) {
    uint32_t a; memcpy(&a, pk.payload, 4); snprintf(v, sizeof(v), "%08lX: a direct message arrived", (unsigned long)a);
    pa_row(c, "Acknowledgement", v);
  }
  int k = 0; for (int i = 0; i < len && k < (int)sizeof(v) - 4; i++) k += snprintf(v + k, sizeof(v) - k, "%02X%s", p.raw[i], (i % 16 == 15) ? "\n" : " ");
  pa_row(c, "Raw bytes", v);
}
static void rf_row_cb(lv_event_t* e) {
  int k = (int)(intptr_t) lv_event_get_user_data(e);
  if (!rf_buf || k < 0 || k >= RF_ROWS) return;
  pa_pkt = rf_buf[rf_map[k]];
  pa_show();
}
static bool rf_paused = false;
static void rf_back(lv_event_t* e) { (void)e; nav_back(); }
static void rf_pause(lv_event_t* e) {
  rf_paused = !rf_paused;
  lv_label_set_text(lv_obj_get_child(lv_event_get_target_obj(e), 0), rf_paused ? LV_SYMBOL_PLAY : LV_SYMBOL_PAUSE);
  refresh_rfmon();
}
static void rf_chip_cb(lv_event_t* e) { rf_filter = (int)(intptr_t) lv_event_get_user_data(e); refresh_rfmon(); lv_obj_scroll_to_y(rf_list, 0, LV_ANIM_OFF); }

void build_rfmon() {
  static bool listening = false;
  if (!listening) listening = MSUplink::addRawListener(rf_raw);
  lv_obj_t* p = pages[P_RFMON] = make_page(true);
  lv_obj_t* h = header(p,
#ifdef MS_TDECK_UI
    "Packet log",
#else
    "Rx log",
#endif
    rf_back, nullptr, nullptr, &rf_sub);   // the app's name for it (2.1.0)
#ifdef MS_TDECK_UI
  lv_obj_set_width(rf_sub, lv_obj_get_style_width(rf_sub, 0) - 36); lv_obj_align(rf_sub, LV_ALIGN_RIGHT_MID, -44, 1);
#else
  lv_obj_set_width(rf_sub, SW - 100); lv_label_set_long_mode(rf_sub, LV_LABEL_LONG_DOT);
#endif
  lv_obj_t* b = button(h, KEYSZ(40, 32), KEYSZ(28, 24), C_SURF_HI, C_TEXT, rf_paused ? LV_SYMBOL_PLAY : LV_SYMBOL_PAUSE, rf_pause, nullptr);
  lv_obj_align(b, LV_ALIGN_RIGHT_MID, -4, 0);
  int l11 = lv_font_get_line_height(&ms_font_11), l13 = lv_font_get_line_height(&ms_font_13);
  // filter chips, scrolling sideways when they do not fit
  int chh = l11 + KEYSZ(14, 7), bar = chh + KEYSZ(8, 6);
  lv_obj_t* chips = box(p, SW, bar, C_BG);
  lv_obj_set_pos(chips, 0, HDR);
  lv_obj_set_style_pad_hor(chips, 6, 0);
  flex(chips, LV_FLEX_FLOW_ROW, 4, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
  lv_obj_add_flag(chips, LV_OBJ_FLAG_SCROLLABLE); lv_obj_set_scroll_dir(chips, LV_DIR_HOR);
  lv_obj_set_scrollbar_mode(chips, LV_SCROLLBAR_MODE_OFF);
  for (int g = 0; g < G_COUNT; g++) {
    rf_chip[g] = button(chips, LV_SIZE_CONTENT, chh, C_SURF_HI, C_TEXT, G_NAME[g], rf_chip_cb, (void*)(intptr_t)g);
    lv_obj_set_style_radius(rf_chip[g], chh / 2, 0);
    lv_obj_set_style_pad_hor(rf_chip[g], 9, 0);
    lv_obj_set_style_text_font(lv_obj_get_child(rf_chip[g], 0), &ms_font_11, 0);
  }
  rf_list = scroll_list(p, SW, FH() - HDR - bar);
  lv_obj_set_pos(rf_list, 0, HDR + bar);
  // rows: type (coloured) | route and hops | age;  SNR · RSSI · size · last hop
  int tw = 0;
  for (int i = 0; i < 16; i++) { int w = lv_text_get_width(PTYPE[i], strlen(PTYPE[i]), &ms_font_13, 0); if (w > tw) tw = w; }
  tw += 8;
  int aw = lv_text_get_width("59 min", 6, &ms_font_11, 0) + 4;
  int rh = 3 + l13 + l11 + 4;
  for (int i = 0; i < RF_ROWS; i++) {
    lv_obj_t* r = rf_row[i] = box(rf_list, SW, rh, NONE);
    lv_obj_set_style_border_side(r, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_color(r, C(C_SURF_HI), 0);
    lv_obj_set_style_border_width(r, 1, 0);
    rf_type[i] = label(r, &ms_font_13, C_TEXT, "");
    lv_obj_set_size(rf_type[i], tw, l13); lv_label_set_long_mode(rf_type[i], LV_LABEL_LONG_DOT); lv_obj_set_pos(rf_type[i], 8, 2);
    rf_route[i] = label(r, &ms_font_13, C_TEXT, "");
    lv_obj_set_size(rf_route[i], SW - 16 - tw - aw, l13); lv_label_set_long_mode(rf_route[i], LV_LABEL_LONG_DOT); lv_obj_set_pos(rf_route[i], 8 + tw, 2);
    rf_age[i] = label(r, &ms_font_11, C_MUTED, "");
    lv_obj_set_size(rf_age[i], aw, l11); lv_obj_set_style_text_align(rf_age[i], LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_pos(rf_age[i], SW - 8 - aw, 2 + (l13 - l11) / 2);
    rf_sig[i] = label(r, &ms_font_11, C_MUTED, "");
    lv_obj_set_size(rf_sig[i], SW - 16, l11); lv_label_set_long_mode(rf_sig[i], LV_LABEL_LONG_DOT); lv_obj_set_pos(rf_sig[i], 8, 2 + l13);
    lv_obj_add_flag(r, LV_OBJ_FLAG_HIDDEN);
    pressable(r);   // was a bare clickable flag: no pressed colour, 38 px touch area
    lv_obj_add_event_cb(r, rf_row_cb, LV_EVENT_CLICKED, (void*)(intptr_t)i);
  }
  rf_empty = label(rf_list, &ms_font_13, C_MUTED, "");
  lv_obj_set_width(rf_empty, SW - 20); lv_label_set_long_mode(rf_empty, LV_LABEL_LONG_WRAP); lv_obj_set_style_pad_all(rf_empty, 10, 0);
}

static void fmt_ms_ago(char* out, size_t n, uint32_t ms) {
  uint32_t s = (millis() - ms) / 1000;
  if (s < 60) snprintf(out, n, "%us", (unsigned)s);
  else if (s < 3600) snprintf(out, n, "%u min", (unsigned)(s / 60));
  else snprintf(out, n, "%u h", (unsigned)(s / 3600));
}

// names of the last hops in view: 30 rows are drawn again for every packet, the contacts are read once per repeater
static const char* rf_hop(const uint8_t* h, int sz) {
  static struct { uint8_t h[4]; uint8_t sz; uint32_t ms; char name[56]; } c[16]; static int next = 0;
  if (sz > 4) sz = 4;
  for (auto& e : c) if (e.sz == sz && memcmp(e.h, h, sz) == 0 && millis() - e.ms < 30000) return e.name;
  auto& e = c[next]; next = (next + 1) % 16;
  memcpy(e.h, h, sz); e.sz = sz; e.ms = millis(); hop_name(h, sz, e.name, sizeof(e.name), "");
  return e.name;
}

void refresh_rfmon() {
  if (!rf_list) return;
  char b[128];
  for (int g = 0; g < G_COUNT; g++) {
    snprintf(b, sizeof(b), "%s %lu", G_NAME[g], (unsigned long)rf_count[g]);
    lv_obj_t* l = lv_obj_get_child(rf_chip[g], 0);
    lbl_set(l, b);
    bool on = g == rf_filter;
    lv_obj_set_style_bg_color(rf_chip[g], C(on ? C_ACCENT : C_SURF_HI), 0);
    lbl_color(l, on ? C_ON_ACCENT : (g == G_ALL ? C_TEXT : group_color(g)));
  }
  snprintf(b, sizeof(b), "%s%lu heard%s", rf_paused ? "Paused · " : "", (unsigned long)MSUplink::packetsSeen(),
           MSUplink::captureOn() ? "" : " · logging off");
  lbl_set(rf_sub, b);
  if (rf_paused) return;   // the list stays as it is (counts keep going)
  if (!rf_buf) rf_buf = (MSUplink::RfPkt*) heap_caps_calloc(RF_RING, sizeof(MSUplink::RfPkt), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  int n = rf_buf ? MSUplink::recentPackets(rf_buf, RF_RING) : 0, shown = 0;
  for (int i = 0; i < n && shown < RF_ROWS; i++) {
    const MSUplink::RfPkt& p = rf_buf[i];
    if (p.len < 2) continue;
    uint8_t hdr = p.raw[0];
    int route = hdr & 3, type = (hdr >> 2) & 15, g = pkt_group(type);
    if (rf_filter != G_ALL && g != rf_filter) continue;
    int o = (route == 0 || route == 3) ? 5 : 1;   // transport codes before the path length
    int hops = 0, hsz = 1; const uint8_t* last_hop = nullptr;
    if (o < p.len) { hsz = (p.raw[o] >> 6) + 1; hops = p.raw[o] & 63; if (hops && o + hsz * hops < (int)sizeof(p.raw)) last_hop = &p.raw[o + 1 + hsz * (hops - 1)]; }
    int k = shown++;
    rf_map[k] = i;
    lv_obj_remove_flag(rf_row[k], LV_OBJ_FLAG_HIDDEN);
    lbl_set(rf_type[k], PTYPE[type]);
    lbl_color(rf_type[k], group_color(g));
    if (hops) snprintf(b, sizeof(b), "%s · %d hop%s", ROUTE[route], hops, hops == 1 ? "" : "s");
    else snprintf(b, sizeof(b), "%s · from sender", ROUTE[route]);
    if (SW < 300) { if (hops) snprintf(b, sizeof(b), "%d hop%s", hops, hops == 1 ? "" : "s"); else strcpy(b, "from sender"); }   // portrait
    lbl_set(rf_route[k], b);
    fmt_ms_ago(b, sizeof(b), p.ms); lbl_set(rf_age[k], b);
    if (last_hop) {   // the repeater it came from, by name; what does not fit beside it is on the packet's own page
      const char* nm = rf_hop(last_hop, hsz);
      const lv_font_t* f = lv_obj_get_style_text_font(rf_sig[k], LV_PART_MAIN);
      for (int cut = 0; cut < 3; cut++) {
        int q = snprintf(b, sizeof(b), "%+.1f dB", p.snr4 / 4.0f);
        if (cut < 2) q += snprintf(b + q, sizeof(b) - q, " · %d dBm", p.rssi);
        if (cut < 1) q += snprintf(b + q, sizeof(b) - q, " · %d B", p.len);
        snprintf(b + q, sizeof(b) - q, " · via %s", nm);
        if (lv_text_get_width(b, strlen(b), f, 0) <= SW - 16) break;
      }
    }
    else snprintf(b, sizeof(b), "%+.1f dB · %d dBm · %d B", p.snr4 / 4.0f, p.rssi, p.len);
    lbl_set(rf_sig[k], b);
  }
  for (int k = shown; k < RF_ROWS; k++) lv_obj_add_flag(rf_row[k], LV_OBJ_FLAG_HIDDEN);
  if (shown) lv_obj_add_flag(rf_empty, LV_OBJ_FLAG_HIDDEN);
  else {
    lv_obj_remove_flag(rf_empty, LV_OBJ_FLAG_HIDDEN);
    if (n == 0) lbl_set(rf_empty, MSUplink::captureOn() ? "Nothing heard yet. Packets show here as they arrive." : "Nothing heard yet. Packets show here as they arrive (turn on logging in MeshSonar if this stays empty).");
    else { snprintf(b, sizeof(b), "No %s packets among the last %d heard. " MS_TAP " All to see every packet.", G_NAME[rf_filter], n); lbl_set(rf_empty, b); }
  }
}

// ------------------------------------------------------------------ radio and node settings
static lv_obj_t *rd_vals, *rd_note, *rd_tx_note;
static float e_freq, e_bw; static int e_sf, e_cr, e_tx; static bool rd_loaded = false;
static const float BWS[] = { 7.8f, 10.4f, 15.6f, 20.8f, 31.25f, 41.7f, 62.5f, 125.0f, 250.0f, 500.0f };

static void rd_load() {
  NodePrefs* p = T->prefs();
  e_freq = p->freq; e_bw = p->bw; e_sf = p->sf; e_cr = p->cr; e_tx = p->tx_power_dbm;
  rd_loaded = true;
}
static void rd_back(lv_event_t* e) { (void)e; rd_loaded = false; settings_return = -1; nav_back(); }
static void name_done(const char* n) { if (*n) { MSCmd::setName(n); refresh_soon(); toast("Name", "Saved. Send an advert so others see it.", -1); } }
static void freq_done(const char* t) { float f = atof(t); if (f >= 150 && f <= 2500) { e_freq = f; refresh_radio(); } else toast("Frequency", "Enter MHz, e.g. 910.525", -1); }

static void step_cb(lv_event_t* e) {
  int id = (int)(intptr_t) lv_event_get_user_data(e);
  int bi = 0; for (int i = 0; i < 10; i++) if (fabsf(BWS[i] - e_bw) < 0.2f) bi = i;
  switch (id) {
    case 0: e_freq -= 0.025f; break;  case 1: e_freq += 0.025f; break;
    case 2: if (bi > 0) e_bw = BWS[bi - 1]; break;  case 3: if (bi < 9) e_bw = BWS[bi + 1]; break;
    case 4: if (e_sf > 5) e_sf--; break;  case 5: if (e_sf < 12) e_sf++; break;
    case 6: if (e_cr > 5) e_cr--; break;  case 7: if (e_cr < 8) e_cr++; break;
    case 8: if (e_tx > -9) e_tx--; break; case 9: if (e_tx < MAX_LORA_TX_POWER) e_tx++; break;
    case 10: {   // MeshCore's presets by country
      static const char* L[MSPresets::N]; for (int i = 0; i < MSPresets::N; i++) L[i] = MSPresets::LIST[i].name;
      pickList("Choose a preset", L, MSPresets::N, MSPresets::find(e_freq, e_bw, e_sf, e_cr, T->prefs()->path_hash_mode + 1), [](int i) {
        if (i < 0) return;
        const MSPresets::Preset& r = MSPresets::LIST[i]; e_freq = r.freq; e_bw = r.bw; e_sf = r.sf; e_cr = r.cr; refresh_radio();
      });
      return; }
    case 11: promptText("Frequency in MHz", "", freq_done, true); return;
  }
  refresh_radio();
}

// ------------------------------------------------------------------ Save: check, apply, then keep or revert
// Save checks the settings (MSBand: the whole channel inside 902-928 MHz, TX power within the radio's limit), applies
// them, and asks "Keep these radio settings?" for 60 s. Keep: done. Revert, or no answer in 60 s: the previous frequency,
// bandwidth, SF, CR and TX power go back. A restart during the 60 s also goes back (the previous settings wait in NVS
// "msradio" until kept). The radio refusing the new settings (repeat on outside the allowed bands) ends the try at once.
// The try-then-keep idea is MeshMesh's radio try / keep / revert; this code is ours.
struct RadioSet { float freq, bw; int8_t sf, cr, tx; };
static RadioSet rt_prev, rt_new;
static bool rt_on = false; static uint32_t rt_deadline = 0, rt_started = 0, rt_last_s = 0xFFFF; static bool rt_checked = false;
static lv_obj_t *rt_ov = nullptr, *rt_lbl = nullptr;
static const uint32_t RT_MS = 60000;

static RadioSet rs_now() { NodePrefs* p = T->prefs(); RadioSet r = { p->freq, p->bw, (int8_t)p->sf, (int8_t)p->cr, (int8_t)p->tx_power_dbm }; return r; }
static bool rs_same_params(const RadioSet& a, const RadioSet& b) { return fabsf(a.freq - b.freq) < 0.0005f && fabsf(a.bw - b.bw) < 0.05f && a.sf == b.sf && a.cr == b.cr; }
static void rs_apply(const RadioSet& r) {
  MSCmd::setRadio(r.freq, r.bw, r.sf, r.cr, T->prefs()->isRepeatEn());
  if (r.tx != T->prefs()->tx_power_dbm) MSCmd::setTxPower(r.tx);
}
static void rt_store(bool pending) {
  Preferences pf; if (!pf.begin("msradio", false)) return;
  if (pending) pf.putBytes("prev", &rt_prev, sizeof(rt_prev)); else pf.remove("prev");
  pf.end();
}
static void rt_close() { if (rt_ov) { lv_obj_delete(rt_ov); rt_ov = nullptr; rt_lbl = nullptr; } }
static void rt_end(bool keep, const char* why) {
  if (!rt_on) return;
  rt_on = false; rt_close(); rt_store(false);
  rd_loaded = false;
  if (!keep) {   // MeshCore takes the old settings back a moment later: show them now, not the ones just given up
    rs_apply(rt_prev);
    e_freq = rt_prev.freq; e_bw = rt_prev.bw; e_sf = rt_prev.sf; e_cr = rt_prev.cr; e_tx = rt_prev.tx; rd_loaded = true;
  }
  char b[120];
  if (keep) snprintf(b, sizeof(b), "Kept %.3f MHz, %g kHz, SF%d, 4/%d, %d dBm", rt_new.freq, rt_new.bw, rt_new.sf, rt_new.cr, rt_new.tx);
  else snprintf(b, sizeof(b), "%s: back to %.3f MHz, %g kHz, SF%d, 4/%d, %d dBm", why, rt_prev.freq, rt_prev.bw, rt_prev.sf, rt_prev.cr, rt_prev.tx);
  Serial.printf("RADIO %s\n", b);
  toast("Radio", b, -1);
  if (cur_page == P_RADIO) refresh_radio();
}
static void rt_btn(lv_event_t* e) { rt_end(lv_event_get_user_data(e) != nullptr, "Reverted"); }
static void rt_dialog() {
  rt_close();
  ui_wake();
  rt_ov = box(lv_layer_top(), DW, SH, NONE);
  lv_obj_set_style_bg_color(rt_ov, lv_color_black(), 0); lv_obj_set_style_bg_opa(rt_ov, LV_OPA_70, 0);
  lv_obj_add_flag(rt_ov, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_t* c = box(rt_ov, SW - 40, LV_SIZE_CONTENT, C_SURF_HI, 12);
  lv_obj_center(c);
  lv_obj_set_style_pad_all(c, 12, 0);
  flex(c, LV_FLEX_FLOW_COLUMN, 8, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  label(c, &ms_font_15b, C_TEXT, "Keep these radio settings?");
  rt_lbl = label(c, &ms_font_13, C_MUTED, "");
  lv_obj_set_width(rt_lbl, SW - 64); lv_label_set_long_mode(rt_lbl, LV_LABEL_LONG_WRAP);
  lv_obj_t* row = box(c, SW - 64, KEYSZ(38, 28), NONE);
  int bw = (SW - 72) / 2;
  lv_obj_t* nb = button(row, bw, KEYSZ(36, 26), C_SURF_HST, C_TEXT, "Revert", rt_btn, nullptr);
  lv_obj_align(nb, LV_ALIGN_LEFT_MID, 0, 0);
  lv_obj_t* yb = button(row, bw, KEYSZ(36, 26), C_ACCENT, C_ON_ACCENT, "Keep", rt_btn, (void*)1);
  lv_obj_align(yb, LV_ALIGN_RIGHT_MID, 0, 0);
  rt_last_s = 0xFFFF;
}

// the Save path, also used by the console ("radio try"). Returns false (with the reason in why) when refused.
static bool radio_try(const RadioSet& r, char* why, size_t wn) {
  MSBand::Result res = MSBand::check(r.freq, r.bw, r.sf, r.cr, r.tx, MAX_LORA_TX_POWER);
  // a preset of another country, or its band once the radio is there (other power, other spreading)
  if (res == MSBand::FREQ_OUT && (MSPresets::find(r.freq, r.bw, r.sf, r.cr) >= 0 || (T->prefs()->freq < MSBand::US_LO && fabsf(r.freq - T->prefs()->freq) < 0.0011f && r.bw <= T->prefs()->bw + 0.05f)))
    res = MSBand::check(910.525f, r.bw, r.sf, r.cr, r.tx, MAX_LORA_TX_POWER);
  if (res != MSBand::OK) { MSBand::message(res, r.freq, r.bw, r.tx, MAX_LORA_TX_POWER, why, wn); return false; }
  if (rt_on) { snprintf(why, wn, "Answer the Keep / Revert question first."); return false; }
  RadioSet cur = rs_now();
  if (rs_same_params(cur, r) && cur.tx == r.tx) { snprintf(why, wn, "No change."); return false; }
  rt_prev = cur; rt_new = r;
  rt_store(true);                    // a restart before Keep goes back to these
  rs_apply(r);
  rt_on = true; rt_checked = false; rt_started = millis(); rt_deadline = rt_started + RT_MS;
  rt_dialog();
  Serial.printf("RADIO try %.3f MHz %g kHz SF%d CR%d %d dBm: keep within 60 s (radio keep / radio revert)\n", r.freq, r.bw, r.sf, r.cr, r.tx);
  return true;
}

void radio_try_loop(uint32_t now) {
  static bool boot_done = false;
  if (!boot_done) {   // restarted during a try: put the previous settings back
    boot_done = true;
    Preferences pf; RadioSet prev; bool have = false;
    if (pf.begin("msradio", true)) { have = pf.getBytesLength("prev") == sizeof(prev) && pf.getBytes("prev", &prev, sizeof(prev)) == sizeof(prev); pf.end(); }
    if (have) {
      rt_prev = prev; rt_new = rs_now(); rt_on = true;
      rt_end(false, "Restarted before Keep");
    }
  }
  if (!rt_on) return;
  if (!rt_checked && now - rt_started > 1500) {   // MeshCore answered by now: did it take them?
    rt_checked = true;
    RadioSet cur = rs_now();
    if (!rs_same_params(cur, rt_new) || cur.tx != rt_new.tx) {
      rt_on = false; rt_close(); rt_store(false); rd_loaded = false;
      toast("Radio", "The radio refused these settings (repeating is only allowed on some frequencies). Nothing changed.", -1);
      Serial.println("RADIO refused by MeshCore, try ended");
      if (cur_page == P_RADIO) refresh_radio();
      return;
    }
  }
  if ((int32_t)(now - rt_deadline) >= 0) { rt_end(false, "No answer in 60 s"); return; }
  uint32_t left = (rt_deadline - now + 999) / 1000;
  if (rt_lbl && left != rt_last_s) {
    rt_last_s = left;
    lv_label_set_text_fmt(rt_lbl, "Now on %.3f MHz, %g kHz, SF%d, 4/%d, %d dBm. If nodes still hear you, " MS_TAP_L " Keep. Going back to %.3f MHz, %g kHz, SF%d, 4/%d, %d dBm in %lu s.",
                          rt_new.freq, rt_new.bw, rt_new.sf, rt_new.cr, rt_new.tx, rt_prev.freq, rt_prev.bw, rt_prev.sf, rt_prev.cr, rt_prev.tx, (unsigned long)left);
  }
}

static void apply_cb(lv_event_t* e) {
  (void)e;
  RadioSet r = { e_freq, e_bw, (int8_t)e_sf, (int8_t)e_cr, (int8_t)e_tx };
  char why[160];
  if (!radio_try(r, why, sizeof(why))) toast("Radio", why, -1);
}

// radio                                    current settings and any try in progress
// radio check <MHz> <kHz> [dBm]            what Save would say
// radio try <MHz> <kHz> <SF> <CR> [dBm]    the Save path: check, apply, 60 s to keep
// radio keep | radio revert
bool radio_console(const char* cmd, const char* arg) {
  if (strcmp(cmd, "radio") != 0) return false;
  RadioSet cur = rs_now();
  if (!arg || !*arg) {
    Serial.printf("RADIO %.3f MHz %g kHz SF%d CR%d %d dBm (max %d)%s", cur.freq, cur.bw, cur.sf, cur.cr, cur.tx, MAX_LORA_TX_POWER, rt_on ? "" : "\n");
    if (rt_on) Serial.printf(" trying, %ld s left, previous %.3f MHz %g kHz SF%d CR%d %d dBm\n", (long)((int32_t)(rt_deadline - millis()) / 1000),
                             rt_prev.freq, rt_prev.bw, rt_prev.sf, rt_prev.cr, rt_prev.tx);
    return true;
  }
  char why[160];
  if (strncmp(arg, "check ", 6) == 0) {
    float f = 0, bw = 0; int tx = cur.tx;
    if (sscanf(arg + 6, "%f %f %d", &f, &bw, &tx) < 2) { Serial.println("ERR radio check <MHz> <kHz> [dBm]"); return true; }
    MSBand::Result r = MSBand::check(f, bw, cur.sf, cur.cr, tx, MAX_LORA_TX_POWER);
    Serial.printf("RADIO check %s\n", MSBand::message(r, f, bw, tx, MAX_LORA_TX_POWER, why, sizeof(why)));
    return true;
  }
  if (strncmp(arg, "try ", 4) == 0) {
    float f = 0, bw = 0; int sf = 0, cr = 0, tx = cur.tx;
    if (sscanf(arg + 4, "%f %f %d %d %d", &f, &bw, &sf, &cr, &tx) < 4) { Serial.println("ERR radio try <MHz> <kHz> <SF> <CR> [dBm]"); return true; }
    RadioSet r = { f, bw, (int8_t)sf, (int8_t)cr, (int8_t)tx };
    if (radio_try(r, why, sizeof(why))) Serial.println("OK radio try");
    else Serial.printf("ERR %s\n", why);
    return true;
  }
  if (strcmp(arg, "keep") == 0) { if (rt_on) { rt_end(true, ""); Serial.println("OK radio keep"); } else Serial.println("ERR no try in progress"); return true; }
  if (strcmp(arg, "revert") == 0) { if (rt_on) { rt_end(false, "Reverted"); Serial.println("OK radio revert"); } else Serial.println("ERR no try in progress"); return true; }
  Serial.println("ERR radio [check <MHz> <kHz> [dBm] | try <MHz> <kHz> <SF> <CR> [dBm] | keep | revert]");
  return true;
}

static void rename_cb(lv_event_t* e) { (void)e; promptText("Node name (what others see)", T->prefs()->node_name, name_done); }

// Landscape: caption, value, - and + on one line. Portrait (and Large text) has no room for that: the caption sits
// on its own small line above the value (they overlapped: "Frequen910.525").
static lv_obj_t* stepper(lv_obj_t* parent, const char* cap, int minus_id, int plus_id) {
  bool narrow = SW < 300;
  lv_obj_t* r = box(parent, SW - 12, narrow ? KEYSZ(48, 40) : KEYSZ(36, 28), NONE);
  lv_obj_t* l = label(r, narrow ? &ms_font_11 : &ms_font_13, C_MUTED, cap);
  if (narrow) { lv_obj_align(l, LV_ALIGN_TOP_LEFT, 4, KEYSZ(5, 2)); }
  else lv_obj_align(l, LV_ALIGN_LEFT_MID, 4, 0);
  lv_obj_t* m = button(r, KEYSZ(40, 32), KEYSZ(32, 24), C_SURF_HI, C_TEXT, LV_SYMBOL_MINUS, step_cb, (void*)(intptr_t)minus_id);
  lv_obj_align(m, LV_ALIGN_RIGHT_MID, KEYSZ(-50, -42), 0);
  lv_obj_t* p = button(r, KEYSZ(40, 32), KEYSZ(32, 24), C_SURF_HI, C_TEXT, LV_SYMBOL_PLUS, step_cb, (void*)(intptr_t)plus_id);
  lv_obj_align(p, LV_ALIGN_RIGHT_MID, -4, 0);
  lv_obj_t* v = label(r, &ms_font_15b, C_TEXT, "");
  if (narrow) lv_obj_align(v, LV_ALIGN_TOP_LEFT, 4, KEYSZ(4, 1) + lv_font_get_line_height(&ms_font_11));   // right under its name
  else lv_obj_align(v, LV_ALIGN_RIGHT_MID, -98, 0);
  return v;
}

static lv_obj_t *v_freq, *v_bw, *v_sf, *v_cr, *v_tx, *v_name;

void build_radio() {
  lv_obj_t* p = pages[P_RADIO] = make_page(true);
  header(p, "Radio and node", rd_back, nullptr, nullptr, nullptr);
  lv_obj_t* body = scroll_list(p, SW, FH() - HDR);
  lv_obj_set_pos(body, 0, HDR);
  lv_obj_set_style_pad_all(body, 6, 0);
  lv_obj_set_style_pad_row(body, 4, 0);
  lv_obj_t* nr = card(body, SW - 12, KEYSZ(40, 30));
  pressable(nr);
  lv_obj_add_event_cb(nr, rename_cb, LV_EVENT_CLICKED, nullptr);
  v_name = label(nr, &ms_font_13, C_TEXT, "");
  lv_obj_set_size(v_name, SW - 12 - 20 - 90, lv_font_get_line_height(&ms_font_13)); lv_label_set_long_mode(v_name, LV_LABEL_LONG_DOT);
  lv_obj_align(v_name, LV_ALIGN_LEFT_MID, 10, 0);
  lv_obj_t* ed = label(nr, &ms_font_11, C_ACCENT, LV_SYMBOL_EDIT " Rename");
  lv_obj_align(ed, LV_ALIGN_RIGHT_MID, -10, 0);
  lv_obj_t* pr = button(body, SW - 12, 34, C_SURF_HI, C_ACCENT, "Choose a preset", step_cb, (void*)10);
  lv_label_set_long_mode(lv_obj_get_child(pr, 0), LV_LABEL_LONG_WRAP);   // wraps to two lines in portrait, never cut
  lv_obj_set_width(lv_obj_get_child(pr, 0), SW - 24);
  lv_obj_set_style_text_align(lv_obj_get_child(pr, 0), LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_height(pr, LV_SIZE_CONTENT); lv_obj_set_style_pad_ver(pr, KEYSZ(8, 5), 0); lv_obj_center(lv_obj_get_child(pr, 0));
  v_freq = stepper(body, "Frequency", 0, 1);
  lv_obj_add_flag(v_freq, LV_OBJ_FLAG_CLICKABLE); lv_obj_set_ext_click_area(v_freq, 12);   // 21 px tall: tap area 45
  lv_obj_add_event_cb(v_freq, step_cb, LV_EVENT_CLICKED, (void*)11);
  v_bw = stepper(body, "Bandwidth", 2, 3);
  v_sf = stepper(body, "Spreading factor", 4, 5);
  v_cr = stepper(body, "Coding rate", 6, 7);
  v_tx = stepper(body, "TX power", 8, 9);
  rd_tx_note = label(body, &ms_font_11, C_MUTED, "");   // MSBoard::txAdvice: what the last few dB cost on this front end
  lv_obj_set_width(rd_tx_note, SW - 12); lv_label_set_long_mode(rd_tx_note, LV_LABEL_LONG_WRAP);
  lv_obj_t* ap = button(body, SW - 12, KEYSZ(38, 28), C_ACCENT, C_ON_ACCENT, LV_SYMBOL_SAVE "  Save radio settings", apply_cb, nullptr);
  (void)ap;
  rd_note = label(body, &ms_font_11, C_MUTED, MS_TAP " the frequency to type it. After Save, confirm within 60 s or the old settings come back. Everyone you talk to needs the same frequency, bandwidth, SF and CR.");
  lv_obj_set_width(rd_note, SW - 12);
  lv_label_set_long_mode(rd_note, LV_LABEL_LONG_WRAP);
  rd_vals = nullptr;
}

void refresh_radio() {
  if (!rd_loaded) rd_load();
  lv_label_set_text(v_name, T->prefs()->node_name);
  lv_label_set_text_fmt(v_freq, "%.3f", e_freq);
  lv_label_set_text_fmt(v_bw, "%g kHz", e_bw);
  lv_label_set_text_fmt(v_sf, "SF%d", e_sf);
  lv_label_set_text_fmt(v_cr, "4/%d", e_cr);
  { int16_t a = MSBoard::antennaDbm10(e_tx);
    lv_label_set_text_fmt(v_tx, "%d dBm", e_tx);   // the chip setting; the antenna figure goes in the note (no room by the buttons)
    const char* adv = MSBoard::txAdvice(e_tx);
    if (a != INT16_MIN) lv_label_set_text_fmt(rd_tx_note, "About %d dBm at the antenna.%s%s", (int)((a + 5) / 10), adv ? " " : "", adv ? adv : "");
    else lv_label_set_text(rd_tx_note, adv ? adv : "");
    if (a != INT16_MIN || adv) lv_obj_remove_flag(rd_tx_note, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(rd_tx_note, LV_OBJ_FLAG_HIDDEN); }
}

}  // namespace MSUI
