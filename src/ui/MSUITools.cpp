// Tools: hub, RF monitor (every packet heard, decoded header), radio statistics, and the radio / node settings
// (name, preset, frequency, bandwidth, spreading factor, coding rate, TX power, adverts).
#include "MSUIPriv.h"
#include "MSCmd.h"
#include "MSUplink.h"

namespace MSUI {

static const char* PTYPE[16] = { "Request", "Response", "Text", "ACK", "Advert", "Channel", "Chan data", "Anon req",
                                 "Path", "Trace", "Multipart", "Control", "Type 12", "Type 13", "Type 14", "Raw" };
static const char* ROUTE[4] = { "flood*", "flood", "direct", "direct*" };

// ------------------------------------------------------------------ hub
static lv_obj_t *tl_stats;
static void tl_back(lv_event_t* e) { (void)e; showPage(P_MORE); }
static void tl_cb(lv_event_t* e) {
  int id = (int)(intptr_t) lv_event_get_user_data(e);
  switch (id) {
    case 0: T->startDiscovery(); showPage(P_DISCOVER); break;
    case 1: showPage(P_RFMON); break;
    case 2: MSCmd::advert(false); toast("Advert", "Sent to nodes in direct range (zero hop)", -1); break;
    case 3: MSCmd::advert(true); toast("Advert", "Sent by flood across the mesh", -1); break;
    case 4: showPage(P_RADIO); break;
    case 5: MSCmd::stats(1); MSCmd::stats(2); MSCmd::stats(0); break;
    case 6: showPage(P_NODES); break;
    case 7: showPage(P_SONAR); break;
    case 8: showPage(P_TERMINAL); break;
    case 9: showPage(P_GPS); break;
    case 10: showPage(P_SENSORS); break;
    case 11: showPage(P_SPECTRUM); break;
    case 12: showPage(P_PROBE); break;
    case 13: showPage(P_APPS); break;
  }
}

void build_tools() {
  lv_obj_t* p = pages[P_TOOLS] = make_page(false);
  lv_obj_t* body = scroll_list(p, SW, CH());
  lv_obj_set_style_pad_all(body, 6, 0);
  lv_obj_set_style_pad_row(body, 6, 0);
  lv_obj_t* hb = box(body, SW - 12, 28, NONE);
  lv_obj_t* bk = button(hb, 40, 28, C_SURF_HI, C_TEXT, LV_SYMBOL_LEFT, tl_back, nullptr);
  lv_obj_align(bk, LV_ALIGN_LEFT_MID, 0, 0);
  lv_obj_t* tt = label(hb, &ms_font_15b, C_TEXT, "Tools");
  lv_obj_align(tt, LV_ALIGN_LEFT_MID, 48, 0);
  lv_obj_t* grid = box(body, SW - 12, LV_SIZE_CONTENT, NONE);
  flex(grid, LV_FLEX_FLOW_ROW_WRAP, 6, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  int cols = portrait() ? 2 : 4, w = (SW - 12 - (cols - 1) * 6) / cols;
  static const char* names[14] = { LV_SYMBOL_LOOP "\nDiscover", LV_SYMBOL_AUDIO "\nRF monitor", LV_SYMBOL_UPLOAD "\nAdvert here", LV_SYMBOL_SHUFFLE "\nAdvert flood",
                                  LV_SYMBOL_SETTINGS "\nRadio", LV_SYMBOL_BARS "\nRadio stats", LV_SYMBOL_LIST "\nContacts", LV_SYMBOL_UPLOAD "\nMeshSonar",
                                  LV_SYMBOL_KEYBOARD "\nTerminal", LV_SYMBOL_GPS "\nGPS", LV_SYMBOL_CHARGE "\nSensors",
                                  LV_SYMBOL_BARS "\nSpectrum", LV_SYMBOL_GPS "\nSignal probe", LV_SYMBOL_DIRECTORY "\nApps" };
  for (int i = 0; i < 14; i++) {
    lv_obj_t* b = card(grid, w, 58);
    pressable(b);
    lv_obj_add_event_cb(b, tl_cb, LV_EVENT_CLICKED, (void*)(intptr_t)i);
    lv_obj_t* l = label(b, &ms_font_13, C_TEXT, names[i]);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(l);
  }
  tl_stats = label(body, &ms_font_11, C_TEXT, "");
  lv_obj_set_width(tl_stats, SW - 12);
  lv_label_set_long_mode(tl_stats, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_bg_color(tl_stats, C(C_SURF), 0);
  lv_obj_set_style_bg_opa(tl_stats, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(tl_stats, 8, 0);
  lv_obj_set_style_pad_all(tl_stats, 8, 0);
}

void refresh_tools() {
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
  lv_obj_t* h = header(p, "RF monitor", rf_back, nullptr, nullptr, &rf_sub);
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
static void rd_back(lv_event_t* e) { (void)e; rd_loaded = false; showPage(P_MORE); }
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
