// Chat extras: contact cards (share a contact into a conversation, show received cards with an Add button), repeater
// ping (status request shown as a line in the repeater's thread) and the serial console commands that test them.
//
// Contact card format. The official MeshCore apps share a contact as a link (MeshCore docs/qr_codes.md):
//   meshcore://contact/add?name=<url-encoded name>&public_key=<64 hex>&type=<1..4>
// and, in older builds, as "meshcore://" + the hex of the contact's signed advert packet (what CMD_EXPORT_CONTACT returns).
// A text message carries at most MAX_TEXT_LEN (160) bytes, and the hex of even the smallest advert is 196 characters,
// so the advert form can never be sent over the mesh. We therefore send the contact/add link (it fits, and the official
// apps and MeshSonar open it), built from the advert CMD_EXPORT_CONTACT returns (so name, type and key come from the
// contact's own signed advert). Both forms are recognised when received: contact/add is added with
// CMD_ADD_UPDATE_CONTACT, the advert form with CMD_IMPORT_CONTACT.
#include "MSUIPriv.h"
#include "MSCmd.h"
#ifdef MS_TDECK_UI
#include "MSKit.h"
#include "MSUIPeople.h"
#endif
#include <helpers/AdvertDataHelpers.h>
#include <esp_heap_caps.h>

