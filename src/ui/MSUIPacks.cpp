// MeshSonar Firmware (GPL-3.0). T-Deck: map packs. What is on this radio (card and built-in space), what can be downloaded, what has an
// update. Typing searches. The library is MSMapLib, the downloads are MSMapDl.
#ifdef MS_TDECK_UI
#include "MSUIPriv.h"
#include "MSKit.h"
#include "MSUIFocus.h"
#include "MSMapLib.h"
#include "MSMapCat.h"
#include "MSMapDl.h"
#include "MSMapNet.h"
#include "MSWifi.h"
#include "MSSd.h"
#include <Preferences.h>

namespace MSUI {
enum { PK_HERE = 0, PK_GET, PK_UPD };
static lv_obj_t *pk_page = nullptr, *pk_title, *pk_chips, *pk_work, *pk_text, *pk_bar, *pk_list;
static int pk_tab = PK_HERE, pk_sel = -1; static char pk_q[20] = ""; static uint32_t pk_sig = 0;
static bool pk_all = false; static bool pk_fetched = false;
static const int MAX_ROWS = 30;

static void mb(char* o, size_t n, uint32_t b) { snprintf(o, n, "%.1f MB", b / 1048576.0); }
static bool has_update(int i) {   // the catalog has another file for this pack
  const MSMapLib::Pack* p = MSMapLib::pack(i); if (!p) return false;
  for (int k = 0; k < MSMapDl::count(); k++) { const MSMapDl::Region* r = MSMapDl::at(k); if (r && !strcmp(r->slug, p->slug)) return strcmp(r->file, p->file) != 0; }
  return false;
}
static int cat_of(const char* slug) { for (int k = 0; k < MSMapDl::count(); k++) if (!strcmp(MSMapDl::at(k)->slug, slug)) return k; return -1; }
static int updates() { int n = 0; for (int i = 0; i < MSMapLib::count(); i++) n += has_update(i); return n; }
static bool busy_now() { return MSMapDl::working() || MSWeb::busy() || MSMapDl::state() != MSMapDl::IDLE; }

// "Get all maps": one after the other, the nearest first. Kept in the settings, so it goes on after a restart or without Wi-Fi for a while.
static int8_t ga = -1; static uint8_t ga_fail = 0; static uint32_t ga_at = 0;   // -1 not read yet
static bool ga_on() { if (ga < 0) { Preferences p; ga = p.begin("mspacks", true) && p.getBool("all", false) ? 1 : 0; p.end(); } return ga == 1; }
static int ga_left(uint32_t* mb_left) {
  int n = 0; uint64_t b = 0;
  for (int k = 0; k < MSMapDl::count(); k++) { const MSMapDl::Region* r = MSMapDl::at(k); int i = MSMapLib::bySlug(r->slug); if (i < 0 || strcmp(MSMapLib::pack(i)->file, r->file)) { n++; b += r->size; } }
  if (mb_left) *mb_left = b / 1048576; return n;
}
void packs_get_all(bool on) {
  ga = on; ga_fail = 0; ga_at = 0; pk_sig = 0; Preferences p; if (p.begin("mspacks", false)) { p.putBool("all", on); p.end(); }
  if (!on && MSMapDl::state() == MSMapDl::TO_CARD) MSMapDl::cancelCard();
}
static void ga_ask(lv_event_t*) {
  uint32_t m; int n = ga_left(&m); uint64_t fr = (MSSd::totalBytes() - MSSd::usedBytes()) / 1048576;
  if (fr < m + 20) { char t[64]; snprintf(t, sizeof(t), "The card has %lu MB free, %lu MB are needed", (unsigned long)fr, (unsigned long)m); toast("Map packs", t, -1); return; }
  static const KAct A[1] = { { 1, MSI_UPDATES, "Get them", K_MAIN } }; char t[80]; snprintf(t, sizeof(t), "%d maps, %lu MB, the nearest first. Best on a charger.", n, (unsigned long)m);
  kit_sheet("Get all maps", t, A, 1, [](int) { packs_get_all(true); });
}
static void ga_step(uint32_t now) {
  if (now < ga_at || MSMapLib::scanning() || busy_now() || !MSSd::mounted() || !MSWifi::connected()) return;
  if (!MSMapDl::listReady()) { ga_at = now + 20000; MSMapDl::fetchList(); return; }
  double la = 0, lo = 0, bd = 1e9; my_position(la, lo); int best = -1;
  for (int k = 0; k < MSMapDl::count(); k++) {
    const MSMapDl::Region* r = MSMapDl::at(k); int i = MSMapLib::bySlug(r->slug); if (i >= 0 && !strcmp(MSMapLib::pack(i)->file, r->file)) continue;
    double d = MSMapCat::km(la, lo, r->lat, r->lon); if (d < bd) { bd = d; best = k; }
  }
  if (best < 0) { packs_get_all(false); toast("Map packs", "All maps are on the card", -1); return; }
  if (!MSMapDl::installToCard(best)) ga_at = now + 20000;
}

static void get_list() {
  if (!MSWifi::connected()) { showPage(P_WIFI); return; }
  pk_fetched = MSMapDl::fetchList(); if (!pk_fetched) toast("Map packs", MSMapDl::lastResult(), -1);
}
static void download(int k) {
  const MSMapDl::Region* r = MSMapDl::at(k); if (!r) return;
  if (busy_now()) { toast("Map packs", "One download at a time", -1); return; }
  if (!MSWifi::connected()) { toast("Map packs", "Needs Wi-Fi", -1); return; }
  if (!MSMapDl::installToCard(k)) toast("Map packs", MSMapDl::lastResult(), -1);
  pk_sig = 0;
}
static void into_radio(void*) { if (!MSMapDl::install(pk_sel)) toast("Map packs", MSMapDl::lastResult(), -1); pk_sig = 0; }
static void get_cb(lv_event_t* e) {
  pk_sel = (int)(intptr_t)lv_event_get_user_data(e);
  const MSMapDl::Region* r = MSMapDl::at(pk_sel); if (!r) return;
  bool card = MSSd::mounted(), fits = r->size <= MSMapDl::space();
  char s[16], t[64]; mb(s, sizeof(s), r->size);
  if (!card && !fits) { snprintf(t, sizeof(t), "%s is too big for the radio's own space", s); toast("Needs a card", t, -1); return; }
  KAct a[2]; int n = 0;
  if (card) a[n++] = { 1, MSI_UPDATES, MSMapLib::bySlug(r->slug) >= 0 ? "Download again" : "To the card", K_MAIN };
  if (fits) a[n++] = { 2, MSI_UPDATES, "Into the radio", card ? K_NORMAL : K_MAIN };
  snprintf(t, sizeof(t), "%s%s", s, fits ? "" : ", too big for the radio's own space");
  kit_sheet(r->name, t, a, n, [](int id) {
    if (id == 1) { download(pk_sel); return; }
    char nm[25]; uint32_t b; double la, lo;
    if (!map_builtin(nm, sizeof(nm), b, la, lo)) { into_radio(nullptr); return; }
    char q[72]; snprintf(q, sizeof(q), "It takes the place of %s in the radio.", nm);
    askHold("Replace the built-in map?", q, "Replace", into_radio, nullptr);
  });
}
static void here_cb(lv_event_t* e) {
  pk_sel = (int)(intptr_t)lv_event_get_user_data(e);
  const MSMapLib::Pack* p = MSMapLib::pack(pk_sel);
  char nm[25], s[16]; uint32_t b = 0; double la, lo;
  if (p) { snprintf(nm, sizeof(nm), "%s", p->name); b = p->bytes; } else if (!map_builtin(nm, sizeof(nm), b, la, lo)) return;
  mb(s, sizeof(s), b);
  KAct a[4]; int n = 0;
  a[n++] = { 1, MSI_CHECK, "Always use", K_MAIN }; a[n++] = { 2, MSI_MAP, "Show on map", K_NORMAL };
  if (p && has_update(pk_sel)) a[n++] = { 4, MSI_UPDATES, "Update", K_NORMAL };
  if (p) a[n++] = { 3, LV_SYMBOL_TRASH, "Delete", K_DANGER };
  kit_sheet(nm, s, a, n, [](int id) {
    const MSMapLib::Pack* p = MSMapLib::pack(pk_sel);
    if (id == 1) { MSMapLib::choose(p ? p->file : ""); pk_sig = 0; return; }
    if (id == 2) {
      double la = 0, lo = 0; char nm[25]; uint32_t b;
      if (p) { la = p->lat; lo = p->lon; } else map_builtin(nm, sizeof(nm), b, la, lo);
      MSMapLib::choose(p ? p->file : ""); map_show_area(la, lo); return;
    }
    if (id == 4 && p) { download(cat_of(p->slug)); return; }
    if (id == 3 && p) {
      char t[64]; snprintf(t, sizeof(t), "%s leaves the card.", p->name);
      askHold("Delete this map?", t, "Delete", [](void*) { if (!MSMapLib::remove(pk_sel)) toast("Map packs", "The card cannot be written", -1); pk_sig = 0; }, nullptr);
    }
  });
}
static void sub_text(char* o, size_t n, uint32_t bytes, bool pos, double km, const char* more) {
  char d[20] = ""; if (pos) { char q[16]; fmt_dist_m(q, sizeof(q), km * 1000); snprintf(d, sizeof(d), ", %s", km < 30 ? "here" : q); }
  char s[16]; mb(s, sizeof(s), bytes); snprintf(o, n, "%s%s%s", s, d, more);
}
// the nearest first; lat/lon of entry i through get()
template <class F> static int nearest(int n, int* out, double* km, F get) {
  int k = 0;
  for (int i = 0; i < n; i++) {
    double d; if (!get(i, d)) continue;
    int j = k < MAX_ROWS ? k++ : MAX_ROWS; if (j == MAX_ROWS) { if (d >= km[j - 1]) continue; j--; }
    while (j > 0 && km[j - 1] > d) { km[j] = km[j - 1]; out[j] = out[j - 1]; j--; }
    km[j] = d; out[j] = i;
  }
  return k;
}
static void fill() {
  lv_obj_clean(pk_list);
  double la = 0, lo = 0; bool pos = my_position(la, lo), card = MSSd::mounted();
  char sub[72], cur[40]; bool oncard; map_pack_now(cur, sizeof(cur), oncard);
  static int ix[MAX_ROWS]; static double km[MAX_ROWS];
  if (pk_tab == PK_HERE) {
    if (!pk_q[0]) {
      lv_obj_t* r = kit_switch_row(pk_list, MSI_GPS, "Choose by where you are", nullptr, MSMapLib::automatic(), [](lv_event_t*) {
        if (MSMapLib::automatic()) { char c[40]; bool k; map_pack_now(c, sizeof(c), k); MSMapLib::choose(c); } else MSMapLib::setAutomatic();
        pk_sig = 0;
      }); (void)r;
      char nm[25]; uint32_t b; double bla, blo;
      if (map_builtin(nm, sizeof(nm), b, bla, blo)) {
        sub_text(sub, sizeof(sub), b, pos, MSMapCat::km(la, lo, bla, blo), ", in the radio");
        kit_row(pk_list, MSI_MAP, C_ACCENT, nm, sub, !oncard ? "In use" : nullptr, here_cb, (void*)-1);
      }
    }
    int k = nearest(MSMapLib::count(), ix, km, [&](int i, double& d) { const MSMapLib::Pack* p = MSMapLib::pack(i); d = MSMapCat::km(la, lo, p->lat, p->lon); return MSMapCat::hasWord(p->name, pk_q) || MSMapCat::hasWord(p->slug, pk_q); });
    for (int j = 0; j < k; j++) {
      const MSMapLib::Pack* p = MSMapLib::pack(ix[j]);
      sub_text(sub, sizeof(sub), p->bytes, pos, km[j], has_update(ix[j]) ? ", update ready" : "");
      kit_row(pk_list, MSI_MAP, C_TEXT, p->name, sub, oncard && !strcmp(cur, p->file) ? "In use" : nullptr, here_cb, (void*)(intptr_t)ix[j]);
    }
    if (MSSd::unreadable()) kit_caption(pk_list, "The card needs formatting: Tools, Files");
    else if (!card) { char c0[25]; uint32_t b0; double a0, o0; kit_caption(pk_list, map_builtin(c0, sizeof(c0), b0, a0, o0) ? "Needs a card for more than one map" : "No map yet. Choose one under Download."); }
    else if (!k && !MSMapLib::scanning()) kit_caption(pk_list, pk_q[0] ? "No map with that name" : "No maps on the card yet");
    return;
  }
  if (!MSMapDl::listReady()) {
    if (MSMapDl::state() == MSMapDl::LISTING) kit_empty(pk_list, "Loading the list", nullptr);
    else if (!MSWifi::connected()) kit_empty(pk_list, "Needs Wi-Fi", "The list of maps comes from MeshSonar.", "Wi-Fi", [](lv_event_t*) { showPage(P_WIFI); });
    else kit_empty(pk_list, "No list yet", MSMapDl::lastResult(), "Load the list", [](lv_event_t*) { get_list(); });
    return;
  }
  if (pk_tab == PK_UPD) {
    int n = updates();
    if (!n) { kit_empty(pk_list, card ? "All maps are up to date" : "Needs a card", nullptr, "Check again", [](lv_event_t*) { get_list(); }); return; }
    if (n > 1) kit_row(pk_list, MSI_UPDATES, C_ACCENT, "Update all", nullptr, nullptr, [](lv_event_t*) { pk_all = true; });
    for (int i = 0; i < MSMapLib::count(); i++) if (has_update(i)) {
      const MSMapLib::Pack* p = MSMapLib::pack(i); int c = cat_of(p->slug); char s[16]; mb(s, sizeof(s), MSMapDl::at(c)->size);
      kit_row(pk_list, MSI_MAP, C_TEXT, p->name, s, "Update", [](lv_event_t* e) { download((int)(intptr_t)lv_event_get_user_data(e)); }, (void*)(intptr_t)c);
    }
    return;
  }
  int k = nearest(MSMapDl::count(), ix, km, [&](int i, double& d) { const MSMapDl::Region* r = MSMapDl::at(i); d = MSMapCat::km(la, lo, r->lat, r->lon); return MSMapCat::hasWord(r->name, pk_q) || MSMapCat::hasWord(r->slug, pk_q); });
  if (card && !pk_q[0]) {
    uint32_t m; int n = ga_left(&m); if (n) { if (ga_on()) snprintf(sub, sizeof(sub), "%d to go, %lu MB. Tap to stop", n, (unsigned long)m); else snprintf(sub, sizeof(sub), "%d maps, %lu MB", n, (unsigned long)m);
      kit_row(pk_list, MSI_UPDATES, C_ACCENT, ga_on() ? "Getting all maps" : "Get all maps", sub, nullptr, ga_on() ? [](lv_event_t*) { packs_get_all(false); } : (lv_event_cb_t)ga_ask); }
  }
  for (int j = 0; j < k; j++) {
    const MSMapDl::Region* r = MSMapDl::at(ix[j]); bool have = MSMapLib::bySlug(r->slug) >= 0;
    sub_text(sub, sizeof(sub), r->size, pos, km[j], "");
    kit_row(pk_list, have ? MSI_CHECK : MSI_UPDATES, have ? C_GOOD : C_TEXT, r->name, sub, have ? "On card" : !card && r->size > MSMapDl::space() ? "Needs a card" : nullptr, get_cb, (void*)(intptr_t)ix[j]);
  }
  if (!k) kit_caption(pk_list, "No map with that name");
  else if (k == MAX_ROWS) kit_caption(pk_list, "Type a name to find others");
}
static uint32_t sig_now() {
  char cur[40]; bool c; map_pack_now(cur, sizeof(cur), c); uint32_t h = 2166136261u;
  for (const char* p = cur; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
  for (const char* p = pk_q; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
  return (h ^ (MSMapLib::version() * 8 + pk_tab) ^ ((uint32_t)MSMapDl::state() << 24) ^ ((uint32_t)MSMapDl::count() << 12) ^ (MSWifi::connected() ? 0x80000000u : 0) ^ (MSMapLib::scanning() ? 0x40000000u : 0)) | 1;
}
static void tick() {
  bool w = MSMapDl::state() != MSMapDl::IDLE;
  if (w) {
    char t[80]; int p = MSMapDl::progress(); const char* w0 = MSMapDl::stateText(); if (!strncmp(w0, "Downloading ", 12)) w0 += 12;
    snprintf(t, sizeof(t), MSMapDl::state() == MSMapDl::LISTING ? "Loading the list" : "%s, %d%%", w0, p);
    if (ga_on() && MSMapDl::state() == MSMapDl::TO_CARD) { char u[64]; strlcpy(u, t, sizeof(u)); snprintf(t, sizeof(t), "%d of %d: %s", MSMapDl::count() - ga_left(nullptr) + 1, MSMapDl::count(), u); }
    lbl_set(pk_text, t); kit_progress_set(pk_bar, p); lv_obj_remove_flag(pk_work, LV_OBJ_FLAG_HIDDEN);
  } else lv_obj_add_flag(pk_work, LV_OBJ_FLAG_HIDDEN);
  int top = 60 + (w ? 32 : 0);
  if (lv_obj_get_style_y(pk_list, 0) != top) { lv_obj_set_y(pk_list, top); lv_obj_set_height(pk_list, CH() - top); }
  char t[40]; if (pk_q[0]) snprintf(t, sizeof(t), "Search: %s", pk_q); else strcpy(t, "Map packs"); lbl_set(pk_title, t);
  uint32_t s = sig_now();
  if (s == pk_sig) return;
  pk_sig = s;
  int n = updates(); if (n) snprintf(t, sizeof(t), "Update %d", n); else strcpy(t, "Update"); kit_chips_text(pk_chips, PK_UPD, t); kit_chips_set(pk_chips, pk_tab);
  int y = lv_obj_get_scroll_y(pk_list); fill(); lv_obj_update_layout(pk_list); lv_obj_scroll_to_y(pk_list, y, LV_ANIM_OFF);
}
void packs_loop(uint32_t now) {   // from the map loop, also when another page is shown: "Update all" goes on
  static uint32_t last = 0; static bool was = false;
  if (now - last < 400) return;
  last = now;
  bool run = MSMapDl::state() == MSMapDl::TO_CARD;
  if (was && !run && ga_on()) {
    if (strstr(MSMapDl::lastResult(), "is on the card")) { ga_fail = 0; ga_at = now + 3000; }   // other jobs get the network in between
    else if (++ga_fail >= 8) { packs_get_all(false); toast("Map packs", MSMapDl::lastResult(), -1); }
    else ga_at = now + 15000UL * ga_fail;
  } else if (was && !run && MSMapDl::lastResult()[0]) { toast("Map packs", MSMapDl::lastResult(), -1); if (!strstr(MSMapDl::lastResult(), "is on the card")) pk_all = false; }
  was = run;
  if (ga_on()) { if (!run) ga_step(now); }
  else if (pk_all && !run && !MSMapLib::scanning() && !busy_now()) { int i = 0; while (i < MSMapLib::count() && !has_update(i)) i++; if (i < MSMapLib::count()) download(cat_of(MSMapLib::pack(i)->slug)); else pk_all = false; }
  if (cur_page == P_PACKS && pk_page) tick();
}
bool packs_key(uint8_t c) {
  if (cur_page != P_PACKS || !pk_page || kit_sheet_is_open()) return false;
  size_t n = strlen(pk_q);
  if (c == K_DEL || c == K_BACK) { if (!n) return false; if (c == K_BACK) pk_q[0] = 0; else pk_q[n - 1] = 0; }
  else if (c > ' ' && c < 0x7F) { if (n < sizeof(pk_q) - 1) { pk_q[n] = c; pk_q[n + 1] = 0; } if (pk_tab == PK_UPD) pk_tab = PK_GET; }
  else if (c == ' ' && n && n < sizeof(pk_q) - 1) { pk_q[n] = ' '; pk_q[n + 1] = 0; }
  else return false;
  lv_obj_scroll_to_y(pk_list, 0, LV_ANIM_OFF); tick(); return true;
}
void build_packs() {
  lv_obj_t* p = pk_page = pages[P_PACKS] = make_page(false);
  lv_obj_t* bar = kit_bar(p, SW, "Map packs", true, &pk_title);
  kit_bar_btn(bar, MSI_REFRESH, K_PLAIN, [](lv_event_t*) { MSMapLib::rescan(); get_list(); });
  static const char* const N[3] = { "On this radio", "Download", "Update 88" };
  pk_chips = kit_chips(p, SW, N, 3, pk_tab, [](int i) { pk_tab = i; if (i != PK_HERE && !pk_fetched && MSWifi::connected() && !busy_now()) get_list(); tick(); });
  lv_obj_set_pos(pk_chips, 0, 30);
  pk_work = box(p, SW, 32, C_SURF); lv_obj_set_pos(pk_work, 0, 60);
  pk_text = label(pk_work, &ms_font_11, C_TEXT, ""); lv_obj_set_size(pk_text, SW - 84, lv_font_get_line_height(&ms_font_11)); lv_label_set_long_mode(pk_text, LV_LABEL_LONG_DOT); lv_obj_set_pos(pk_text, 8, 4);
  pk_bar = kit_progress(pk_work, SW - 84, 0, C_ACCENT); lv_obj_set_pos(pk_bar, 8, 22);
  lv_obj_t* x = kit_btn(pk_work, 62, nullptr, "Cancel", K_NORMAL, [](lv_event_t*) { pk_all = false; if (ga_on()) { packs_get_all(false); return; } if (MSMapDl::state() == MSMapDl::TO_CARD) MSMapDl::cancelCard(); else toast("Map packs", "This one has to finish", -1); });
  lv_obj_set_height(x, 26); lv_obj_align(x, LV_ALIGN_RIGHT_MID, -6, 0);
  lv_obj_add_flag(pk_work, LV_OBJ_FLAG_HIDDEN);
  pk_list = scroll_list(p, SW, CH() - 60); lv_obj_set_pos(pk_list, 0, 60); pk_sig = 0;
}
void refresh_packs() { if (pk_page) { pk_sig = 0; tick(); } }
}
#endif
