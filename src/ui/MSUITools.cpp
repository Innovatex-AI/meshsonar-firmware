// Tools: the launcher entries (shared with the Home grid), the Tools tab grid, RF monitor (every packet heard, decoded header), radio statistics, and the radio / node settings
// (name, preset, frequency, bandwidth, spreading factor, coding rate, TX power, adverts).
#include "MSUIPriv.h"
#include "MSDrive.h"
#include "MSIcons.h"
#include "MSCmd.h"
#include "MSUplink.h"
#include "MSWifi.h"
#include "MSOta.h"
#include "MSRf.h"
#include "MSHomeData.h"
#include "lua/MSApps.h"
#include <esp_heap_caps.h>

namespace MSUI {

static const char* PTYPE[16] = { "Request", "Response", "Text", "ACK", "Advert", "Channel", "Chan data", "Anon req",
                                 "Path", "Trace", "Multipart", "Control", "Type 12", "Type 13", "Type 14", "Raw" };
static const char* ROUTE[4] = { "flood*", "flood", "direct", "direct*" };

// ------------------------------------------------------------------ launcher entries (Home grid and Tools grid)
static const char* L_ICON[L_COUNT] = {   // each tile's icon says what the tool is (MSIcons.h)
  MSI_CHATS, MSI_NODES, MSI_MAP, MSI_DISCOVER, MSI_PACKETS, MSI_SPECTRUM, MSI_PROBE, MSI_TRACE, MSI_RADIO, MSI_STATS, MSI_TERMINAL,
  MSI_GPS, MSI_SENSORS, MSI_APPS, MSI_SONAR, MSI_WIFI, MSI_WEB, MSI_UPDATES, MSI_SETTINGS, MSI_ADVERT, MSI_FLOOD, MSI_POWER };
static const char* L_NAME[L_COUNT] = {
  "Chats", "Nodes", "Drive", "Discover", "Packets", "Spectrum", "Signal probe", "Trace", "Radio", "Radio stats", "Terminal", "GPS",
  "Sensors", "Apps", "MeshSonar", "Wi-Fi", "Web console", "Updates", "Settings", "Advert here", "Advert flood", "Screen off" };
const char* launch_icon(int id) { return (id >= 0 && id < L_COUNT) ? L_ICON[id] : "?"; }
const char* launch_name(int id) { return (id >= 0 && id < L_COUNT) ? L_NAME[id] : "?"; }

static lv_obj_t *tl_body, *tl_stats;
static lv_obj_t* tl_st[L_COUNT];
static const uint8_t TOOLS[] = { L_NODES, L_DISCOVER, L_RFMON, L_SPECTRUM, L_PROBE, L_TRACE, L_RADIO, L_STATS, L_TERMINAL, L_GPS,
                                 L_SENSORS, L_APPS, L_SONAR, L_ADVERT, L_FLOOD };

static void show_stats() {   // Radio stats: ask the radio, open Tools and bring the stats card into view
  MSCmd::stats(1); MSCmd::stats(2); MSCmd::stats(0);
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
    case L_SPECTRUM: showPage(P_SPECTRUM); break;
    case L_PROBE: showPage(P_PROBE); break;
    case L_TRACE: showPage(P_NODES); toast("Trace", "Tap a contact, then Trace: it shows the signal at every hop", -1); break;
    case L_RADIO: showPage(P_RADIO); break;
    case L_STATS: show_stats(); break;
    case L_TERMINAL: showPage(P_TERMINAL); break;
    case L_GPS: showPage(P_GPS); break;
    case L_SENSORS: showPage(P_SENSORS); break;
    case L_APPS: showPage(P_APPS); break;
    case L_SONAR: showPage(P_SONAR); break;
    case L_WIFI: if (MSWifi::enabled()) MSWifi::startScan(); showPage(P_WIFI); break;
    case L_WEBCON: showPage(P_WEBCON); break;
    case L_UPDATE: showPage(P_UPDATE); break;
    case L_SETTINGS: showPage(P_SETTINGS); break;
    case L_ADVERT: MSCmd::advert(false); toast("Advert", "Sent to nodes in direct range (zero hop)", -1); break;
    case L_FLOOD: MSCmd::advert(true); toast("Advert", "Sent by flood across the mesh", -1); break;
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
    case L_SPECTRUM: if (MSRf::scanning()) { snprintf(out, n, "Scanning"); *hot = true; } else snprintf(out, n, "Band scan"); break;
    case L_PROBE: snprintf(out, n, "TX left %d%%", MSRf::txBudgetPct()); break;
    case L_TRACE: {
      const UITask::TraceResult& tr = T->lastTrace();
      if (tr.at_ms) snprintf(out, n, "Last: %d hops", tr.len); else snprintf(out, n, "Pick a node");
      break;
    }
    case L_RADIO: snprintf(out, n, "%.3f MHz", pr->freq); break;
    case L_STATS: { const MSCmd::Reply* r = MSCmd::lastRadio(); if (r) snprintf(out, n, "Noise %d", r->noise_floor); else snprintf(out, n, "Tap to read"); break; }
    case L_TERMINAL: snprintf(out, n, "Commands"); break;
    case L_GPS: {
      LocationProvider* lp = T->sensors() ? T->sensors()->getLocationProvider() : nullptr;
      if (!pr->gps_enabled || !lp) snprintf(out, n, "Off");
      else if (lp->isValid()) { snprintf(out, n, "Fix · %ld sats", lp->satellitesCount()); *hot = true; }
      else snprintf(out, n, "Searching");
      break;
    }
    case L_SENSORS: {
      const MSSensorLog::Sample* sm = MSSensorLog::count() ? MSSensorLog::at(MSSensorLog::count() - 1) : nullptr;
      if (sm && (sm->flags & MSSensorLog::F_TEMP)) snprintf(out, n, "%.1f C", sm->temp10 / 10.0f);
      else snprintf(out, n, "Readings");
      break;
    }
    case L_APPS: {
      const MSApps::Info* in = MSApps::current();
      if (MSApps::running() && in) { snprintf(out, n, "%s", in->name); *hot = true; }
      else snprintf(out, n, "%d installed", MSApps::count());
      break;
    }
    case L_SONAR:
      if (MSUplink::shareOn()) { snprintf(out, n, "%s", MSUplink::mqttConnected() ? "Sharing" : "Share waiting"); *hot = MSUplink::mqttConnected(); }
      else snprintf(out, n, "%s", MSUplink::captureOn() ? "Logging" : "Off");
      break;
    case L_WIFI:
      if (MSWifi::connected()) { snprintf(out, n, "%s", MSWifi::ssid()); *hot = true; }
      else snprintf(out, n, "%s", MSWifi::enabled() ? "On" : "Off");
      break;
    case L_WEBCON: if (MSWifi::connected()) snprintf(out, n, "%s", MSWifi::ip().c_str()); else snprintf(out, n, "Needs Wi-Fi"); break;
    case L_UPDATE:
      if (MSOta::busy()) { snprintf(out, n, "%d %%", MSOta::progress()); *hot = true; }
      else if (MSOta::offer().valid && MSOta::offer().newer) { snprintf(out, n, "New %s", MSOta::offer().version); *hot = true; }
      else snprintf(out, n, "v" MS_FW_VERSION);
      break;
    case L_SETTINGS: snprintf(out, n, "All settings"); break;
    case L_ADVERT: snprintf(out, n, "Nearby only"); break;
    case L_FLOOD: snprintf(out, n, "Whole mesh"); break;
    case L_SCREEN_OFF: snprintf(out, n, "Saves power"); break;
  }
}

