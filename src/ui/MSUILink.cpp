// Settings > MeshSonar account: link this radio to a MeshSonar account (ID step 5, "owner" claim).
//
// How the link works (no account secret is ever stored on the radio):
//  1. The person's own radio (the one their phone uses) is proven to MeshSonar by signature in the MeshSonar app
//     (radio proof at connect, stock companion signing commands).
//  2. Here they choose that radio: from the contacts this radio has heard, or by typing its key (or the start of it).
//     The key is saved in NVS and the uplink's login token carries it as the "owner" claim (MSUplink).
//  3. The broker passes it to MeshSonar as an OFFER; the person accepts it on meshsonar.com/me/observers (the QR code
//     opens that page). The offer names this radio by its key; the code shown here is the start of that key.
// Unlink removes the claim; the next login (at once) carries none.
#include "MSUIPriv.h"
#include "MSUplink.h"
#include <esp_heap_caps.h>

namespace MSUI {

struct Pick { uint8_t key[32]; char name[32]; uint32_t lastmod; };
static const int MAX_PICKS = 40;
static Pick* picks = nullptr; static int npicks = 0;   // PSRAM
static int lk_mode = 0;                                  // 0 = status, 1 = pick a contact
static int lk_built_sig = -1;
static lv_obj_t* lk_body = nullptr;
static lv_obj_t* lk_state = nullptr;

// rebuilt on the next LVGL timer, never inside the event of a row that the rebuild deletes
static void async_rebuild(void* ud) { (void)ud; refresh_page(P_LINK, true); }
static void link_rebuild() { lk_built_sig = -1; lv_async_call(async_rebuild, nullptr); }

static void link_back(lv_event_t* e) {
  (void)e;
  if (lk_mode == 1) { lk_mode = 0; link_rebuild(); return; }
  nav_back();
}

// "ABCD EF01": the first 8 hex digits of a key, as the website lists it
static void short_code(const char* hex, char out[10]) { snprintf(out, 10, "%.4s %.4s", hex, hex + 4); }

static void hex_of(const uint8_t* k, char out[65]) {
  static const char* H = "0123456789ABCDEF";
  for (int i = 0; i < 32; i++) { out[2 * i] = H[k[i] >> 4]; out[2 * i + 1] = H[k[i] & 15]; }
  out[64] = 0;
}

static void load_picks() {
  if (!picks) picks = (Pick*) heap_caps_calloc(MAX_PICKS, sizeof(Pick), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  npicks = 0;
  if (!picks) return;
  ContactsIterator it = the_mesh.startContactsIterator();
  ContactInfo c;
  while (it.hasNext(&the_mesh, c)) {
    if (c.type != ADV_TYPE_CHAT) continue;   // a person's radio is a companion ("chat" node)
    Pick p; memcpy(p.key, c.id.pub_key, 32); strncpy(p.name, c.name, sizeof(p.name) - 1); p.name[31] = 0; p.lastmod = c.lastmod;
    if (npicks < MAX_PICKS) picks[npicks++] = p;
    else {   // keep the most recently heard
      int old = 0; for (int i = 1; i < npicks; i++) if (picks[i].lastmod < picks[old].lastmod) old = i;
      if (p.lastmod > picks[old].lastmod) picks[old] = p;
    }
  }
  for (int i = 1; i < npicks; i++)
    for (int j = i; j > 0 && picks[j].lastmod > picks[j - 1].lastmod; j--) { Pick t = picks[j]; picks[j] = picks[j - 1]; picks[j - 1] = t; }
}

static void report(int rc, const char* name) {
  if (rc == 0) {
    char m[100]; snprintf(m, sizeof(m), "Linked to %s. Now accept the offer on MeshSonar, My observers.", name && *name ? name : "your radio");
    toast("MeshSonar account", m, -1);
  } else if (rc == -2) toast("MeshSonar account", "That is this radio's own key. Choose the radio your phone uses.", -1);
  else toast("MeshSonar account", "That is not a radio key. It has 64 letters and digits (0-9, A-F).", -1);
  lk_mode = 0;
  link_rebuild();
}

// ---------------------------------------------------------------- pick a contact
static int pending_pick = -1;
static void pick_answer(bool yes, void* ud) {
  (void)ud;
  int i = pending_pick; pending_pick = -1;
  if (!yes || i < 0 || i >= npicks) return;
  char hex[65]; hex_of(picks[i].key, hex);
  report(MSUplink::setOwner(hex, picks[i].name), picks[i].name);
}
static void pick_cb(lv_event_t* e) {
  int i = (int)(intptr_t) lv_event_get_user_data(e);
  if (i < 0 || i >= npicks) return;
  pending_pick = i;
  static char q[140];
  char hex[65], code[10]; hex_of(picks[i].key, hex); short_code(hex, code);
  snprintf(q, sizeof(q), "Name %s (%s) as the owner of this radio? MeshSonar then asks that radio's owner to accept.", picks[i].name, code);
  askYesNo("Link to this radio?", q, "Link", "Cancel", pick_answer, nullptr);
}

// ---------------------------------------------------------------- type a key (whole, or a unique start of a contact's key)
static void typed_done(const char* t) {
  char clean[80]; int n = 0;
  for (; *t && n < 79; t++) if (*t != ' ' && *t != '-' && *t != ':') clean[n++] = *t;
  clean[n] = 0;
  if (n == 64) { report(MSUplink::setOwner(clean, ""), ""); return; }
  if (n < 8) { toast("MeshSonar account", "Type the whole key, or at least its first 8 characters.", -1); return; }
  for (int i = 0; i < n; i++) {
    char c = clean[i];
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) { report(-1, ""); return; }
  }
  int hits = 0;
  static ContactInfo match;
  ContactsIterator it = the_mesh.startContactsIterator();
  ContactInfo c;
  while (it.hasNext(&the_mesh, c)) {
    char hex[65]; hex_of(c.id.pub_key, hex);
    if (strncasecmp(hex, clean, n) == 0) { hits++; match = c; }
  }
  if (hits == 0) { toast("MeshSonar account", "No contact has a key starting like that. Type the whole key.", -1); return; }
  if (hits > 1) { toast("MeshSonar account", "Several contacts start like that. Type more of the key.", -1); return; }
  char hex[65]; hex_of(match.id.pub_key, hex);
  report(MSUplink::setOwner(hex, match.name), match.name);
}

static void unlink_answer(bool yes, void* ud) {
  (void)ud;
  if (!yes) return;
  MSUplink::clearOwner();
  toast("MeshSonar account", "Unlinked. This radio no longer names an owner.", -1);
  link_rebuild();
}

static void act_cb(lv_event_t* e) {
  int id = (int)(intptr_t) lv_event_get_user_data(e);
  switch (id) {
    case 0: lk_mode = 1; link_rebuild(); break;
    case 1: promptText("Your radio's key (or its first 8+ characters)", "", typed_done); break;
    case 2: askHold("Unlink this radio?", "It stops naming an owner when it logs in to MeshSonar. An owner you already accepted stays until you release it on the website.",
                    "unlink", [](void*) { unlink_answer(true, nullptr); }, nullptr); break;
    case 3: MSUplink::setShare(true); link_rebuild(); break;
  }
}

// ---------------------------------------------------------------- layout
static lv_obj_t* wrap_label(lv_obj_t* parent, const lv_font_t* f, uint32_t color, const char* txt, int w) {
  lv_obj_t* l = label(parent, f, color, txt);
  lv_obj_set_width(l, w); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
  return l;
}

static void action_row(lv_obj_t* body, int id, const char* title, uint32_t color) {
  lv_obj_t* r = card(body, SW - 12, KEYSZ(38, 30));
  pressable(r);
  lv_obj_add_event_cb(r, act_cb, LV_EVENT_CLICKED, (void*)(intptr_t)id);
  lv_obj_t* l = label(r, &ms_font_13, color, title);
  lv_obj_align(l, LV_ALIGN_LEFT_MID, 10, 0);
  lv_obj_t* a = label(r, &ms_font_13, C_MUTED, LV_SYMBOL_RIGHT);
  lv_obj_align(a, LV_ALIGN_RIGHT_MID, -10, 0);
}

static void section(lv_obj_t* body, const char* t) {
  lv_obj_t* l = label(body, &ms_font_11, C_ACCENT, t);
  lv_obj_set_style_pad_top(l, 6, 0);
}

static void build_status(lv_obj_t* body) {
  lv_obj_t* c = card(body, SW - 12, LV_SIZE_CONTENT);
  lv_obj_set_style_pad_all(c, 10, 0);
  flex(c, LV_FLEX_FLOW_COLUMN, 4, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  if (MSUplink::linked()) {
    char code[10]; short_code(MSUplink::ownerKey(), code);
    char t[64]; snprintf(t, sizeof(t), "Linked to %s", *MSUplink::ownerName() ? MSUplink::ownerName() : "a radio");
    label(c, &ms_font_15b, C_ACCENT, t);
    char s[40]; snprintf(s, sizeof(s), "Owner radio %s", code);
    label(c, &ms_font_13, C_TEXT, s);
    wrap_label(c, &ms_font_11, C_MUTED, "MeshSonar shows the owner of that radio an offer. They accept it on My observers.", SW - 34);
  } else {
    label(c, &ms_font_15b, C_TEXT, "Not linked");
    wrap_label(c, &ms_font_11, C_MUTED, "Link this radio to your MeshSonar account so it shows as yours. First prove your own radio in the MeshSonar app.", SW - 34);
  }
  lk_state = wrap_label(c, &ms_font_11, C_BEACON, "", SW - 34);
}

// The claim code: the radio signs its own key and the time, and meshsonar.com/claim takes that as proof. No Wi-Fi and no app: the phone
// that scans it does the talking. The site takes a code for 15 minutes, so a new one is drawn every 10.
static const uint32_t CLOCK_SANE = 1750000000;   // before this the radio has not got the time yet (GPS or the mesh)

static void build_qr(lv_obj_t* body) {
  section(body, "CLAIM THIS RADIO");
  uint32_t now = rtc_clock.getCurrentTime();
  if (now < CLOCK_SANE) {
    wrap_label(body, &ms_font_13, C_MUTED, "Waiting for the time, from GPS or the mesh. Then the code shows here.", SW - 20);
    return;
  }
  static char url[260];
  char key[65], msg[128], sigx[129]; uint8_t sig[64];
  hex_of(the_mesh.self_id.pub_key, key);
  for (char* k = key; *k; k++) *k = tolower((unsigned char)*k);   // the site checks the signature over the lower-case key
  int n = snprintf(msg, sizeof(msg), "meshsonar-claim:v1:meshsonar.com:%s:%lu", key, (unsigned long)now);
  the_mesh.self_id.sign(sig, (const uint8_t*)msg, n);
  for (int i = 0; i < 64; i++) snprintf(sigx + 2 * i, 3, "%02x", sig[i]);
  snprintf(url, sizeof(url), "https://meshsonar.com/claim#r=%s&t=%lu&s=%s", key, (unsigned long)now, sigx);
  bool side = !portrait();
  lv_obj_t* row = box(body, SW - 12, LV_SIZE_CONTENT, NONE);
  flex(row, side ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN, 10, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
  int qs = side ? 140 : 180;
  lv_obj_t* frame = box(row, qs + 12, qs + 12, 0xFFFFFF, 6);   // quiet zone: dark modules on white scan best
  lv_obj_t* qr = lv_qrcode_create(frame);
  lv_qrcode_set_size(qr, qs);
  lv_qrcode_set_dark_color(qr, lv_color_black());
  lv_qrcode_set_light_color(qr, lv_color_white());
  lv_qrcode_update(qr, url, strlen(url));
  lv_obj_center(qr);
  int tw = side ? SW - qs - 40 : SW - 20;
  lv_obj_t* col = box(row, tw, LV_SIZE_CONTENT, NONE);
  flex(col, LV_FLEX_FLOW_COLUMN, 4, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  wrap_label(col, &ms_font_13, C_TEXT, "Scan with your phone.", tw);
  wrap_label(col, &ms_font_11, C_MUTED, "Sign in or make an account, then tap Claim.", tw);
}

static int state_sig() { return (int)((rtc_clock.getCurrentTime() / 600) << 4) | (MSUplink::linked() ? 1 : 0) | (lk_mode << 1) | (MSUplink::shareOn() ? 4 : 0) | (portrait() ? 8 : 0); }

static void rebuild() {
  lv_obj_clean(lk_body);
  lk_state = nullptr;
  lk_built_sig = state_sig();
  if (lk_mode == 1) {
    load_picks();
    wrap_label(lk_body, &ms_font_13, C_TEXT, "Which radio is yours? The one your phone uses with the MeshSonar app.", SW - 20);
    if (npicks == 0) {
      wrap_label(lk_body, &ms_font_13, C_MUTED, "No companion radios heard yet. Send an advert from it, or go back and type its key.", SW - 20);
      return;
    }
    for (int i = 0; i < npicks; i++) {
      char hex[65], code[10], age[16]; hex_of(picks[i].key, hex); short_code(hex, code);
      fmt_age(age, sizeof(age), picks[i].lastmod);
      char tg[4]; name_tag(tg, picks[i].name);
      lv_obj_t* r = list_row(lk_body, tg, C_SURF_HI, C_TEXT, picks[i].name, code, age);
      lv_obj_add_event_cb(r, pick_cb, LV_EVENT_CLICKED, (void*)(intptr_t)i);
    }
    return;
  }
  build_qr(lk_body);   // first: it is what most people came for
  section(lk_body, "OBSERVER OWNER (OVER WI-FI)");
  build_status(lk_body);
  section(lk_body, MSUplink::linked() ? "CHANGE" : "LINK THIS RADIO");
  action_row(lk_body, 0, "Pick from contacts", C_TEXT);
  action_row(lk_body, 1, "Type my radio's key", C_TEXT);
  if (MSUplink::linked()) action_row(lk_body, 2, "Unlink", C_DANGER);
  if (!MSUplink::shareOn()) action_row(lk_body, 3, "Turn on sharing with MeshSonar", C_ACCENT);
}

void build_link() {
  lv_obj_t* p = pages[P_LINK] = make_page(true);
  header(p, "MeshSonar account", link_back, nullptr, nullptr, nullptr);
  lk_body = scroll_list(p, SW, FH() - 34);
  lv_obj_set_pos(lk_body, 0, 34);
  lv_obj_set_style_pad_all(lk_body, 6, 0);
  lv_obj_set_style_pad_row(lk_body, 4, 0);
  lk_built_sig = -1;
  lk_state = nullptr;
}

void refresh_link(bool lists) {
  if (!lk_body) return;
  if (lists || state_sig() != lk_built_sig) rebuild();
  if (!lk_state || lk_mode != 0) return;
  const char* t = "";
  if (!MSUplink::shareOn()) t = "Sharing with MeshSonar is off, so the link cannot reach MeshSonar yet.";
  else if (MSUplink::linked()) t = MSUplink::stateText();
  if (strcmp(lv_label_get_text(lk_state), t) != 0) lv_label_set_text(lk_state, t);
}

}  // namespace MSUI
