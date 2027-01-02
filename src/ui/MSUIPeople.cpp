// MeshSonar Firmware (GPL-3.0). T-Deck: nicknames, notes, blocks and the heard list (MSPeople.h) on the radio: files, who is behind a
// name, adding and removing contacts, and the page for the block list, clean-up and who gets added.
#include "MSKit.h"
#include "MSUIPeople.h"
#include "MSCmd.h"
#include "MSNetStats.h"
#include "MSWifi.h"
#include "MSFsWriter.h"
#include <helpers/AdvertDataHelpers.h>
#include <SPIFFS.h>
#include <esp_heap_caps.h>

namespace MSUI {
using namespace MSPeople;
static const char *PF = "/people.bin", *HF = "/heard.bin";
static Store ppl; static HeardList hrd; static bool up = false;
static uint32_t p_due = 0, h_due = 0;
static void* ps(size_t n) { return heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
static uint32_t now_s() { return rtc_clock.getCurrentTime(); }

// ------------------------------------------------------------------ files
template <class L> static void load(L& l, const char* path) {
  char tmp[32]; snprintf(tmp, sizeof(tmp), "%s.tmp", path);
  for (const char* f : { path, (const char*)tmp }) {   // a power cut between removing the old and renaming the new leaves only the .tmp
    if (!SPIFFS.exists(f)) continue;
    File fl = SPIFFS.open(f, FILE_READ); if (!fl) continue;
    size_t n = fl.size(); uint8_t* b = n && n < 200000 ? (uint8_t*)heap_caps_malloc(n, MALLOC_CAP_SPIRAM) : nullptr;
    bool ok = b && fl.read(b, n) == n; fl.close();
    if (ok) ok = l.decode(b, n);
    if (b) heap_caps_free(b);
    if (ok) return;
  }
}
template <class L> static bool save(L& l, const char* path) {
  size_t n = l.encode(nullptr, 0); uint8_t* b = (uint8_t*)heap_caps_malloc(n, MALLOC_CAP_SPIRAM); if (!b) return false;
  bool ok = l.encode(b, n) == n && MSFs::replace(path, b, n);   // written to .tmp, then renamed, off the main loop
  heap_caps_free(b); if (ok) l.dirty = false;
  return ok;
}
static void ensure() {
  if (up) return; up = true;
  const bool sm = heap_caps_get_total_size(MALLOC_CAP_SPIRAM) <= 4 * 1024 * 1024; const int mr = sm ? 200 : MAX_RECS, mh = sm ? 200 : MAX_HEARD;   // the V4 has 2 MB
  Rec* r = (Rec*)ps(mr * sizeof(Rec)); ppl.init(r, r ? mr : 0);
  Heard* h = (Heard*)ps(mh * sizeof(Heard)); hrd.init(h, h ? mh : 0);
  if (r) load(ppl, PF);
  if (h) load(hrd, HF);
  ppl.dirty = hrd.dirty = false;
}
Store& people() { ensure(); return ppl; }
HeardList& heard() { ensure(); return hrd; }

// ------------------------------------------------------------------ names
static const size_t CUT = 23;   // a channel message keeps this much of its sender's name
const char* person_name(const uint8_t* k, const char* real) { const Rec* r = people().find(k); return r && r->nick[0] ? r->nick : real; }
const char* sender_shown(const char* real) { const Rec* r = people().count() ? ppl.byName(real, CUT) : nullptr; return r && r->nick[0] ? r->nick : real; }
bool msg_blocked(const MSMessage* m) {
  if (!people().blocked()) return false;
  if (m->kind == MK_DM_IN) { const Rec* r = ppl.find(m->key); return r && r->blocked; }
  if (m->kind != MK_CH_IN && m->kind != MK_ROOM_IN) return false;
  const Rec* r = ppl.byName(m->sender, CUT); return r && r->blocked;
}
bool person_set(const uint8_t* k, const char* nick, const char* note, int bl, const char* real) {
  if (!people().set(k, nick, note, bl)) return false;
  if (!real) { if (ContactInfo* c = the_mesh.lookupContactByPubKey(k, 6)) real = c->name; else if (const Heard* h = hrd.find(k)) real = h->name; }
  if (real) ppl.realName(k, real);
  T->touched(); list_dirty = true;
  return true;
}
bool is_contact(const uint8_t* k) { return the_mesh.lookupContactByPubKey(k, 6) != nullptr; }
void heard_add(const ContactInfo& c, uint8_t path_len) {
  if (!memcmp(c.id.pub_key, the_mesh.self_id.pub_key, 32)) return;
  Heard h; memset(&h, 0, sizeof(h));
  memcpy(h.key, c.id.pub_key, 32); clean(h.name, sizeof(h.name), c.name); h.type = c.type; h.hops = path_len == 0xFF ? 0xFF : path_len & 63;
  h.seen = is_contact(c.id.pub_key);   // "new" = heard and not in the contacts
  h.last = now_s(); h.lat = c.gps_lat; h.lon = c.gps_lon;
  heard().add(h); ppl.realName(c.id.pub_key, c.name);
}

// ------------------------------------------------------------------ who is that?
static void who_of(const ContactInfo& c, Who& w) {
  memset(&w, 0, sizeof(w)); memcpy(w.key, c.id.pub_key, 32); strlcpy(w.name, c.name, 32); w.type = c.type; w.last = c.lastmod; w.lat = c.gps_lat; w.lon = c.gps_lon;
  w.hops = c.out_path_len == 0xFF ? 0xFF : c.out_path_len & 63;
}
static void who_of(const Heard& h, Who& w) { memset(&w, 0, sizeof(w)); memcpy(w.key, h.key, 32); strlcpy(w.name, h.name, 32); w.type = h.type; w.hops = h.hops; w.last = h.last; w.lat = h.lat; w.lon = h.lon; w.src = 1; }
bool who_contact(const uint8_t* k, Who& w) { ContactInfo* c = the_mesh.lookupContactByPubKey(k, 6); if (c) who_of(*c, w); return c; }
static bool is_name(const char* real, const char* shown) { size_t n = strlen(shown); return !strcmp(real, shown) || (n >= 20 && strlen(real) > CUT && !strncmp(real, shown, n)); }
int who_local(const char* name, Who* out, int max) {
  int n = 0; if (!*name) return 0;
  ContactsIterator it = the_mesh.startContactsIterator(); ContactInfo c;
  while (n < max && it.hasNext(&the_mesh, c)) if (c.type != ADV_TYPE_REPEATER && is_name(c.name, name)) who_of(c, out[n++]);
  for (int i = 0; i < heard().count() && n < max; i++) {
    const Heard& h = hrd.at(i); if (h.type == ADV_TYPE_REPEATER || !is_name(h.name, name)) continue;
    bool dup = false; for (int k = 0; k < n; k++) dup |= !memcmp(out[k].key, h.key, 32);
    if (!dup) who_of(h, out[n++]);
  }
  return n;
}

static Who* wl = nullptr; static int wn = 0; static char w_name[32]; static void (*w_cb)(const Who&) = nullptr; static bool w_wait = false;
static void w_stop() { if (w_wait) { w_wait = false; MSNetStats::findStop(); } }
static lv_obj_t* para(lv_obj_t* p, const char* t, int w = 0, uint32_t col = NONE) {
  lv_obj_t* l = label(p, &ms_font_13, col == NONE ? C_TEXT : col, t); lv_obj_set_width(l, w ? w : kit_sheet_w()); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP); return l;
}
static void w_list() {
  char t[56]; snprintf(t, sizeof(t), "%d have this name", wn);
  lv_obj_t* l = kit_sheet_open(t, w_name, LV_MIN(wn, 5) * kit_row_h() + 4);
  lv_obj_set_style_pad_row(l, 0, 0);
  for (int i = 0; i < wn; i++) {
    const Who& w = wl[i]; char age[12] = "", s[64], k[13]; hex6(w.key, k); k[8] = 0; if (w.last) fmt_age(age, sizeof(age), w.last);
    snprintf(s, sizeof(s), "Key %s · %s", k, w.src == 0 ? "in your contacts" : w.src == 1 ? "heard here" : "from MeshSonar");
    kit_row(l, MSI_USER, w.src ? C_MUTED : C_ACCENT, w.name, s, age, [](lv_event_t* e) { Who w = wl[(int)(intptr_t)lv_event_get_user_data(e)]; auto cb = w_cb; kit_sheet_close(); if (cb) cb(w); }, (void*)(intptr_t)i);
  }
}
static void w_none(bool asked) {
  char t[56]; snprintf(t, sizeof(t), "No key for %s", w_name);
  lv_obj_t* l = kit_sheet_open(t, nullptr, 150);
  lv_obj_set_style_pad_row(l, 8, 0);
  para(l, asked ? "A channel message carries only a name. No advert with it was heard here, and MeshSonar does not know it."
                : "A channel message carries only a name. No advert with it was heard here. With Wi-Fi on, MeshSonar is asked too.");
  para(l, "Ask them to send an advert, then try again.", 0, C_MUTED);
  kit_btn(l, 0, MSI_ADVERT, "Ask for an advert", K_MAIN, [](lv_event_t*) {
    char m[80]; snprintf(m, sizeof(m), "@[%s] please send an advert", w_name); kit_sheet_close();
    extern void thread_write(const char* text); thread_write(m);   // in the message field: sent only by you
  });
}
void who_ask(const char* name, void (*cb)(const Who&)) {
  w_stop();
  if (!wl) wl = (Who*)ps(14 * sizeof(Who));
  if (!wl) return;
  strlcpy(w_name, name, sizeof(w_name)); w_cb = cb; wn = who_local(name, wl, 10);
  if (wn == 1) { cb(wl[0]); return; }
  if (wn > 1) { w_list(); return; }
  MSNetStats::findName(name);
  if (MSNetStats::findState() == MSNetStats::FIND_NO_WIFI) { w_none(false); return; }
  lv_obj_t* l = kit_sheet_open("Looking for the key", name, 50, w_stop);
  para(l, "Not heard by this radio yet. Asking MeshSonar...", 0, C_MUTED);
  w_wait = true;
}
static void who_loop() {
  if (!w_wait) return;
  auto s = MSNetStats::findState(); if (s == MSNetStats::FIND_BUSY) return;
  w_wait = false;
  const MSNetStats::NameHit* h; int n = MSNetStats::findHits(&h); wn = 0;
  for (int i = 0; i < n && i < 10; i++) { Who& w = wl[wn++]; memset(&w, 0, sizeof(w)); memcpy(w.key, h[i].key, 32); strlcpy(w.name, h[i].name, 32); w.type = ADV_TYPE_CHAT; w.hops = 0xFF; w.src = 2; w.last = h[i].last; w.lat = h[i].lat; w.lon = h[i].lon; }
  MSNetStats::findStop();
  if (s == MSNetStats::FIND_FAILED) { kit_sheet_close(); toast("MeshSonar", "Could not ask. Try again in a moment", -1); return; }
  if (!wn) w_none(true);
  else if (wn == 1) { Who w = wl[0]; kit_sheet_close(); w_cb(w); }
  else w_list();
}

// ------------------------------------------------------------------ add
static struct { bool on, write; uint8_t key[32]; char name[32]; uint32_t at, seq; } ad;
static uint8_t fresh[8][6]; static int fresh_n = 0;   // added here, nothing written to them yet
void who_add(const Who& w, bool write) {
  if (is_contact(w.key)) { if (write) open_thread(0, w.key, person_name(w.key, w.name)); return; }
  ContactInfo c; memset(&c, 0, sizeof(c));
  memcpy(c.id.pub_key, w.key, 32); strlcpy(c.name, w.name, sizeof(c.name)); c.type = w.type ? w.type : ADV_TYPE_CHAT; c.out_path_len = OUT_PATH_UNKNOWN; c.gps_lat = w.lat; c.gps_lon = w.lon;
  ad.seq = MSCmd::ackSeq();
  if (!MSCmd::putContact(c)) { toast("Add contact", "The radio is busy. Try again", -1); return; }
  ad.on = true; ad.write = write; memcpy(ad.key, w.key, 32); strlcpy(ad.name, w.name, 32); ad.at = millis();
}
static void add_loop(uint32_t now) {
  if (!ad.on) return;
  if (is_contact(ad.key)) {
    ad.on = false; T->appContactAdded(ad.key); T->touched(); list_dirty = true;
    memcpy(fresh[fresh_n++ % 8], ad.key, 6);
    char t[64]; snprintf(t, sizeof(t), "%s is in your contacts", ad.name); toast("Added", t, -1);
    if (ad.write) open_thread(0, ad.key, person_name(ad.key, ad.name));
  } else if (MSCmd::ackSeq() != ad.seq && !MSCmd::ackOk() && MSCmd::ackCmd() == MSCmd::C_ADD_UPDATE_CONTACT) {
    ad.on = false;
    if (MSCmd::ackErr() != 3) { toast("Add contact", "The radio did not take it", -1); return; }
    people_page(1); toast("Contacts are full", "Remove some first", -1);
  } else if (now - ad.at > 5000) { ad.on = false; toast("Add contact", "No answer from the contact list", -1); }
}
// The other radio shows our message only when it knows our key: the first text to somebody just added goes after our flood advert.
static struct { uint8_t key[6]; char text[164]; uint32_t due; } fm;
bool first_message(const uint8_t* k, const char* text) {
  int at = -1; for (int i = 0; i < 8; i++) if (!memcmp(fresh[i], k, 6)) at = i;
  static const uint8_t Z[6] = {}; if (at < 0 || !memcmp(k, Z, 6) || fm.due || !is_contact(k)) return false;
  memset(fresh[at], 0, 6);
  MSCmd::advert(true);
  memcpy(fm.key, k, 6); utf8_copy(fm.text, text, sizeof(fm.text)); fm.due = (millis() + 4000) | 1;
  toast("Your advert goes first", "It gives them your key. The message follows in 4 s", -1);
  return true;
}
static void first_loop(uint32_t now) {
  if (!fm.due || (int32_t)(now - fm.due) < 0) return;
  fm.due = 0;
  if (!T->sendDM(fm.key, fm.text)) toast("Not sent", fm.text, -1);
  list_dirty = true; thread_refresh_soon();
}

// ------------------------------------------------------------------ several contacts
struct Op { uint8_t key[32]; uint8_t op; };
static Op* ops = nullptr; static int op_n = 0, op_i = 0;
static uint8_t (*going)[32] = nullptr; static int going_n = 0;   // removed on the screen, undo still possible
static const int MAXOP = 400;
static void op_push(const uint8_t* k, uint8_t op) {
  if (!ops) ops = (Op*)ps(MAXOP * sizeof(Op));
  if (op_i == op_n) op_i = op_n = 0;
  if (!ops || op_n >= MAXOP) return;
  memcpy(ops[op_n].key, k, 32); ops[op_n++].op = op;
}
bool contact_going(const uint8_t* k) {
  for (int i = 0; i < going_n; i++) if (!memcmp(going[i], k, 6)) return true;
  for (int i = op_i; i < op_n; i++) if (ops[i].op == OP_REMOVE && !memcmp(ops[i].key, k, 6)) return true;
  return false;
}
void contacts_op(const uint8_t (*keys)[32], int n, uint8_t op) {
  if (n <= 0) return;
  if (op != OP_REMOVE) { for (int i = 0; i < n; i++) op_push(keys[i], op); return; }
  kit_undo_flush();
  if (!going) going = (uint8_t (*)[32])ps(MAXOP * 32);
  if (!going) return;
  going_n = LV_MIN(n, MAXOP); memcpy(going, keys, going_n * 32);
  char t[48]; ContactInfo* c = n == 1 ? the_mesh.lookupContactByPubKey(keys[0], 32) : nullptr;
  if (c) snprintf(t, sizeof(t), "%s deleted", person_name(c->id.pub_key, c->name)); else snprintf(t, sizeof(t), "%d contacts deleted", n);
  kit_undo(t, 10, [](void*) { for (int i = 0; i < going_n; i++) op_push(going[i], OP_REMOVE); going_n = 0; }, [](void*) { going_n = 0; list_dirty = true; }, nullptr);
  list_dirty = true;
}
static void ops_loop(uint32_t now) {
  static uint32_t at = 0; if (op_i >= op_n || now - at < 80 || MSCmd::queueFree() < 5) return;
  at = now; Op& o = ops[op_i++]; ContactInfo* c = the_mesh.lookupContactByPubKey(o.key, 32);
  if (c) { if (o.op == OP_REMOVE) MSCmd::removeContact(o.key); else if (c->isFav() != (o.op == OP_FAV)) MSCmd::setFavourite(*c, o.op == OP_FAV); }
  if (op_i == op_n) { T->touched(); list_dirty = true; }
}

void people_loop(uint32_t now) {
  ensure(); add_loop(now); first_loop(now); ops_loop(now); who_loop();
  // saved 3 s after a change; what was heard once in 20 minutes (26 KB), the first time 2 minutes after the start
  if (ppl.dirty) { if (!p_due) p_due = (now + 3000) | 1; else if ((int32_t)(now - p_due) >= 0) { p_due = 0; if (!save(ppl, PF)) p_due = (now + 10000) | 1; } }
  if (!h_due) h_due = (now + 120000) | 1;
  if (hrd.dirty && (int32_t)(now - h_due) >= 0) h_due = (now + (save(hrd, HF) ? 1200000 : 30000)) | 1;
}

// ------------------------------------------------------------------ questions
static uint8_t q_key[32]; static char q_real[32];
static void q_for(const uint8_t* k6, const char* real) { memset(q_key, 0, 32); memcpy(q_key, k6, 6); strlcpy(q_real, real ? real : "", sizeof(q_real)); }
static void person_drawn() { if (cur_page == P_CONTACT) refresh_page(P_CONTACT, true); list_dirty = true; }
static bool too_long(const char* t, int max) { if ((int)strlen(t) <= max) return false; char m[40]; snprintf(m, sizeof(m), "Up to %d letters", max); toast("Too long", m, -1); return true; }
void ask_nick(const uint8_t* k, const char* real) {
  q_for(k, real); char t[56]; snprintf(t, sizeof(t), "Nickname for %s", q_real); const Rec* r = people().find(k);
  promptText(t, r ? r->nick : "", [](const char* s) { if (!too_long(s, NICK)) person_set(q_key, s, nullptr, -1, q_real); person_drawn(); });
}
void ask_note(const uint8_t* k, const char* real) {
  q_for(k, real); char t[56]; snprintf(t, sizeof(t), "Note about %s", q_real); const Rec* r = people().find(k);
  promptText(t, r ? r->note : "", [](const char* s) { if (!too_long(s, NOTE)) person_set(q_key, nullptr, s, -1, q_real); person_drawn(); });
}
void ask_block(const uint8_t* k, const char* real) {
  const Rec* r = people().find(k); q_for(k, real);
  if (r && r->blocked) { person_set(k, nullptr, nullptr, 0, real); toast("Unblocked", person_name(k, real), -1); person_drawn(); return; }
  char t[56]; snprintf(t, sizeof(t), "Block %s?", person_name(k, real));
  askYesNo(t, "Their messages are hidden on this radio. They are not told, and you can undo it in Contacts.", "Block", "Cancel",
           [](bool yes, void*) { if (!yes) return; person_set(q_key, nullptr, nullptr, 1, q_real); toast("Blocked", q_real, -1); person_drawn(); }, nullptr);
}

// ------------------------------------------------------------------ share
static uint8_t sh_key[32]; static bool sh_me;
void share_sheet(const uint8_t* k) {
  sh_me = !k; memcpy(sh_key, k ? k : the_mesh.self_id.pub_key, 32);
  ContactInfo* c = k ? the_mesh.lookupContactByPubKey(k, 32) : nullptr; if (k && !c) return;
  const char* name = k ? c->name : T->prefs()->node_name;
  char link[220]; contact_link(sh_key, k ? c->type : ADV_TYPE_CHAT, name, link, sizeof(link));
  lv_obj_t* l = kit_sheet_open(k ? "Share contact" : "My contact card", name, 150);
  lv_obj_t* r = box(l, kit_sheet_w(), 146, NONE);
  const int q = 132; lv_obj_t* f = box(r, q + 12, q + 12, 0xFFFFFF, 6); lv_obj_set_pos(f, 0, 0);   // dark on white scans best
  lv_obj_t* qr = lv_qrcode_create(f); lv_qrcode_set_size(qr, q); lv_qrcode_set_dark_color(qr, lv_color_black()); lv_qrcode_set_light_color(qr, lv_color_white()); lv_qrcode_update(qr, link, strlen(link)); lv_obj_center(qr);
  lv_obj_t* g = box(r, kit_sheet_w() - q - 24, 146, NONE); lv_obj_set_pos(g, q + 24, 0); flex(g, LV_FLEX_FLOW_COLUMN, 8, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  int w = kit_sheet_w() - q - 24;
  para(g, "Scan it with a MeshCore app.", w);
  kit_btn(g, w, MSI_ADVERT, "Send zero hop", K_MAIN, [](lv_event_t*) {
    kit_sheet_close(); if (sh_me) MSCmd::advert(false); else MSCmd::shareContact(sh_key); toast("Shared", "Sent to radios in direct range", -1);
  });
  para(g, "Zero hop reaches radios in direct range.", w, C_MUTED);
}

// ------------------------------------------------------------------ add by hand
static Who aw;
static int hexd(char c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1; }
static void type_done(int i) {
  static const uint8_t TY[4] = { ADV_TYPE_CHAT, ADV_TYPE_REPEATER, ADV_TYPE_ROOM, ADV_TYPE_SENSOR };
  aw.type = TY[i]; who_add(aw, false);
}
static void key_done(const char* t) {
  memset(&aw, 0, sizeof(aw)); aw.hops = 0xFF; int n = 0;
  for (; *t; t++) { if (*t == ' ' || *t == ':' || *t == '-') continue; int v = hexd(*t); if (v < 0 || n >= 64) { n = -1; break; } aw.key[n / 2] |= v << (n % 2 ? 0 : 4); n++; }
  if (n != 64) { toast("Add by key", "A public key is 64 digits, 0-9 and A-F", -1); return; }
  if (!memcmp(aw.key, the_mesh.self_id.pub_key, 32)) { toast("Add by key", "That is this radio", -1); return; }
  const Heard* h = heard().find(aw.key, 32);
  if (h) { who_of(*h, aw); who_add(aw, false); return; }
  promptText("Name", "", [](const char* s) {
    if (!clean(aw.name, sizeof(aw.name), s)) { toast("Add by key", "It needs a name", -1); return; }
    static const KAct K[4] = { { 0, MSI_USER, "Person", K_MAIN }, { 1, MSI_TOWER, "Repeater", K_NORMAL }, { 2, MSI_NODES, "Room", K_NORMAL }, { 3, MSI_SENSORS, "Sensor", K_NORMAL } };
    kit_sheet("What is it?", aw.name, K, 4, type_done);
  });
}
void add_contact_sheet() {
  static const KAct K[] = { { 0, MSI_PACKETS, "From heard", K_MAIN }, { 1, MSI_DISCOVER, "Find nearby", K_NORMAL }, { 2, LV_SYMBOL_KEYBOARD, "Type a key", K_NORMAL }, { 3, LV_SYMBOL_PASTE, "Type a link", K_NORMAL },
    { 4, MSI_USER, "My card", K_NORMAL }, { 5, MSI_SETTINGS, "Who gets added", K_NORMAL }, { 6, LV_SYMBOL_TRASH, "Clean up", K_NORMAL }, { 7, LV_SYMBOL_CLOSE, "Block list", K_NORMAL } };
  kit_sheet("Add and manage", nullptr, K, 8, [](int i) {
    switch (i) {
      case 0: nodes_view(1); break;
      case 1: open_discover(P_NODES); break;
      case 2: promptText("Public key (64 digits, 0-9 and A-F)", "", key_done); break;
      case 3: promptText("Contact link", "meshcore://", [](const char* t) { if (!contact_link_add(t)) toast("Contact link", "That is not a contact link", -1); }); break;
      case 4: share_sheet(nullptr); break;
      case 5: people_page(2); break; case 6: people_page(1); break; case 7: people_page(0); break;
    }
  });
}

// ------------------------------------------------------------------ page: block list, clean up, who gets added
static lv_obj_t *pp_list = nullptr, *pp_chips = nullptr, *pp_days = nullptr; static int mode = 0, days_i = 0;
static uint8_t (*old_)[32] = nullptr; static int old_n = 0;
static const int DAYS[3] = { 30, 60, 90 };
void people_page(int m) { mode = m; showPage(P_PEOPLE); }
static const char* ICON(int t) { return t == ADV_TYPE_REPEATER ? MSI_TOWER : t == ADV_TYPE_ROOM ? MSI_NODES : t == ADV_TYPE_SENSOR ? MSI_SENSORS : MSI_USER; }

static void fill_blocked() {
  if (!people().blocked()) { kit_empty(pp_list, "Nobody is blocked", "Hold a message, or open a contact, and choose Block. Their messages are hidden then."); return; }
  for (int i = 0; i < ppl.count(); i++) {
    const Rec& r = ppl.at(i); if (!r.blocked) continue;
    char k[13]; hex6(r.key, k); k[8] = 0; char s[64]; snprintf(s, sizeof(s), "%s%sKey %s", r.nick[0] ? r.real : "", r.nick[0] && r.real[0] ? " · " : "", k);
    lv_obj_t* o = kit_row(pp_list, MSI_USER, C_DANGER, r.nick[0] ? r.nick : r.real[0] ? r.real : "No name", s, "Unblock", [](lv_event_t* e) {
      int i = (int)(intptr_t)lv_event_get_user_data(e); if (i >= ppl.count()) return;
      Rec r = ppl.at(i); ask_block(r.key, r.real);
    }, (void*)(intptr_t)i);
    lbl_color(kit_row_right(o), C_ACCENT);
  }
}
static void fill_old() {
  old_n = 0; if (!old_) old_ = (uint8_t (*)[32])ps(MAX_CONTACTS * 32);
  if (!clock_set() || !old_) { kit_empty(pp_list, "The clock is not set", "The radio needs the time to know who was not heard for long."); return; }
  ContactsIterator it = the_mesh.startContactsIterator(); ContactInfo c; uint32_t t = now_s(), lim = DAYS[days_i] * 86400u; int favs = 0;
  auto is_old = [&](const ContactInfo& c) { return c.lastmod > 1600000000u && c.lastmod < t && t - c.lastmod > lim && !(c.type == ADV_TYPE_NONE && !c.name[0]) && !contact_going(c.id.pub_key); };
  while (it.hasNext(&the_mesh, c)) { if (!is_old(c)) continue; if (c.isFav()) favs++; else if (old_n < MAX_CONTACTS) memcpy(old_[old_n++], c.id.pub_key, 32); }
  char s[80];
  if (!old_n) { snprintf(s, sizeof(s), "Everybody in your contacts was heard in the last %d days%s.", DAYS[days_i], favs ? ", or is a favorite" : ""); kit_empty(pp_list, "Nothing to clean up", s); return; }
  lv_obj_t* h = box(pp_list, SW, 44, NONE);
  snprintf(s, sizeof(s), "%d not heard for\n%d days", old_n, DAYS[days_i]);
  lv_obj_t* l = label(h, &ms_font_11, C_MUTED, s); lv_obj_align(l, LV_ALIGN_LEFT_MID, 8, 0);
  snprintf(s, sizeof(s), old_n == 1 ? "Delete it" : "Delete all %d", old_n);
  lv_obj_align(kit_btn(h, 130, LV_SYMBOL_TRASH, s, K_DANGER, [](lv_event_t*) { contacts_op(old_, old_n, OP_REMOVE); }), LV_ALIGN_RIGHT_MID, -8, 0);
  kit_caption(pp_list, "Favorites always stay");
  for (int i = 0; i < old_n && i < 40 && !ui_mem_low(); i++) {
    ContactInfo* p = the_mesh.lookupContactByPubKey(old_[i], 32); if (!p) continue;
    char a[12]; fmt_age(a, sizeof(a), p->lastmod);
    kit_row(pp_list, ICON(p->type), C_MUTED, person_name(p->id.pub_key, p->name), type_name(p->type), a, [](lv_event_t* e) { int i = (int)(intptr_t)lv_event_get_user_data(e); if (i < old_n) open_contact(old_[i]); }, (void*)(intptr_t)i);
  }
  if (old_n > 40) { snprintf(s, sizeof(s), "and %d more", old_n - 40); kit_caption(pp_list, s); }
}
static void set_add(bool everyone, uint8_t cfg, int hops = -1) {
  NodePrefs* p = T->prefs();
  MSCmd::setOther(everyone ? p->manual_add_contacts & ~1 : p->manual_add_contacts | 1, p->telemetry_mode_base, p->telemetry_mode_loc, p->telemetry_mode_env, p->advert_loc_policy, p->multi_acks);
  MSCmd::setAutoAdd(cfg, hops < 0 ? p->autoadd_max_hops : hops);
  refresh_soon();
  lv_timer_t* t = lv_timer_create([](lv_timer_t*) { if (cur_page == P_PEOPLE) refresh_people(); }, 250, nullptr); lv_timer_set_repeat_count(t, 1);   // MeshCore has taken it by then
}
static void fill_adds() {
  NodePrefs* p = T->prefs(); uint8_t c = p->autoadd_config; int now = !(p->manual_add_contacts & 1) ? 0 : (c & 0x1E) ? 1 : 2;
  static const char* const N[3] = { "Everyone", "Chosen types", "Ask me" };
  static const char* const S[3] = { "Everybody whose advert is heard", "Only the types you choose", "Nobody by itself: add from Heard" };
  for (int i = 0; i < 3; i++) kit_row(pp_list, i == now ? MSI_CHECK : " ", C_ACCENT, N[i], S[i], nullptr, [](lv_event_t* e) {
    int i = (int)(intptr_t)lv_event_get_user_data(e); uint8_t c = T->prefs()->autoadd_config;
    set_add(i == 0, i == 1 ? (c & 0x1E ? c : c | 0x02) : i == 2 ? c & ~0x1E : c);
  }, (void*)(intptr_t)i);
  if (now == 1) {
    kit_caption(pp_list, "Types");
    static const char* const TN[4] = { "People", "Repeaters", "Rooms", "Sensors" }; static const int TY[4] = { ADV_TYPE_CHAT, ADV_TYPE_REPEATER, ADV_TYPE_ROOM, ADV_TYPE_SENSOR };
    for (int i = 0; i < 4; i++) kit_switch_row(pp_list, ICON(TY[i]), TN[i], nullptr, c & (2 << i), [](lv_event_t* e) { set_add(false, T->prefs()->autoadd_config ^ (2 << (int)(intptr_t)lv_event_get_user_data(e))); }, (void*)(intptr_t)i);
  }
  kit_caption(pp_list, "Limits");
  char h[24]; int mh = p->autoadd_max_hops; if (!mh) strcpy(h, "Any distance"); else if (mh == 1) strcpy(h, "Direct only"); else snprintf(h, sizeof(h), "%d hop%s", mh - 1, mh == 2 ? "" : "s");
  if (now != 2) kit_row(pp_list, MSI_TRACE, C_MUTED, "How far away", "Farther ones are only in Heard", h, [](lv_event_t*) {
    static const char* const R[6] = { "Any distance", "Direct only", "Up to 1 hop", "Up to 2 hops", "Up to 3 hops", "Up to 5 hops" }; static const uint8_t V[6] = { 0, 1, 2, 3, 4, 6 };
    int cur = 0; for (int i = 0; i < 6; i++) if (V[i] == T->prefs()->autoadd_max_hops) cur = i;
    pickList("How far away", R, 6, cur, [](int i) { if (i >= 0) set_add(!(T->prefs()->manual_add_contacts & 1), T->prefs()->autoadd_config, V[i]); });
  });
  kit_switch_row(pp_list, LV_SYMBOL_REFRESH, "Replace oldest when full", "Favorites stay", c & 1, [](lv_event_t*) { set_add(!(T->prefs()->manual_add_contacts & 1), T->prefs()->autoadd_config ^ 1); });
}
void build_people() {
  lv_obj_t* p = pages[P_PEOPLE] = make_page(false);
  kit_bar(p, SW, "Manage contacts", true);
  static const char* const N[3] = { "Block list", "Clean up", "Who gets added" };
  pp_chips = kit_chips(p, SW, N, 3, mode, [](int i) { mode = i; refresh_people(); if (pp_list) lv_obj_scroll_to_y(pp_list, 0, LV_ANIM_OFF); }); lv_obj_set_pos(pp_chips, 0, 30);
  static const char* const D[3] = { "30 days", "60 days", "90 days" };
  pp_days = kit_chips(p, SW, D, 3, days_i, [](int i) { days_i = i; refresh_people(); }); lv_obj_set_pos(pp_days, 0, 60);
  pp_list = scroll_list(p, SW, CH() - 60); lv_obj_set_pos(pp_list, 0, 60);
}
void people_release() { if (cur_page != P_PEOPLE && pp_list) lv_obj_clean(pp_list); }
void refresh_people() {
  if (!pp_list) return;
  kit_chips_set(pp_chips, mode);
  bool d = mode == 1; if (d) lv_obj_remove_flag(pp_days, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(pp_days, LV_OBJ_FLAG_HIDDEN);
  lv_obj_set_pos(pp_list, 0, d ? 90 : 60); lv_obj_set_height(pp_list, CH() - (d ? 90 : 60));
  int y = lv_obj_get_scroll_y(pp_list); lv_obj_clean(pp_list);
  if (mode == 0) fill_blocked(); else if (mode == 1) fill_old(); else fill_adds();
  lv_obj_update_layout(pp_list); lv_obj_scroll_to_y(pp_list, y, LV_ANIM_OFF);
}
}