// ------------------------------------------------------------------ Tools tab: every tool as a tile, radio stats below
void build_tools() {
  lv_obj_t* p = pages[P_TOOLS] = make_page(false);
  tl_body = scroll_list(p, SW, CH());
  lv_obj_set_style_pad_all(tl_body, 6, 0);
  lv_obj_set_style_pad_row(tl_body, 6, 0);
  for (int i = 0; i < L_COUNT; i++) tl_st[i] = nullptr;
  lv_obj_t* grid = tile_grid(tl_body, SW - 12);
  int w = tile_w(SW - 12);
  for (unsigned i = 0; i < sizeof(TOOLS); i++) {
    int id = TOOLS[i];
    tile(grid, w, L_ICON[id], L_NAME[id], launch_cb, (void*)(intptr_t)id, &tl_st[id], &ms_icons_22, id == L_FLOOD ? C_BEACON : C_ACCENT);
  }
  tl_stats = label(tl_body, &ms_font_11, C_TEXT, "");
  lv_obj_set_width(tl_stats, SW - 12);
  lv_label_set_long_mode(tl_stats, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_bg_color(tl_stats, C(C_SURF), 0);
  lv_obj_set_style_bg_opa(tl_stats, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(tl_stats, 8, 0);
  lv_obj_set_style_pad_all(tl_stats, 8, 0);
}

void refresh_tools() {
  char st[40]; bool hot;
  for (unsigned i = 0; i < sizeof(TOOLS); i++) { launch_status(TOOLS[i], st, sizeof(st), &hot); tile_set_status(tl_st[TOOLS[i]], st, hot); }
  const MSCmd::Reply* rr = MSCmd::lastRadio();
  const MSCmd::Reply* pp = MSCmd::lastPackets();
  bool have_radio = rr != nullptr, have_pk = pp != nullptr;
  const MSCmd::Reply& radio_rep = rr ? *rr : MSCmd::last();
  const MSCmd::Reply& pk_rep = pp ? *pp : MSCmd::last();
  static uint32_t asked = 0;
  if (millis() - asked > 15000) { asked = millis(); MSCmd::stats(1); MSCmd::stats(2); }
  char buf[500]; int o = 0;
  o += snprintf(buf + o, sizeof(buf) - o, "Radio stats");
  if (have_radio) {
    uint32_t up = millis() / 1000; if (!up) up = 1;
    o += snprintf(buf + o, sizeof(buf) - o, "\nNoise floor %d dBm · last RSSI %d dBm · last SNR %.1f dB\nAirtime since start: TX %lus (%.2f %%), RX %lus (%.1f %%)",
                  radio_rep.noise_floor, radio_rep.last_rssi, radio_rep.last_snr4 / 4.0f, (unsigned long)radio_rep.air_tx_s, radio_rep.air_tx_s * 100.0f / up,
                  (unsigned long)radio_rep.air_rx_s, radio_rep.air_rx_s * 100.0f / up);
    float af = T->prefs()->airtime_factor;
    if (af > 0) o += snprintf(buf + o, sizeof(buf) - o, "\nTX budget: airtime factor %.1f (at most about %.0f %% of the time)", af, 100.0f / (1.0f + af));
  }
  if (have_pk) o += snprintf(buf + o, sizeof(buf) - o, "\nPackets received %lu (flood %lu, direct %lu, errors %lu)\nPackets sent %lu (flood %lu, direct %lu)",
                             (unsigned long)pk_rep.pk_recv, (unsigned long)pk_rep.pk_recv_flood, (unsigned long)pk_rep.pk_recv_direct, (unsigned long)pk_rep.pk_recv_err,
                             (unsigned long)pk_rep.pk_sent, (unsigned long)pk_rep.pk_sent_flood, (unsigned long)pk_rep.pk_sent_direct);
  if (!have_radio && !have_pk) o += snprintf(buf + o, sizeof(buf) - o, "\nAsking the radio...");
  lv_label_set_text(tl_stats, buf);
}

// ------------------------------------------------------------------ RF monitor
static lv_obj_t *rf_list, *rf_sub;
static bool rf_paused = false;
static void rf_back(lv_event_t* e) { (void)e; showPage(P_TOOLS); }
static void rf_pause(lv_event_t* e) { (void)e; rf_paused = !rf_paused; lv_label_set_text(lv_obj_get_child(lv_event_get_target_obj(e), 0), rf_paused ? LV_SYMBOL_PLAY : LV_SYMBOL_PAUSE); }

void build_rfmon() {
  lv_obj_t* p = pages[P_RFMON] = make_page(true);
  lv_obj_t* h = header(p, "Packets", rf_back, nullptr, nullptr, &rf_sub);
  lv_obj_t* b = button(h, 40, 28, C_SURF_HI, C_TEXT, LV_SYMBOL_PAUSE, rf_pause, nullptr);
  lv_obj_align(b, LV_ALIGN_RIGHT_MID, -4, 0);
  rf_list = scroll_list(p, SW, FH() - 34);
  lv_obj_set_pos(rf_list, 0, 34);
}

void refresh_rfmon() {
  if (rf_paused) return;
  MSUplink::RfPkt pk[48];
  int n = MSUplink::recentPackets(pk, 48);
  lv_label_set_text_fmt(rf_sub, "%lu packets heard since start%s", (unsigned long)MSUplink::packetsSeen(), MSUplink::captureOn() ? "" : " · turn on logging in MeshSonar");
  lv_obj_clean(rf_list);
  for (int i = 0; i < n && i < 40; i++) {
    const MSUplink::RfPkt& p = pk[i];
    if (p.len < 2) continue;
    uint8_t hdr = p.raw[0];
    int route = hdr & 3, type = (hdr >> 2) & 15;
    int o = (route == 0 || route == 3) ? 5 : 1;
    int hops = 0, hsz = 1; uint8_t last_hop = 0;
    if (o < p.len) { hsz = (p.raw[o] >> 6) + 1; hops = p.raw[o] & 63; if (hops && o + hsz * hops < (int)sizeof(p.raw)) last_hop = p.raw[o + 1 + hsz * (hops - 1)]; }
    char title[48], sub[80], clk[8];
    fmt_clock(clk, sizeof(clk), p.ts);
    snprintf(title, sizeof(title), "%s  ·  %s", PTYPE[type], ROUTE[route]);
    if (hops) snprintf(sub, sizeof(sub), "%s · %+.1f dB · %d dBm · %d bytes · %d hop%s, last %02X", clk, p.snr4 / 4.0f, p.rssi, p.len, hops, hops == 1 ? "" : "s", last_hop);
    else snprintf(sub, sizeof(sub), "%s · %+.1f dB · %d dBm · %d bytes · direct from sender", clk, p.snr4 / 4.0f, p.rssi, p.len);
    uint32_t col = type == 4 ? C_BEACON : (type == 5 || type == 2 ? C_ACCENT : C_TEXT);
    char tag[4]; snprintf(tag, sizeof(tag), "%d", type);
    list_row(rf_list, tag, C_SURF_HI, col, title, sub, nullptr);
  }
  if (n == 0) { lv_obj_t* l = label(rf_list, &ms_font_13, C_MUTED, "Nothing heard yet. Packets show here as they arrive."); lv_obj_set_width(l, SW - 20); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP); lv_obj_set_style_pad_all(l, 10, 0); }
}

// ------------------------------------------------------------------ radio and node settings
static lv_obj_t *rd_vals, *rd_note;
static float e_freq, e_bw; static int e_sf, e_cr, e_tx; static bool rd_loaded = false;
static const float BWS[] = { 7.8f, 10.4f, 15.6f, 20.8f, 31.25f, 41.7f, 62.5f, 125.0f, 250.0f, 500.0f };

static void rd_load() {
  NodePrefs* p = T->prefs();
  e_freq = p->freq; e_bw = p->bw; e_sf = p->sf; e_cr = p->cr; e_tx = p->tx_power_dbm;
  rd_loaded = true;
}
static void rd_back(lv_event_t* e) { (void)e; rd_loaded = false; showPage(P_TOOLS); }
static void name_done(const char* n) { if (*n) { MSCmd::setName(n); toast("Name", "Saved. Send an advert so others see it.", -1); } }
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
    case 10: e_freq = 910.525f; e_bw = 62.5f; e_sf = 7; e_cr = 5; break;   // USA/Canada (recommended) preset
    case 11: promptText("Frequency in MHz", "", freq_done); return;
  }
  refresh_radio();
}