namespace MSUI {

// ------------------------------------------------------------------ card text
struct Card { uint8_t pub[32]; uint8_t type; char name[32]; bool legacy; uint8_t advert[192]; int advert_len; };

static int hexval(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}
static bool hex_decode(const char* s, int n, uint8_t* out) {
  if (n % 2) return false;
  for (int i = 0; i < n / 2; i++) {
    int a = hexval(s[2 * i]), b = hexval(s[2 * i + 1]);
    if (a < 0 || b < 0) return false;
    out[i] = (uint8_t)(a << 4 | b);
  }
  return true;
}

static bool name_ok(const char* n) {
  if (!n[0] || strlen(n) > 31) return false;
  for (const uint8_t* p = (const uint8_t*)n; *p; p++) if (*p < 0x20 || *p == 0x7F) return false;
  return true;
}

// advert packet -> key, type, name
static bool parse_advert(const uint8_t* raw, int len, Card& c) {
  if (len < 2 || len > (int)sizeof(c.advert)) return false;
  mesh::Packet pk;
  if (!pk.readFrom(raw, (uint8_t)len)) return false;
  if (pk.getPayloadType() != PAYLOAD_TYPE_ADVERT || pk.payload_len < PUB_KEY_SIZE + 4 + SIGNATURE_SIZE) return false;
  memcpy(c.pub, pk.payload, 32);
  int off = PUB_KEY_SIZE + 4 + SIGNATURE_SIZE;
  AdvertDataParser ad(&pk.payload[off], pk.payload_len - off);
  if (!ad.isValid()) return false;
  c.type = ad.getType();
  strncpy(c.name, ad.hasName() ? ad.getName() : "", sizeof(c.name) - 1); c.name[sizeof(c.name) - 1] = 0;
  memcpy(c.advert, raw, len); c.advert_len = len;
  return true;
}

static bool parse_card(const char* text, Card& c) {
  memset(&c, 0, sizeof(c));
  while (*text == ' ') text++;
  if (strncmp(text, "meshcore://", 11) != 0) return false;
  const char* p = text + 11;
  int n = strlen(p);
  while (n > 0 && p[n - 1] == ' ') n--;
  if (strncmp(p, "contact/add?", 12) == 0) {
    bool have_key = false, have_name = false;
    c.type = ADV_TYPE_CHAT;
    const char* q = p + 12; const char* end = p + n;
    while (q < end) {
      const char* amp = (const char*)memchr(q, '&', end - q); if (!amp) amp = end;
      const char* eq = (const char*)memchr(q, '=', amp - q);
      if (eq) {
        int kl = eq - q; const char* v = eq + 1; int vl = amp - v;
        if (kl == 10 && strncmp(q, "public_key", 10) == 0) have_key = vl == 64 && hex_decode(v, 64, c.pub);
        else if (kl == 4 && strncmp(q, "type", 4) == 0) { int t = atoi(v); c.type = (t >= 1 && t <= 4) ? t : ADV_TYPE_CHAT; }
        else if (kl == 4 && strncmp(q, "name", 4) == 0) {
          int o = 0;
          for (int i = 0; i < vl && o < 40; i++) {
            char ch = v[i];
            if (ch == '+') ch = ' ';
            else if (ch == '%' && i + 2 < vl && hexval(v[i + 1]) >= 0 && hexval(v[i + 2]) >= 0) { ch = (char)(hexval(v[i + 1]) << 4 | hexval(v[i + 2])); i += 2; }
            if (o < 31) c.name[o] = ch;
            o++;
          }
          if (o > 31) return false;   // over 31 bytes: not a MeshCore name
          c.name[o] = 0;
          have_name = name_ok(c.name);
        }
      }
      q = amp + 1;
    }
    return have_key && have_name;
  }
  // legacy: hex of a signed advert packet, 98..171 bytes
  if (n < 196 || n > 342) return false;
  uint8_t raw[192];
  if (!hex_decode(p, n, raw)) return false;
  if (!parse_advert(raw, n / 2, c)) return false;
  c.legacy = true;
  return name_ok(c.name);
}

// contact/add link; the name is shortened (at a whole character) so the link fits in max_len
static void make_link(const uint8_t* pub, uint8_t type, const char* name, int max_len, char* out, size_t out_n) {
  char key[65]; for (int i = 0; i < 32; i++) sprintf(key + 2 * i, "%02x", pub[i]);
  char tail[96]; snprintf(tail, sizeof(tail), "&public_key=%s&type=%u", key, (unsigned)(type >= 1 && type <= 4 ? type : 1));
  const char* head = "meshcore://contact/add?name=";
  int budget = max_len - (int)strlen(head) - (int)strlen(tail);
  char enc[100]; int o = 0;
  const uint8_t* s = (const uint8_t*)name;
  while (*s) {
    int clen = (*s < 0x80) ? 1 : (*s >= 0xF0) ? 4 : (*s >= 0xE0) ? 3 : 2;   // one UTF-8 character
    char piece[16]; int pl = 0;
    for (int i = 0; i < clen && s[i]; i++) {
      uint8_t ch = s[i];
      if (isalnum(ch) || ch == '-' || ch == '_' || ch == '.' || ch == '~') piece[pl++] = ch;
      else if (ch == ' ') piece[pl++] = '+';
      else pl += snprintf(piece + pl, sizeof(piece) - pl, "%%%02X", ch);
    }
    if (o + pl > budget || o + pl >= (int)sizeof(enc) - 1) break;
    memcpy(enc + o, piece, pl); o += pl;
    s += clen;
  }
  while (o > 0 && enc[o - 1] == '+') o--;   // no trailing space after shortening
  if (o == 0) { enc[0] = 'x'; o = 1; }   // a name is required
  enc[o] = 0;
  snprintf(out, out_n, "%s%s%s", head, enc, tail);
}

// ------------------------------------------------------------------ card bubble
static uint32_t add_pending_at = 0; static uint8_t add_pending_pub[32]; static char add_pending_name[32]; static uint32_t add_pending_seq = 0;

static void card_btn_cb(lv_event_t* e) {
  uint32_t id = T->idNow((uint32_t)(uintptr_t) lv_event_get_user_data(e));
  for (int i = T->messageCount() - 1; i >= 0; i--) {
    const MSMessage* m = T->message(i);
    if (m->id != id) continue;
    Card c;
    if (!parse_card(m->text, c)) return;
    ContactInfo* have = the_mesh.lookupContactByPubKey(c.pub, 32);
    if (have) { open_contact(c.pub); return; }
    if (c.legacy) MSCmd::importContact(c.advert, c.advert_len);
    else MSCmd::addContactByKey(c.pub, c.type, c.name);
    memcpy(add_pending_pub, c.pub, 32); strncpy(add_pending_name, c.name, sizeof(add_pending_name) - 1);
    add_pending_at = millis(); add_pending_seq = MSCmd::ackSeq();
    toast("Contact card", "Adding the contact...", -1);
    return;
  }
}

#ifdef MS_TDECK_UI
void contact_link(const uint8_t* pub, uint8_t type, const char* name, char* out, size_t n) { make_link(pub, type, name, MAX_TEXT_LEN, out, n); }
bool contact_link_add(const char* link) {
  Card c; if (!parse_card(link, c)) return false;
  if (is_contact(c.pub)) { open_contact(c.pub); return true; }
  if (!memcmp(c.pub, the_mesh.self_id.pub_key, 32)) { toast("Contact link", "That is this radio", -1); return true; }
  if (!c.legacy) { Who w; memset(&w, 0, sizeof(w)); memcpy(w.key, c.pub, 32); strlcpy(w.name, c.name, 32); w.type = c.type; who_add(w, false); return true; }
  MSCmd::importContact(c.advert, c.advert_len);
  memcpy(add_pending_pub, c.pub, 32); strlcpy(add_pending_name, c.name, sizeof(add_pending_name)); add_pending_at = millis(); add_pending_seq = MSCmd::ackSeq();
  return true;
}
#endif
bool card_render(lv_obj_t* b, const MSMessage* m, bool mine, int bw) {
  Card c;
  if (!parse_card(m->text, c)) return false;
  label(b, &ms_font_11, mine ? C_ON_ACCENT_CT : C_AREA_NODES, mine ? LV_SYMBOL_UPLOAD " You shared a contact" : LV_SYMBOL_DOWNLOAD " Contact card");
  lv_obj_t* nm = label(b, &ms_font_15b, C_TEXT, c.name);
  lv_obj_set_size(nm, bw - 18, lv_font_get_line_height(&ms_font_15b)); lv_label_set_long_mode(nm, LV_LABEL_LONG_DOT);
  char sub[48], k[13]; hex6(c.pub, k);
  snprintf(sub, sizeof(sub), "%s · %s", type_name(c.type), k);
  label(b, &ms_font_11, C_MUTED, sub);
  if (!mine) {
    bool have = the_mesh.lookupContactByPubKey(c.pub, 32) != nullptr;
    bool self = memcmp(c.pub, the_mesh.self_id.pub_key, 32) == 0;
    if (!self) {
      lv_obj_t* btn = button(b, bw - 16 < 150 ? bw - 16 : 150, KEYSZ(32, 24), have ? C_SURF_HST : C_ACCENT, have ? C_TEXT : C_ON_ACCENT,
                             have ? LV_SYMBOL_RIGHT " Open contact" : LV_SYMBOL_PLUS " Add contact", card_btn_cb, (void*)(uintptr_t)m->id);
      (void)btn;
    }
  }
  return true;
}

// ------------------------------------------------------------------ share picker
struct Share { bool active; bool self; uint8_t pub[32]; uint32_t seq0, t0; int kind; uint8_t key[6]; };
static Share sh = {};
static lv_obj_t* pk_ov = nullptr;
static uint8_t (*pk_keys)[32] = nullptr; static int pk_n = 0;
static int pk_kind = 0; static uint8_t pk_key[6];

static void pk_close() { if (pk_ov) { lv_obj_delete(pk_ov); pk_ov = nullptr; } }
void share_picker_close() { pk_close(); }   // the screens are being rebuilt (rotation)
static void pk_back_cb(lv_event_t* e) { (void)e; pk_close(); }

static void start_share(const uint8_t* pub32) {
  sh.active = true; sh.self = pub32 == nullptr;
  if (pub32) memcpy(sh.pub, pub32, 32);
  sh.kind = pk_kind; memcpy(sh.key, pk_key, 6);
  sh.seq0 = MSCmd::exportSeq(); sh.t0 = millis();
  MSCmd::exportContact(pub32);
  toast("Contact card", "Preparing the card...", -1);
}

static void pk_row_cb(lv_event_t* e) {
  int i = (int)(intptr_t) lv_event_get_user_data(e);
  person_sure();
  pk_close();
  if (i < 0) start_share(nullptr);
  else if (i < pk_n) start_share(pk_keys[i]);
}

void share_card_picker(int kind, const uint8_t* key) {
  pk_kind = kind; memcpy(pk_key, key, 6);
  pk_close();
  if (!pk_keys) pk_keys = (uint8_t (*)[32]) heap_caps_calloc(120, 32, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  pk_ov = box(lv_layer_top(), DW, SH, C_BG);
  lv_obj_add_flag(pk_ov, LV_OBJ_FLAG_CLICKABLE);   // swallow taps meant for the page under it
  lv_obj_t* h = header(pk_ov, "Share a contact", pk_back_cb, nullptr, nullptr, nullptr);
  lv_label_set_text(lv_obj_get_child(lv_obj_get_child(h, 1), 1), "Sends a contact card into this chat");
  lv_obj_set_width(h, DW);
  lv_obj_t* list = scroll_list(pk_ov, DW, SH - 34);
  lv_obj_set_pos(list, 0, 34);
  char k[13]; hex6(the_mesh.self_id.pub_key, k);
  lv_obj_t* me = list_row(list, "ME", C_ACCENT_CT, C_ON_ACCENT_CT, "My own card", T->prefs()->node_name, nullptr);
  lv_obj_set_width(me, DW);
  lv_obj_add_event_cb(me, pk_row_cb, LV_EVENT_CLICKED, (void*)(intptr_t)-1);
  pk_n = 0;
  ContactsIterator it = the_mesh.startContactsIterator();
  ContactInfo c;
  ContactInfo* tmp = (ContactInfo*) heap_caps_calloc(120, sizeof(ContactInfo), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);   // freed below
  while (pk_keys && tmp && pk_n < 120 && it.hasNext(&the_mesh, c)) tmp[pk_n++] = c;
  for (int i = 1; i < pk_n; i++)   // favourites first, then by name
    for (int j = i; j > 0; j--) {
      ContactInfo& a = tmp[j - 1]; ContactInfo& b = tmp[j];
      bool swap = (b.isFav() && !a.isFav()) || (b.isFav() == a.isFav() && strcasecmp(b.name, a.name) < 0);
      if (!swap) break;
      ContactInfo t = a; a = b; b = t;
    }
  for (int i = 0; i < pk_n; i++) {
    memcpy(pk_keys[i], tmp[i].id.pub_key, 32);
    char tg[4], sub[48];
    const char* tag = tmp[i].type == ADV_TYPE_REPEATER ? "RPT" : tmp[i].type == ADV_TYPE_ROOM ? "RM" : tmp[i].type == ADV_TYPE_SENSOR ? "SN" : "";
    if (!*tag) { name_tag(tg, tmp[i].name); tag = tg; }
    hex6(tmp[i].id.pub_key, k);
    snprintf(sub, sizeof(sub), "%s%s · %s", tmp[i].isFav() ? LV_SYMBOL_OK " " : "", type_name(tmp[i].type), k);
    lv_obj_t* r = list_row(list, tag, C_SURF_HI, C_TEXT, tmp[i].name, sub, nullptr);
    lv_obj_set_width(r, DW);
    lv_obj_add_event_cb(r, pk_row_cb, LV_EVENT_CLICKED, (void*)(intptr_t)i);
  }
  if (tmp) heap_caps_free(tmp);
  corner_reach(pk_ov, lv_obj_get_child(h, 0));
}

// builds the card text for the pending share (from the exported advert, or from the contact list if the export failed)
static bool share_text(char* out, size_t n) {
  int max_len = MAX_TEXT_LEN;
  if (sh.kind == 1) max_len -= strlen(T->prefs()->node_name) + 2;   // channel text goes out as "<name>: <text>"
  int len = 0;
  const uint8_t* blob = MSCmd::exportBlob(&len);
  Card c;
  if (blob && parse_advert(blob, len, c) && name_ok(c.name)) {
    make_link(c.pub, c.type, c.name, max_len, out, n);
    return true;
  }
  if (sh.self) { make_link(the_mesh.self_id.pub_key, ADV_TYPE_CHAT, T->prefs()->node_name, max_len, out, n); return true; }
  ContactInfo* ci = the_mesh.lookupContactByPubKey(sh.pub, 32);
  if (!ci) return false;
  make_link(ci->id.pub_key, ci->type, ci->name, max_len, out, n);
  return true;
}

static void share_finish() {
  sh.active = false;
  char link[200];
  if (!share_text(link, sizeof(link))) { toast("Contact card", "That contact is gone from the list", -1); return; }
  bool ok = sh.kind == 0 ? T->sendDM(sh.key, link) : T->sendChannel(sh.key[0], link);
  toast("Contact card", ok ? "Card sent" : "Could not send the card", -1);
  list_dirty = true;
}

// ------------------------------------------------------------------ repeater ping
// Stage 0: guest login (only when not logged in). Stage 1: status request. Both go through MSCmd's request queue and
// are matched by request id, so an answer to another screen's (or the phone app's) request is never taken for ours.
// A status that times out while we thought we were logged in usually means the repeater restarted and forgot us
// (guests are not saved there): MSCmd then marks the login unknown and the ping logs in again once.
struct Ping { bool active; uint8_t pub[32]; int stage; uint32_t t0, sent_ms; uint32_t req; bool relogged; char name[32]; };
static Ping pg = {};

bool ping_active(const uint8_t* prefix6) { return pg.active && memcmp(pg.pub, prefix6, 6) == 0; }

static void ping_note(const char* text) {
  T->addNote(pg.pub, pg.name, text);
  pg.active = false;
  list_dirty = true;
}

static void ping_send_status() {
  pg.stage = 1; pg.sent_ms = millis();
  pg.req = MSCmd::status(pg.pub);
  if (!pg.req) ping_note("Ping: the radio is busy, try again");
}
static void ping_send_login() {
  pg.stage = 0; pg.sent_ms = millis();
  pg.req = MSCmd::login(pg.pub, "");   // status needs a login: try as guest
  if (!pg.req) ping_note("Ping: the radio is busy, try again");
}

void ping_repeater(const uint8_t* pub32) {
  ContactInfo* c = the_mesh.lookupContactByPubKey(pub32, 32);
  if (!c) return;
  if (pg.active) { toast("Ping", "A ping is already running", -1); return; }
  memset(&pg, 0, sizeof(pg));
  pg.active = true; memcpy(pg.pub, pub32, 32); strncpy(pg.name, c->name, sizeof(pg.name) - 1);
  pg.t0 = millis();
  if (MSCmd::loggedIn(pub32)) ping_send_status();
  else ping_send_login();
  list_dirty = true;
}

static void fmt_up(char* out, size_t n, uint32_t s) {
  if (s < 3600) snprintf(out, n, "%um", (unsigned)(s / 60));
  else if (s < 86400) snprintf(out, n, "%uh %um", (unsigned)(s / 3600), (unsigned)(s % 3600 / 60));
  else snprintf(out, n, "%ud %uh", (unsigned)(s / 86400), (unsigned)(s % 86400 / 3600));
}

static void ping_poll(uint32_t now) {
  if (!pg.active) return;
  char t[164];
  if (pg.stage == 0) {
    const MSCmd::Reply* r = MSCmd::result(MSCmd::RQ_LOGIN);
    if (!r || r->req_id != pg.req) { if (now - pg.sent_ms > 90000) ping_note("Ping: the radio never sent the login"); return; }   // still queued
    switch (r->state) {
      case MSCmd::ST_DONE: ping_send_status(); return;
      case MSCmd::ST_REFUSED: ping_note("Ping: guest login refused. Log in from the contact page, then ping again."); return;
      case MSCmd::ST_TIMEOUT: ping_note("Ping: no answer to the login (out of range?)"); return;
      case MSCmd::ST_ERROR: snprintf(t, sizeof(t), "Ping: login not sent: %s", MSCmd::errText(r->err)); ping_note(t); return;
      default: return;
    }
  }
  const MSCmd::Reply* s = MSCmd::result(MSCmd::RQ_STATUS);
  if (!s || s->req_id != pg.req) { if (now - pg.sent_ms > 90000) ping_note("Ping: the radio never sent the status request"); return; }
  if (s->state == MSCmd::ST_DONE) {
    const MSCmd::RepeaterStatus& st = s->status;
    ContactInfo* c = the_mesh.lookupContactByPubKey(pg.pub, 32);
    char hops[24];
    if (!c || c->out_path_len == 0xFF) snprintf(hops, sizeof(hops), "flood");
    else snprintf(hops, sizeof(hops), "%d hop%s", c->out_path_len & 63, (c->out_path_len & 63) == 1 ? "" : "s");
    char up[20]; fmt_up(up, sizeof(up), st.up_s);
    snprintf(t, sizeof(t), "Ping: heard us at %.1f dB, %d dBm · battery %.2f V · up %s · %s · %.1f s",
             st.last_snr4 / 4.0f, st.last_rssi, st.batt_mv / 1000.0f, up, hops, (now - s->sent_ms) / 1000.0f);
    ping_note(t);
  } else if (s->state == MSCmd::ST_TIMEOUT) {
    if (!pg.relogged) { pg.relogged = true; ping_send_login(); return; }   // it may have restarted: log in again once
    ping_note("Ping: no answer to the status request (out of range?)");
  } else if (s->state == MSCmd::ST_ERROR) {
    snprintf(t, sizeof(t), "Ping: status not sent: %s", MSCmd::errText(s->err)); ping_note(t);
  }
}

// ------------------------------------------------------------------ loop
void thread_read_loop();   // MSUIChat.cpp
void chat_loop() {
  thread_read_loop();
  uint32_t now = millis();
#ifdef MS_TDECK_UI
  people_loop(now);
#endif
  chat_console_poll();
  if (sh.active && (MSCmd::exportSeq() != sh.seq0 || now - sh.t0 > 4000)) share_finish();
  ping_poll(now);
  if (add_pending_at) {
    bool have = the_mesh.lookupContactByPubKey(add_pending_pub, 32) != nullptr;
    if (have) { add_pending_at = 0; char t[64]; snprintf(t, sizeof(t), "%s added to contacts", add_pending_name); toast("Contact card", t, -1); list_dirty = true; }
    else if (MSCmd::ackSeq() != add_pending_seq && !MSCmd::ackOk()) { add_pending_at = 0; toast("Contact card", MSCmd::ackErr() == 3 ? "Contacts are full" : "Could not add the contact", -1); }
    else if (now - add_pending_at > 5000) { add_pending_at = 0; toast("Contact card", "No answer from the contact list", -1); }
  }
}

// ------------------------------------------------------------------ console
static ContactInfo* find_contact(const char* name) {
  if (!name || !*name) return nullptr;
  ContactsIterator it = the_mesh.startContactsIterator();
  ContactInfo c;
  while (it.hasNext(&the_mesh, c)) if (strncasecmp(c.name, name, strlen(name)) == 0) return the_mesh.lookupContactByPubKey(c.id.pub_key, 32);
  return nullptr;
}

static uint32_t con_exp_seq = 0; static bool con_exp_wait = false; static uint32_t con_exp_t0 = 0;
void chat_console_poll() {
  if (!con_exp_wait) return;
  if (MSCmd::exportSeq() == con_exp_seq && millis() - con_exp_t0 < 3000) return;
  con_exp_wait = false;
  int len = 0; const uint8_t* b = MSCmd::exportBlob(&len);
  if (!b || MSCmd::exportSeq() == con_exp_seq) { Serial.println("CARD export failed (no stored advert for this contact)"); return; }
  Serial.print("CARD advert meshcore://");
  for (int i = 0; i < len; i++) Serial.printf("%02x", b[i]);
  Serial.printf("\nCARD advert %d bytes\n", len);
  Card c;
  if (parse_advert(b, len, c)) {
    char link[200]; make_link(c.pub, c.type, c.name, MAX_TEXT_LEN, link, sizeof(link));
    Serial.printf("CARD link (%d chars) %s\n", (int)strlen(link), link);
  }
}

bool chat_console(const char* cmd, const char* arg) {
  if (strcmp(cmd, "card") == 0) {   // card self | card <name>: export and print both forms
    const uint8_t* pub = nullptr;
    if (arg && *arg && strcmp(arg, "self") != 0) {
      ContactInfo* c = find_contact(arg);
      if (!c) { Serial.println("ERR no contact with that name"); return true; }
      pub = c->id.pub_key;
    }
    con_exp_seq = MSCmd::exportSeq(); con_exp_wait = true; con_exp_t0 = millis();
    MSCmd::exportContact(pub);
    Serial.println("OK exporting");
    return true;
  }
  if (strcmp(cmd, "cardparse") == 0 && arg) {   // cardparse <meshcore://...>: what a received card would show
    Card c;
    if (!parse_card(arg, c)) { Serial.println("CARD not a contact card"); return true; }
    char k[13]; hex6(c.pub, k);
    Serial.printf("CARD %s name=\"%s\" type=%u (%s) key=%s... in_contacts=%d\n", c.legacy ? "advert" : "link", c.name, c.type, type_name(c.type), k,
                  the_mesh.lookupContactByPubKey(c.pub, 32) != nullptr);
    return true;
  }
  if (strcmp(cmd, "cardimport") == 0 && arg) {   // cardimport <meshcore://...>: add it as the Add button does
    Card c;
    if (!parse_card(arg, c)) { Serial.println("ERR not a contact card"); return true; }
    if (c.legacy) MSCmd::importContact(c.advert, c.advert_len); else MSCmd::addContactByKey(c.pub, c.type, c.name);
    Serial.printf("OK adding \"%s\" by %s\n", c.name, c.legacy ? "CMD_IMPORT_CONTACT" : "CMD_ADD_UPDATE_CONTACT");
    return true;
  }
  if (strcmp(cmd, "sharecard") == 0 && arg) {   // sharecard <to name> [<card name>|self]: send a card in a DM
    char to[32]; const char* rest = strchr(arg, ' ');
    int tl = rest ? rest - arg : strlen(arg); if (tl > 31) tl = 31;
    memcpy(to, arg, tl); to[tl] = 0;
    ContactInfo* dst = find_contact(to);
    if (!dst) { Serial.println("ERR no contact with that name"); return true; }
    memcpy(pk_key, dst->id.pub_key, 6); pk_kind = 0;
    while (rest && *rest == ' ') rest++;
    if (!rest || !*rest || strcmp(rest, "self") == 0) start_share(nullptr);
    else { ContactInfo* c = find_contact(rest); if (!c) { Serial.println("ERR no card contact with that name"); return true; } start_share(c->id.pub_key); }
    Serial.println("OK sharing");
    return true;
  }
  if (strcmp(cmd, "ping") == 0 && arg) {   // ping <repeater name>
    ContactInfo* c = find_contact(arg);
    if (!c) { Serial.println("ERR no contact with that name"); return true; }
    ping_repeater(c->id.pub_key);
    open_cmdline(c->id.pub_key);
    Serial.printf("OK ping %s (%s)\n", c->name, MSCmd::loggedIn(c->id.pub_key) ? "logged in" : "guest login first");
    return true;
  }
  if (strcmp(cmd, "rcmd") == 0 && arg) {   // rcmd <repeater name> <command>: CLI command, the answer shows in its command line
    const char* sp = strchr(arg, ' ');
    if (!sp) { Serial.println("ERR rcmd <name> <command>"); return true; }
    char nm[32]; int l = sp - arg; if (l > 31) l = 31; memcpy(nm, arg, l); nm[l] = 0;
    ContactInfo* c = find_contact(nm);
    if (!c) { Serial.println("ERR no contact with that name"); return true; }
    Serial.println(T->sendCLI(c->id.pub_key, sp + 1) ? "OK sent" : "ERR send failed");
    return true;
  }
  if (strcmp(cmd, "fakein") == 0 && arg) {   // fakein <contact name> <text>: store a received DM (local only, nothing sent)
    const char* sp = strchr(arg, ' ');
    if (!sp) { Serial.println("ERR fakein <name> <text>"); return true; }
    char nm[32]; int l = sp - arg; if (l > 31) l = 31; memcpy(nm, arg, l); nm[l] = 0;
    ContactInfo* c = find_contact(nm);
    if (!c) { Serial.println("ERR no contact with that name"); return true; }
    T->onMessageRecv(nullptr, *c, 0, rtc_clock.getCurrentTime(), sp + 1);
    Serial.println("OK stored as received");
    return true;
  }
  if (strcmp(cmd, "convs") == 0) {   // conversation list with the filter flags
    MSConv* cv = (MSConv*) heap_caps_calloc(40, sizeof(MSConv), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!cv) { Serial.println("ERR out of memory"); return true; }
    int n = T->conversations(cv, 40, false);
    for (int i = 0; i < n; i++)
      Serial.printf("CONV %d kind=%u name=\"%s\" unread=%d last_mine=%d awaiting_reply=%d last=\"%.40s\"\n", i, cv[i].kind, cv[i].name, cv[i].unread, cv[i].last_mine, cv[i].awaiting_reply, cv[i].last);
    Serial.printf("CONV %d total\n", n);
    heap_caps_free(cv);
    return true;
  }
  return false;
}

}  // namespace MSUI
