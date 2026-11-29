// Nodes: contact list (type filters, favourites, search, recently heard), contact detail with every action the official app
// has (message, login, status, telemetry, neighbours, trace, path reset, share, favourite, remove) and the repeater
// command console; repeater discovery.
#include "MSUIPriv.h"
#include "MSCmd.h"
#include <helpers/AdvertDataHelpers.h>
#include <helpers/sensors/LPPDataHelpers.h>
#include <math.h>

namespace MSUI {

static lv_obj_t *n_list, *n_chip[6];
static int n_mode = 0;            // 0 all, 1 favourites, 2 companions, 3 repeaters, 4 rooms, 5 heard
static char n_search[24] = "";
static ContactInfo* n_cache = nullptr; static int n_count = 0;

// contact detail
static uint8_t cd_pub[32]; static bool cd_valid = false;
static lv_obj_t *cd_title, *cd_sub, *cd_info, *cd_actions, *cd_result, *cd_console;
static uint32_t cd_seen_seq = 0;
static int cd_view = 0;           // 0 info, 1 status, 2 telemetry, 3 neighbours, 4 trace, 5 console

static double km_between(double la1, double lo1, double la2, double lo2) {
  double p = M_PI / 180.0;
  double a = sin((la2 - la1) * p / 2) * sin((la2 - la1) * p / 2) + cos(la1 * p) * cos(la2 * p) * sin((lo2 - lo1) * p / 2) * sin((lo2 - lo1) * p / 2);
  return 6371.0 * 2 * atan2(sqrt(a), sqrt(1 - a));
}

// ------------------------------------------------------------------ list
static void node_cb(lv_event_t* e) {
  int i = (int)(intptr_t) lv_event_get_user_data(e);
  if (i >= 0 && i < n_count) open_contact(n_cache[i].id.pub_key);
}
static void chip_cb(lv_event_t* e) { n_mode = (int)(intptr_t) lv_event_get_user_data(e); refresh_nodes(); }
static void search_done(const char* t) { strncpy(n_search, t, sizeof(n_search) - 1); refresh_nodes(); }
static void search_cb(lv_event_t* e) { (void)e; promptText("Search contacts by name", n_search, search_done); }
Page discover_back = P_NODES;
void open_discover(Page back_to) { discover_back = back_to; T->startDiscovery(); showPage(P_DISCOVER); }
static void disc_cb(lv_event_t* e) { (void)e; open_discover(P_NODES); }
static void nodes_back(lv_event_t* e) { (void)e; showPage(P_TOOLS); }   // Nodes is opened from Tools or Home: back to that tab

void build_nodes() {
  lv_obj_t* p = pages[P_NODES] = make_page(false);
  lv_obj_t* h = box(p, SW, 34, C_BG);
  lv_obj_t* bk = button(h, 36, 28, C_SURF_HI, C_TEXT, LV_SYMBOL_LEFT, nodes_back, nullptr);
  lv_obj_align(bk, LV_ALIGN_LEFT_MID, 4, 0);
  lv_obj_t* row = box(h, SW - 124, 34, NONE);
  lv_obj_set_pos(row, 44, 0);
  flex(row, LV_FLEX_FLOW_ROW, 4, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
  lv_obj_add_flag(row, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_scroll_dir(row, LV_DIR_HOR);
  lv_obj_set_scrollbar_mode(row, LV_SCROLLBAR_MODE_OFF);
  static const char* names[6] = { "All", LV_SYMBOL_OK " Fav", "People", "Repeaters", "Rooms", "Heard" };
  for (int i = 0; i < 6; i++) {
    n_chip[i] = button(row, LV_SIZE_CONTENT, 26, C_SURF_HI, C_MUTED, names[i], chip_cb, (void*)(intptr_t)i);
    lv_obj_set_style_pad_hor(n_chip[i], 9, 0);
    lv_obj_set_style_radius(n_chip[i], 13, 0);
  }
  lv_obj_t* sb = button(h, 36, 28, C_SURF_HI, C_MUTED, LV_SYMBOL_EYE_OPEN, search_cb, nullptr);
  lv_obj_align(sb, LV_ALIGN_RIGHT_MID, -42, 0);
  lv_obj_t* db = button(h, 36, 28, C_ACCENT, C_ON_ACCENT, LV_SYMBOL_LOOP, disc_cb, nullptr);
  lv_obj_align(db, LV_ALIGN_RIGHT_MID, -4, 0);
  n_list = scroll_list(p, SW, CH() - 34);
  lv_obj_set_pos(n_list, 0, 34);
  if (!n_cache) n_cache = (ContactInfo*) heap_caps_calloc(MAX_CONTACTS, sizeof(ContactInfo), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

void refresh_nodes() {
  for (int i = 0; i < 6; i++) {
    lv_obj_set_style_bg_color(n_chip[i], C(i == n_mode ? C_ACCENT : C_SURF_HI), 0);
    lv_obj_set_style_text_color(lv_obj_get_child(n_chip[i], 0), C(i == n_mode ? C_ON_ACCENT : C_MUTED), 0);
  }
  lv_obj_clean(n_list);
  char sub[80], age[12];
  if (n_search[0]) {
    lv_obj_t* f = list_row(n_list, LV_SYMBOL_CLOSE, C_SURF_HI, C_MUTED, "Clear search", n_search, nullptr);
    lv_obj_add_event_cb(f, [](lv_event_t* e) { (void)e; n_search[0] = 0; refresh_nodes(); }, LV_EVENT_CLICKED, nullptr);
  }
  if (n_mode == 5) {   // recently heard adverts (also nodes that are not contacts)
    AdvertPath ap[16];
    int n = the_mesh.getRecentlyHeard(ap, 16);
    for (int i = 0; i < n; i++) {
      if (ap[i].name[0] == 0) continue;
      snprintf(sub, sizeof(sub), "%d hop%s · %02X%02X%02X", ap[i].path_len & 63, (ap[i].path_len & 63) == 1 ? "" : "s", ap[i].pubkey_prefix[0], ap[i].pubkey_prefix[1], ap[i].pubkey_prefix[2]);
      fmt_age(age, sizeof(age), ap[i].recv_timestamp);
      lv_obj_t* r = list_row(n_list, LV_SYMBOL_WIFI, C_SURF_HI, C_ACCENT, ap[i].name, sub, age);
      ContactInfo* c = the_mesh.lookupContactByPubKey(ap[i].pubkey_prefix, 6);
      if (c) lv_obj_add_event_cb(r, [](lv_event_t* e) { open_contact((const uint8_t*)lv_event_get_user_data(e)); }, LV_EVENT_CLICKED, c->id.pub_key);
    }
    if (n == 0) { lv_obj_t* l = label(n_list, &ms_font_13, C_MUTED, "Nothing heard yet."); lv_obj_set_style_pad_all(l, 10, 0); }
    return;
  }
  {   // contact table use against this build's limit (MeshCore MAX_CONTACTS)
    int total = the_mesh.getNumContacts();
    lv_obj_t* cap = label(n_list, &ms_font_11, total >= MAX_CONTACTS * 9 / 10 ? C_BEACON : C_MUTED, "");
    lv_label_set_text_fmt(cap, "%d of %d contacts%s", total, MAX_CONTACTS, total >= MAX_CONTACTS ? " · full: the oldest is replaced" : total >= MAX_CONTACTS * 9 / 10 ? " · nearly full" : "");
    lv_obj_set_style_pad_hor(cap, 8, 0); lv_obj_set_style_pad_ver(cap, 4, 0);
  }
  n_count = 0;
  ContactsIterator it = the_mesh.startContactsIterator();
  ContactInfo c;
  while (n_cache && n_count < MAX_CONTACTS && it.hasNext(&the_mesh, c)) {
    if (n_mode == 1 && !c.isFav()) continue;
    if (n_mode == 2 && c.type != ADV_TYPE_CHAT) continue;
    if (n_mode == 3 && c.type != ADV_TYPE_REPEATER) continue;
    if (n_mode == 4 && c.type != ADV_TYPE_ROOM) continue;
    if (n_search[0] && !strcasestr(c.name, n_search)) continue;
    n_cache[n_count++] = c;
  }
  for (int i = 1; i < n_count; i++)   // newest heard first
    for (int j = i; j > 0 && n_cache[j].lastmod > n_cache[j - 1].lastmod; j--) { ContactInfo t = n_cache[j]; n_cache[j] = n_cache[j - 1]; n_cache[j - 1] = t; }
  double mylat, mylon; bool me = my_position(mylat, mylon);
  int shown = n_count < 60 ? n_count : 60;
  for (int i = 0; i < shown; i++) {
    ContactInfo& ci = n_cache[i];
    char path[24], dist[24] = "";
    if (ci.out_path_len == 0xFF) snprintf(path, sizeof(path), "no path");
    else if ((ci.out_path_len & 63) == 0) snprintf(path, sizeof(path), "direct");
    else snprintf(path, sizeof(path), "%d hop%s", ci.out_path_len & 63, (ci.out_path_len & 63) == 1 ? "" : "s");
    if (me && (ci.gps_lat || ci.gps_lon)) snprintf(dist, sizeof(dist), " · %.1f km", km_between(mylat, mylon, ci.gps_lat / 1e6, ci.gps_lon / 1e6));
    snprintf(sub, sizeof(sub), "%s%s · %s%s", ci.isFav() ? LV_SYMBOL_OK " " : "", type_name(ci.type), path, dist);
    fmt_age(age, sizeof(age), ci.lastmod);
    const char* tag = ci.type == ADV_TYPE_REPEATER ? "RPT" : ci.type == ADV_TYPE_ROOM ? "RM" : ci.type == ADV_TYPE_SENSOR ? "SN" : "";
    char tg[4];
    if (!*tag) { snprintf(tg, sizeof(tg), "%c%c", ci.name[0] ? ci.name[0] : '?', ci.name[1] && ci.name[1] != ' ' ? ci.name[1] : ' '); tag = tg; }
    uint32_t fg = ci.type == ADV_TYPE_REPEATER ? C_BEACON : (ci.type == ADV_TYPE_ROOM ? C_ACCENT : C_TEXT);
    lv_obj_t* r = list_row(n_list, tag, C_SURF_HI, fg, ci.name, sub, age);
    lv_obj_add_event_cb(r, node_cb, LV_EVENT_CLICKED, (void*)(intptr_t)i);
  }
  if (n_count == 0) {
    lv_obj_t* l = label(n_list, &ms_font_13, C_MUTED, n_search[0] ? "No contact matches." : "None here yet. Tap the round arrows to discover repeaters nearby.");
    lv_obj_set_width(l, SW - 20); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP); lv_obj_set_style_pad_all(l, 10, 0);
  }
}

// ------------------------------------------------------------------ contact detail
static ContactInfo* cd_contact() { return cd_valid ? the_mesh.lookupContactByPubKey(cd_pub, 32) : nullptr; }

void open_contact(const uint8_t* prefix) {
  ContactInfo* c = the_mesh.lookupContactByPubKey(prefix, 6);
  if (!c) return;
  memcpy(cd_pub, c->id.pub_key, 32); cd_valid = true;
  cd_view = 0;
  showPage(P_CONTACT);
}

static void cd_back(lv_event_t* e) { (void)e; showPage(P_NODES); }

static void cd_login_done(const char* pw) { MSCmd::login(cd_pub, pw); cd_view = 0; refresh_contact(); }
static void cli_done(const char* cmd) { if (*cmd) { T->sendCLI(cd_pub, cmd); cd_view = 5; refresh_contact(); } }
static void remove_done(const char* typed) {
  if (strcmp(typed, "remove") != 0) return;
  MSCmd::removeContact(cd_pub);
  cd_valid = false;
  showPage(P_NODES);
}

static void do_trace() {
  ContactInfo* c = cd_contact();
  if (!c) return;
  uint8_t path[16]; int n = 0;
  if (c->out_path_len == 0xFF) { toast("Trace", "No path to this node yet: message it or wait for its advert", -1); return; }
  int hops = c->out_path_len & 63;
  if (hops > 7) hops = 7;
  // out along the stored path, through the node itself, and back the same way
  for (int i = 0; i < hops; i++) path[n++] = c->out_path[i];
  path[n++] = c->id.pub_key[0];
  for (int i = hops - 1; i >= 0; i--) path[n++] = c->out_path[i];
  T->startTrace(path, n);
  cd_view = 4;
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
  switch (id) {
    case 0: open_thread(0, c->id.pub_key, c->name); return;
    case 1: promptText(c->type == ADV_TYPE_ROOM ? "Room password (blank for guest)" : "Repeater admin password (blank for guest)", "", cd_login_done); return;
    case 2: MSCmd::status(cd_pub); cd_view = 1; break;
    case 3: MSCmd::telemetry(cd_pub); cd_view = 2; break;
    case 4: MSCmd::neighbours(cd_pub); cd_view = 3; break;
    case 5: do_trace(); break;
    case 6: promptText("Command for the repeater (e.g. get name, clock, ver)", "", cli_done); return;
    case 7: MSCmd::resetPath(cd_pub); toast("Path", "Path reset: the next message goes by flood", -1); break;
    case 8: MSCmd::shareContact(cd_pub); toast("Shared", "Contact sent to nodes in direct range", -1); break;
    case 9: MSCmd::setFavourite(*c, !c->isFav()); break;
    case 10: promptText("Type remove to delete this contact", "", remove_done); return;
    case 11: ping_repeater(c->id.pub_key); open_thread(0, c->id.pub_key, c->name); return;   // result is a line in its thread
  }
  refresh_contact();
}

void build_contact() {
  lv_obj_t* p = pages[P_CONTACT] = make_page(true);
  header(p, "", cd_back, nullptr, &cd_title, &cd_sub);
  lv_obj_t* body = scroll_list(p, SW, FH() - 34);
  lv_obj_set_pos(body, 0, 34);
  lv_obj_set_style_pad_all(body, 6, 0);
  lv_obj_set_style_pad_row(body, 6, 0);
  cd_info = label(body, &ms_font_11, C_TEXT, "");
  lv_obj_set_width(cd_info, SW - 12);
  lv_label_set_long_mode(cd_info, LV_LABEL_LONG_WRAP);
  cd_actions = box(body, SW - 12, LV_SIZE_CONTENT, NONE);
  flex(cd_actions, LV_FLEX_FLOW_ROW_WRAP, 5, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  cd_result = label(body, &ms_font_11, C_TEXT, "");
  lv_obj_set_width(cd_result, SW - 12);
  lv_label_set_long_mode(cd_result, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_bg_color(cd_result, C(C_SURF), 0);
  lv_obj_set_style_bg_opa(cd_result, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(cd_result, 8, 0);
  lv_obj_set_style_pad_all(cd_result, 8, 0);
  cd_console = cd_result;
}

static void add_action(int id, const char* txt, bool primary = false) {
  int cols = portrait() ? 2 : 3;
  int w = (SW - 12 - (cols - 1) * 5) / cols;
  lv_obj_t* b = button(cd_actions, w, 36, primary ? C_ACCENT : C_SURF_HI, primary ? C_ON_ACCENT : C_TEXT, txt, action_cb, (void*)(intptr_t)id);
  (void)b;
}

static void fmt_duration(char* out, size_t n, uint32_t s) {
  if (s < 3600) snprintf(out, n, "%um", (unsigned)(s / 60));
  else if (s < 86400) snprintf(out, n, "%uh %um", (unsigned)(s / 3600), (unsigned)(s % 3600 / 60));
  else snprintf(out, n, "%ud %uh", (unsigned)(s / 86400), (unsigned)(s % 86400 / 3600));
}

static void render_result(const ContactInfo* c) {
  char buf[900]; buf[0] = 0;
  const MSCmd::Reply& r = MSCmd::last();
  bool mine = memcmp(r.prefix, cd_pub, 6) == 0;
  switch (cd_view) {
    case 1:
      if (r.kind == MSCmd::RK_STATUS && mine) {
        const MSCmd::RepeaterStatus& s = r.status;
        char up[24]; fmt_duration(up, sizeof(up), s.up_s);
        snprintf(buf, sizeof(buf), "Status\nBattery %.2f V · up %s · queue %u\nNoise floor %d dBm · last RSSI %d · last SNR %.1f dB\n"
                 "Received %lu (flood %lu, direct %lu) · sent %lu (flood %lu, direct %lu)\nAirtime TX %lus, RX %lus · duplicates %u/%u · errors %u",
                 s.batt_mv / 1000.0f, up, s.queue, s.noise_floor, s.last_rssi, s.last_snr4 / 4.0f,
                 (unsigned long)s.recv, (unsigned long)s.recv_flood, (unsigned long)s.recv_direct, (unsigned long)s.sent, (unsigned long)s.sent_flood, (unsigned long)s.sent_direct,
                 (unsigned long)s.air_tx_s, (unsigned long)s.air_rx_s, s.dup_direct, s.dup_flood, s.errors);
      } else snprintf(buf, sizeof(buf), "Status: %s", MSCmd::lastNote());
      break;
    case 2:
      if (r.kind == MSCmd::RK_TELEMETRY && mine) {
        int o = snprintf(buf, sizeof(buf), "Telemetry");
        LPPReader rd(r.lpp, r.lpp_len);
        uint8_t ch, type;
        while (rd.readHeader(ch, type) && o < (int)sizeof(buf) - 60) {
          float v = 0;
          if (type == LPP_VOLTAGE) { rd.readVoltage(v); o += snprintf(buf + o, sizeof(buf) - o, "\n[%u] voltage %.2f V", ch, v); }
          else if (type == LPP_TEMPERATURE) { rd.readTemperature(v); o += snprintf(buf + o, sizeof(buf) - o, "\n[%u] temperature %.1f C", ch, v); }
          else if (type == LPP_RELATIVE_HUMIDITY) { rd.readRelativeHumidity(v); o += snprintf(buf + o, sizeof(buf) - o, "\n[%u] humidity %.0f %%", ch, v); }
          else if (type == LPP_BAROMETRIC_PRESSURE) { rd.readPressure(v); o += snprintf(buf + o, sizeof(buf) - o, "\n[%u] pressure %.1f hPa", ch, v); }
          else if (type == LPP_GPS) { float la, lo, al; rd.readGPS(la, lo, al); o += snprintf(buf + o, sizeof(buf) - o, "\n[%u] position %.5f, %.5f", ch, la, lo); }
          else { rd.skipData(type); o += snprintf(buf + o, sizeof(buf) - o, "\n[%u] type %u", ch, type); }
        }
      } else snprintf(buf, sizeof(buf), "Telemetry: %s", MSCmd::lastNote());
      break;
    case 3:
      if (r.kind == MSCmd::RK_NEIGHBOURS && mine) {
        int o = snprintf(buf, sizeof(buf), "Neighbours: %d (strongest first)", r.nb_total);
        for (int i = 0; i < r.nb_count && o < (int)sizeof(buf) - 70; i++) {
          const MSCmd::Neighbour& nb = r.nb[i];
          ContactInfo* k = the_mesh.lookupContactByPubKey(nb.prefix, 4);
          char ago[16]; fmt_duration(ago, sizeof(ago), nb.heard_ago_s);
          o += snprintf(buf + o, sizeof(buf) - o, "\n%+.1f dB  %s  (%02X%02X, %s ago)", nb.snr4 / 4.0f, k ? k->name : "?", nb.prefix[0], nb.prefix[1], ago);
        }
      } else snprintf(buf, sizeof(buf), "Neighbours: %s", MSCmd::lastNote());
      break;
    case 4: {
      const UITask::TraceResult& tr = T->lastTrace();
      if (tr.at_ms && tr.len) {
        int o = snprintf(buf, sizeof(buf), "Trace (%d hops out and back)\nYou", tr.len);
        for (int i = 0; i < tr.len && o < (int)sizeof(buf) - 50; i++) {
          ContactInfo* k = nullptr;
          for (int j = 0; j < 1 && !k; j++) { ContactsIterator it = the_mesh.startContactsIterator(); ContactInfo x; while (it.hasNext(&the_mesh, x)) if (x.id.pub_key[0] == tr.hashes[i] && x.type == ADV_TYPE_REPEATER) { k = the_mesh.lookupContactByPubKey(x.id.pub_key, 32); break; } }
          o += snprintf(buf + o, sizeof(buf) - o, "\n  %+.1f dB  ->  %02X %s", tr.snrs[i] / 4.0f, tr.hashes[i], k ? k->name : "");
        }
        snprintf(buf + o, sizeof(buf) - o, "\n  %+.1f dB  ->  You", tr.snrs[tr.len] / 4.0f);
      } else snprintf(buf, sizeof(buf), "Trace sent, waiting for it to come back...");
      break;
    }
    case 5: {
      int o = snprintf(buf, sizeof(buf), "Commands (newest last)");
      int from = T->messageCount() - 1, count = 0;
      for (int i = from; i >= 0 && count < 8; i--) { const MSMessage* m = T->message(i); if ((m->kind == MK_CLI_IN || m->kind == MK_CLI_OUT) && memcmp(m->key, cd_pub, 6) == 0) count++; from = i; }
      for (int i = from; i < T->messageCount() && o < (int)sizeof(buf) - 180; i++) {
        const MSMessage* m = T->message(i);
        if ((m->kind != MK_CLI_IN && m->kind != MK_CLI_OUT) || memcmp(m->key, cd_pub, 6) != 0) continue;
        o += snprintf(buf + o, sizeof(buf) - o, "\n%s %s", m->kind == MK_CLI_OUT ? ">" : " ", m->text);
      }
      if (count == 0) snprintf(buf + o, sizeof(buf) - o, "\nLog in as admin first, then send a command.");
      break;
    }
    default: {
      if (r.kind == MSCmd::RK_LOGIN_OK && mine) snprintf(buf, sizeof(buf), "%s", MSCmd::lastNote());
      else if (r.kind == MSCmd::RK_LOGIN_FAIL && mine) snprintf(buf, sizeof(buf), "%s", MSCmd::lastNote());
      else if (r.kind == MSCmd::RK_SENT) snprintf(buf, sizeof(buf), "%s", MSCmd::lastNote());
      break;
    }
  }
  lv_label_set_text(cd_result, buf);
  if (buf[0]) lv_obj_remove_flag(cd_result, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(cd_result, LV_OBJ_FLAG_HIDDEN);
  (void)c;
}

void refresh_contact() {
  ContactInfo* c = cd_contact();
  if (!c) { lv_label_set_text(cd_title, "Contact removed"); lv_label_set_text(cd_sub, ""); return; }
  lv_label_set_text(cd_title, c->name);
  bool admin = false; bool li = MSCmd::loggedIn(cd_pub, &admin);
  char sub[64];
  snprintf(sub, sizeof(sub), "%s%s%s", type_name(c->type), c->isFav() ? " · favourite" : "", li ? (admin ? " · logged in (admin)" : " · logged in") : "");
  lv_label_set_text(cd_sub, sub);

  char info[400], age[12], path[120];
  fmt_age(age, sizeof(age), c->lastmod);
  if (c->out_path_len == 0xFF) snprintf(path, sizeof(path), "unknown (messages go by flood)");
  else if ((c->out_path_len & 63) == 0) snprintf(path, sizeof(path), "direct, no repeaters");
  else {
    int o = snprintf(path, sizeof(path), "%d hop%s:", c->out_path_len & 63, (c->out_path_len & 63) == 1 ? "" : "s");
    for (int i = 0; i < (c->out_path_len & 63) && o < (int)sizeof(path) - 4; i++) o += snprintf(path + o, sizeof(path) - o, " %02X", c->out_path[i]);
  }
  char pos[80] = "no position shared";
  if (c->gps_lat || c->gps_lon) {
    double mylat, mylon;
    if (my_position(mylat, mylon)) snprintf(pos, sizeof(pos), "%.5f, %.5f (%.1f km away)", c->gps_lat / 1e6, c->gps_lon / 1e6, km_between(mylat, mylon, c->gps_lat / 1e6, c->gps_lon / 1e6));
    else snprintf(pos, sizeof(pos), "%.5f, %.5f", c->gps_lat / 1e6, c->gps_lon / 1e6);
  }
  snprintf(info, sizeof(info), "Key %02X%02X%02X%02X%02X%02X...\nLast heard %s ago\nPath %s\nPosition %s",
           c->id.pub_key[0], c->id.pub_key[1], c->id.pub_key[2], c->id.pub_key[3], c->id.pub_key[4], c->id.pub_key[5], age, path, pos);
  lv_label_set_text(cd_info, info);

  lv_obj_clean(cd_actions);
  bool rpt = c->type == ADV_TYPE_REPEATER, room = c->type == ADV_TYPE_ROOM, chat = c->type == ADV_TYPE_CHAT;
  if (chat || room) add_action(0, LV_SYMBOL_ENVELOPE " Message", true);
  if (rpt || room) add_action(1, li ? LV_SYMBOL_REFRESH " Log in again" : LV_SYMBOL_KEYBOARD " Log in", !li && rpt);
  if (rpt) add_action(11, LV_SYMBOL_LOOP " Ping", li);
  if (rpt || room) add_action(2, LV_SYMBOL_LIST " Status");
  add_action(3, LV_SYMBOL_CHARGE " Telemetry");
  if (rpt) add_action(4, LV_SYMBOL_SHUFFLE " Neighbours");
  if (c->out_path_len != 0xFF) add_action(5, LV_SYMBOL_GPS " Trace");
  if (rpt || room) add_action(6, LV_SYMBOL_KEYBOARD " Command");
  add_action(7, LV_SYMBOL_REFRESH " Reset path");
  add_action(8, LV_SYMBOL_UPLOAD " Share");
  add_action(9, c->isFav() ? LV_SYMBOL_CLOSE " Unfavourite" : LV_SYMBOL_OK " Favourite");
  add_action(10, LV_SYMBOL_TRASH " Remove");
  render_result(c);
  cd_seen_seq = MSCmd::seq();
}

// ------------------------------------------------------------------ discovery
static lv_obj_t *dv_list, *dv_status;
static void dv_back(lv_event_t* e) { (void)e; showPage(discover_back); }
static void dv_again(lv_event_t* e) { (void)e; T->startDiscovery(); refresh_discover(); }
static uint32_t dv_started = 0;

void build_discover() {
  lv_obj_t* p = pages[P_DISCOVER] = make_page(true);
  lv_obj_t* h = header(p, "Discover nearby", dv_back, nullptr, nullptr, &dv_status);
  lv_obj_t* b = button(h, 76, 28, C_ACCENT, C_ON_ACCENT, LV_SYMBOL_LOOP " Again", dv_again, nullptr);
  lv_obj_align(b, LV_ALIGN_RIGHT_MID, -4, 0);
  lv_obj_set_width(lv_obj_get_child(h, 1), SW - 130);
  dv_list = scroll_list(p, SW, FH() - 34);
  lv_obj_set_pos(dv_list, 0, 34);
}

void refresh_discover() {
  UITask::Discovered d[24];
  int n = T->discovered(d, 24);
  lv_label_set_text_fmt(dv_status, "%d answered · nodes in direct range", n);
  lv_obj_clean(dv_list);
  for (int i = 0; i < n; i++) {
    ContactInfo* c = the_mesh.lookupContactByPubKey(d[i].prefix, 8);
    char title[40], sub[64];
    if (c) snprintf(title, sizeof(title), "%s", c->name);
    else snprintf(title, sizeof(title), "%02X%02X%02X%02X (not in contacts)", d[i].prefix[0], d[i].prefix[1], d[i].prefix[2], d[i].prefix[3]);
    snprintf(sub, sizeof(sub), "%s · heard us %+.1f dB · we heard it %+.1f dB", type_name(d[i].type), d[i].snr_out4 / 4.0f, d[i].snr_in4 / 4.0f);
    lv_obj_t* r = list_row(dv_list, d[i].type == ADV_TYPE_REPEATER ? "RPT" : "?", C_SURF_HI, C_BEACON, title, sub, nullptr);
    if (c) lv_obj_add_event_cb(r, [](lv_event_t* e) { open_contact((const uint8_t*)lv_event_get_user_data(e)); }, LV_EVENT_CLICKED, c->id.pub_key);
  }
  if (n == 0) {
    lv_obj_t* l = label(dv_list, &ms_font_13, C_MUTED, "Asking nodes in direct range to answer (no hops). Answers arrive within a few seconds.");
    lv_obj_set_width(l, SW - 20); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP); lv_obj_set_style_pad_all(l, 10, 0);
  }
  (void)dv_started;
}

}  // namespace MSUI