static void apply_cb(lv_event_t* e) {
  (void)e;
  MSCmd::setRadio(e_freq, e_bw, e_sf, e_cr);
  if (e_tx != T->prefs()->tx_power_dbm) MSCmd::setTxPower(e_tx);
  toast("Radio", "Saved. Other nodes must use the same settings to hear you.", -1);
}
static void rename_cb(lv_event_t* e) { (void)e; promptText("Node name (what others see)", T->prefs()->node_name, name_done); }

static lv_obj_t* stepper(lv_obj_t* parent, const char* cap, int minus_id, int plus_id) {
  lv_obj_t* r = box(parent, SW - 12, 36, NONE);
  lv_obj_t* l = label(r, &ms_font_13, C_MUTED, cap); lv_obj_align(l, LV_ALIGN_LEFT_MID, 4, 0);
  lv_obj_t* m = button(r, 40, 32, C_SURF_HI, C_TEXT, LV_SYMBOL_MINUS, step_cb, (void*)(intptr_t)minus_id);
  lv_obj_align(m, LV_ALIGN_RIGHT_MID, -50, 0);
  lv_obj_t* p = button(r, 40, 32, C_SURF_HI, C_TEXT, LV_SYMBOL_PLUS, step_cb, (void*)(intptr_t)plus_id);
  lv_obj_align(p, LV_ALIGN_RIGHT_MID, -4, 0);
  lv_obj_t* v = label(r, &ms_font_15b, C_TEXT, "");
  lv_obj_align(v, LV_ALIGN_RIGHT_MID, -98, 0);
  return v;
}

