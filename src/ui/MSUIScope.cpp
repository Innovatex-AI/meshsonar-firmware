// Flood scope pickers: the radio's default scope (Settings > Flood scope) and a channel's own scope (channel menu).
// Rows: the choices that need no name, the names this radio knows (the current ones and the last region search), "Type a
// name..." and "Find regions nearby" (MSScopes region discovery; the picker opens again with the results when done).
#include "MSUIPriv.h"
#include "MSScopes.h"
#include <esp_heap_caps.h>

namespace MSUI {

static const int PK_MAX = 24;
static char (*pk_txt)[48] = nullptr;   // PK_MAX rows, PSRAM (made on first use)
static const char* pk_rows[PK_MAX];
enum RowKind : uint8_t { RK_DEFAULT, RK_NONE, RK_NAME, RK_TYPE, RK_FIND };
static uint8_t pk_kind[PK_MAX];
static int pk_n = 0;
static int pk_slot = -1;            // -1: the radio's default scope; else the channel slot
static lv_timer_t* pk_wait = nullptr;

static void add_row(RowKind k, const char* t) {
  if (!pk_txt || pk_n >= PK_MAX) return;
  snprintf(pk_txt[pk_n], 48, "%s", t);
  pk_rows[pk_n] = pk_txt[pk_n]; pk_kind[pk_n] = k; pk_n++;
}
static void add_name(const char* c) {
  if (!c || !*c) return;
  for (int i = 0; i < pk_n; i++) if (pk_kind[i] == RK_NAME && strcmp(pk_txt[i], c) == 0) return;
  add_row(RK_NAME, c);
}

static bool slot_channel(int slot, ChannelDetails& d) { return slot >= 0 && slot < MAX_GROUP_CHANNELS && the_mesh.getChannel(slot, d) && d.name[0]; }

static void apply(int kind, const char* name) {
  char b[64];
  if (pk_slot < 0) {
    bool ok = MSScopes::setDefault(kind == RK_NONE ? "" : name);
    if (!ok) { toast("Flood scope", "Not a region name: letters, digits, - _ . (up to 29)", -1); return; }
    toast("Flood scope", kind == RK_NONE ? "None: floods go to every repeater" : "Floods from this radio now carry this region's scope", -1);
  } else {
    ChannelDetails d;
    if (!slot_channel(pk_slot, d)) return;
    MSScopes::Mode m = kind == RK_DEFAULT ? MSScopes::CH_DEFAULT : kind == RK_NONE ? MSScopes::CH_NONE : MSScopes::CH_NAMED;
    if (!MSScopes::setChannelScope(d.channel.secret, m, name)) { toast("Channel scope", "Not a region name: letters, digits, - _ . (up to 29)", -1); return; }
    toast(d.name, MSScopes::describe(m, name, b, sizeof(b)), -1);
  }
  list_dirty = true;
  refresh_page(cur_page, false);
  refresh_soon();
}

static void typed_done(const char* t) { if (t && *t) apply(RK_NAME, t); }

static void open_picker();
static void wait_tick(lv_timer_t* t) {
  if (MSScopes::scanning()) return;
  lv_timer_delete(t); pk_wait = nullptr;
  const MSScope::List* f = MSScopes::found();
  char b[80]; MSScopes::scanStatus(b, sizeof(b));
  toast("Regions nearby", b, -1);
  if (f && f->n) open_picker();
}

static void picked(int i) {
  if (i < 0 || i >= pk_n) return;
  switch (pk_kind[i]) {
    case RK_DEFAULT: case RK_NONE: apply(pk_kind[i], ""); break;
    case RK_NAME: apply(RK_NAME, pk_txt[i]); break;
    case RK_TYPE: promptText("Region name, like #ohio (letters, digits, - _ .)", "#", typed_done); break;
    case RK_FIND:
      if (!MSScopes::scanStart()) { toast("Regions nearby", "A search is already running", -1); break; }
      toast("Regions nearby", "Asking the repeaters in range (up to a minute)...", -1);
      if (!pk_wait) pk_wait = lv_timer_create(wait_tick, 1000, nullptr);
      break;
  }
}

static void open_picker() {
  if (!pk_txt) pk_txt = (char (*)[48]) heap_caps_calloc(PK_MAX, 48, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!pk_txt) return;
  pk_n = 0;
  int current = -1;
  char cur[34] = "", def[34] = "", b[64];
  MSScopes::defaultScope(def, sizeof(def));
  const char* title = "Flood scope (all floods)";
  if (pk_slot < 0) {
    add_row(RK_NONE, "None: every repeater passes floods on");
    if (!def[0]) current = 0;
    if (def[0]) { add_name(def); current = pk_n - 1; }
  } else {
    ChannelDetails d;
    if (!slot_channel(pk_slot, d)) return;
    static char ttl[48]; snprintf(ttl, sizeof(ttl), "Scope for %s", d.name); title = ttl;
    MSScopes::Mode m = MSScopes::channelScope(d.channel.secret, cur, sizeof(cur));
    snprintf(b, sizeof(b), "Radio default (%s)", def[0] ? def : "none"); add_row(RK_DEFAULT, b);
    add_row(RK_NONE, "None: every repeater passes it on");
    current = m == MSScopes::CH_DEFAULT ? 0 : m == MSScopes::CH_NONE ? 1 : -1;
    if (m == MSScopes::CH_NAMED) { add_name(cur); current = pk_n - 1; }
    if (def[0]) add_name(def);
  }
  const MSScope::List* f = MSScopes::found();
  if (f) for (int i = 0; i < f->n; i++) add_name(f->name[i]);
  add_row(RK_TYPE, LV_SYMBOL_EDIT "  Type a region name...");
  add_row(RK_FIND, MSScopes::scanning() ? LV_SYMBOL_REFRESH "  Searching..." : LV_SYMBOL_REFRESH "  Find regions nearby");
  pickList(title, pk_rows, pk_n, current, picked);
}

void scope_pick_default() { pk_slot = -1; open_picker(); }
void scope_pick_channel(int slot) { pk_slot = slot; open_picker(); }

}  // namespace MSUI