static lv_obj_t *v_freq, *v_bw, *v_sf, *v_cr, *v_tx, *v_name;

void build_radio() {
  lv_obj_t* p = pages[P_RADIO] = make_page(true);
  header(p, "Radio and node", rd_back, nullptr, nullptr, nullptr);
  lv_obj_t* body = scroll_list(p, SW, FH() - 34);
  lv_obj_set_pos(body, 0, 34);
  lv_obj_set_style_pad_all(body, 6, 0);
  lv_obj_set_style_pad_row(body, 4, 0);
  lv_obj_t* nr = card(body, SW - 12, 40);
  pressable(nr);
  lv_obj_add_event_cb(nr, rename_cb, LV_EVENT_CLICKED, nullptr);
  v_name = label(nr, &ms_font_13, C_TEXT, "");
  lv_obj_align(v_name, LV_ALIGN_LEFT_MID, 10, 0);
  lv_obj_t* ed = label(nr, &ms_font_11, C_ACCENT, LV_SYMBOL_EDIT " Rename");
  lv_obj_align(ed, LV_ALIGN_RIGHT_MID, -10, 0);
  lv_obj_t* pr = button(body, SW - 12, 34, C_SURF_HI, C_ACCENT, "Use the USA / Canada preset (910.525 MHz, BW 62.5, SF7, CR5)", step_cb, (void*)10);
  lv_label_set_long_mode(lv_obj_get_child(pr, 0), LV_LABEL_LONG_DOT);
  lv_obj_set_width(lv_obj_get_child(pr, 0), SW - 24);
  v_freq = stepper(body, "Frequency", 0, 1);
  lv_obj_add_flag(v_freq, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(v_freq, step_cb, LV_EVENT_CLICKED, (void*)11);
  v_bw = stepper(body, "Bandwidth", 2, 3);
  v_sf = stepper(body, "Spreading factor", 4, 5);
  v_cr = stepper(body, "Coding rate", 6, 7);
  v_tx = stepper(body, "TX power", 8, 9);
  lv_obj_t* ap = button(body, SW - 12, 38, C_ACCENT, C_ON_ACCENT, LV_SYMBOL_SAVE "  Save radio settings", apply_cb, nullptr);
  (void)ap;
  rd_note = label(body, &ms_font_11, C_MUTED, "Tap the frequency to type it. Changes apply when saved; every node you talk to needs the same frequency, bandwidth, SF and CR.");
  lv_obj_set_width(rd_note, SW - 12);
  lv_label_set_long_mode(rd_note, LV_LABEL_LONG_WRAP);
  rd_vals = nullptr;
}

void refresh_radio() {
  if (!rd_loaded) rd_load();
  lv_label_set_text_fmt(v_name, "Name: %s", T->prefs()->node_name);
  lv_label_set_text_fmt(v_freq, "%.3f", e_freq);
  lv_label_set_text_fmt(v_bw, "%g kHz", e_bw);
  lv_label_set_text_fmt(v_sf, "SF%d", e_sf);
  lv_label_set_text_fmt(v_cr, "4/%d", e_cr);
  lv_label_set_text_fmt(v_tx, "%d dBm", e_tx);
}

}  // namespace MSUI
