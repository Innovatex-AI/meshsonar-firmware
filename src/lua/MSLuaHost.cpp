// The Lua app host: one Lua 5.4 state at a time in its own PSRAM arena, the sandbox, the time budget, and the
// non-screen libraries (app, mesh, gps, sys, store, timer, http, json, home, print). The ui library is in MSUIApps.cpp.
//
// Lua reports errors with longjmp, so the C functions here keep no C++ objects with destructors on the stack (no String,
// no File): files go through plain stdio on /spiffs, and temporary buffers come from the arena, which is freed whole
// when the app closes.
#include "MSLuaHost.h"
#include "MSApps.h"
#include "MSJson.h"
#include "MSUIPriv.h"
#include "MSCmd.h"
#include "MSUplink.h"
#include "MSWifi.h"
#include <multi_heap.h>
#include <esp_heap_caps.h>
#include <stdio.h>
#include <dirent.h>
#include <sys/stat.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

namespace MSApps {
namespace Host {

static const uint32_t LIMIT_MS = 250;        // one callback (button, timer, reply)
static const uint32_t LIMIT_START_MS = 1500; // the app's main chunk
static const int HOOK_EVERY = 500;           // VM instructions between budget checks
static const uint32_t MAX_INSTR = 3000000;   // VM instructions in one step (the time limit usually comes first)
static const int MAX_TIMERS = 8;
static const char* KILL_MSG = "the app ran too long without pausing (limit %d ms or 3 million steps)";   // lua_pushfstring: %d, not %u

// Lua runs on the UI task's 8 KB stack. Deep C-level nesting (pcall in pcall, __index chains, gsub callbacks, the
// parser on deeply nested code) would overflow it long before Lua's own call-count limit, so every function call
// (call hook) and every allocation checks the real stack pointer and stops the app while there is room to unwind.
static const size_t STACK_STOP = 2048;       // stop the app below this much free stack
static const size_t STACK_ALLOC_STOP = 1536; // refuse allocations below this (the parser has no hook)
static inline size_t stack_free_now() {
  uint8_t* base = pxTaskGetStackStart(nullptr);
  uint8_t* sp = (uint8_t*) __builtin_frame_address(0);
  return base && sp > base ? (size_t)(sp - base) : 65535;
}

struct Timer { int ref; uint32_t every, next; uint16_t id; bool repeat; };

struct State {
  void* arena; size_t arena_size; multi_heap_handle_t heap;
  lua_State* L;
  char id[11];
  bool http_ok;
  bool failed, stop_req;
  int depth;
  bool killed; uint32_t t0, limit, instr;
  uint32_t ncalls, slowest;
  size_t stack_min;            // least free stack seen inside the app
  bool stack_hit;              // stopped for the stack
  Timer timers[MAX_TIMERS]; uint16_t next_timer_id;
  int http_ref;                // callback of the request in flight
  uint32_t stats_asked;
  char home[64];
  char err[200];
};
static State* S = nullptr;     // PSRAM, allocated once

static bool ensure() {
  if (S) return true;
  S = (State*) heap_caps_calloc(1, sizeof(State), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return S != nullptr;
}

lua_State* state() { return S ? S->L : nullptr; }
bool loaded() { return S && S->L; }
bool busy() { return S && S->depth > 0; }
bool failed() { return S && S->failed; }
const char* error() { return S ? S->err : ""; }
const char* homeLine() { return S && S->L ? S->home : ""; }
size_t cap() { return S && S->heap ? S->arena_size : 0; }
size_t used() { return S && S->heap ? S->arena_size - multi_heap_free_size(S->heap) : 0; }
size_t peak() { return S && S->heap ? S->arena_size - multi_heap_minimum_free_size(S->heap) : 0; }
uint32_t calls() { return S ? S->ncalls : 0; }
uint32_t slowestMs() { return S ? S->slowest : 0; }
size_t stackMin() { return S ? S->stack_min : 0; }
void requestStop() { if (S) S->stop_req = true; }

void* alloc(size_t n) { return S && S->heap ? multi_heap_malloc(S->heap, n) : nullptr; }
void dealloc(void* p) { if (p && S && S->heap) multi_heap_free(S->heap, p); }
char* dup(const char* s, size_t n) {
  char* p = (char*) alloc(n + 1);
  if (!p) return nullptr;
  memcpy(p, s, n); p[n] = 0;
  return p;
}

// ------------------------------------------------------------------ log (print)
static char* logbuf = nullptr;    // 16 lines x 96, PSRAM
static int log_head = 0, log_n = 0;
static const int LOG_LINES = 16, LOG_W = 96;
void log(const char* line) {
  Serial.printf("APP> %s\n", line);
  if (!logbuf) logbuf = (char*) heap_caps_calloc(LOG_LINES, LOG_W, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!logbuf) return;
  strlcpy(logbuf + log_head * LOG_W, line, LOG_W);
  log_head = (log_head + 1) % LOG_LINES;
  if (log_n < LOG_LINES) log_n++;
}
int logCount() { return log_n; }
const char* logAt(int i) {   // oldest first
  if (!logbuf || i < 0 || i >= log_n) return "";
  int idx = (log_head - log_n + i + LOG_LINES) % LOG_LINES;
  return logbuf + idx * LOG_W;
}
static void log_clear() { log_head = log_n = 0; }

// ------------------------------------------------------------------ allocator, hook, protected calls
static void* l_alloc(void* ud, void* ptr, size_t osize, size_t nsize) {
  (void)ud; (void)osize;
  if (nsize == 0) { if (ptr) multi_heap_free(S->heap, ptr); return nullptr; }
  if (nsize > osize || !ptr) {
    size_t f = stack_free_now();
    if (f < S->stack_min) S->stack_min = f;
    if (f < STACK_ALLOC_STOP) { S->stack_hit = true; return nullptr; }   // becomes a memory error that unwinds
  }
  if (!ptr) return multi_heap_malloc(S->heap, nsize);
  return multi_heap_realloc(S->heap, ptr, nsize);
}

static void hook(lua_State* L, lua_Debug* ar) {
  if (ar->event == LUA_HOOKCALL || ar->event == LUA_HOOKTAILCALL) {
    size_t f = stack_free_now();
    if (f < S->stack_min) S->stack_min = f;
    if (f < STACK_STOP) { S->stack_hit = true; luaL_error(L, "calls nested too deeply for the radio's stack"); }
    return;
  }
  S->instr += HOOK_EVERY;
  if (S->killed || millis() - S->t0 > S->limit || S->instr > MAX_INSTR) {
    S->killed = true;
    luaL_error(L, KILL_MSG, (int)S->limit);
  }
}

// every call into Lua is protected, so this should never run; if it does, say why before the restart
static int panic(lua_State* L) {
  Serial.printf("APP PANIC %s\n", lua_tostring(L, -1) ? lua_tostring(L, -1) : "?");
  Serial.flush();
  return 0;
}

static int msgh(lua_State* L) {
  const char* m = lua_tostring(L, 1);
  if (!m) {
    if (luaL_callmeta(L, 1, "__tostring") && lua_type(L, -1) == LUA_TSTRING) return 1;
    lua_pushfstring(L, "error object is a %s value", luaL_typename(L, 1));
    m = lua_tostring(L, -1);
  }
  if (stack_free_now() < 3072) { Serial.printf("APP ERROR %s\n", m); return 1; }   // no traceback on a nearly full stack
  luaL_traceback(L, L, m, 1);
  Serial.printf("APP ERROR %s\n", lua_tostring(L, -1));
  lua_pop(L, 1);
  lua_pushstring(L, m);
  return 1;
}

// "main.lua:12: attempt to ..." -> "Line 12: attempt to ..."
static void set_error(int status, const char* m) {
  S->failed = true;
  if (status == LUA_ERRERR) { snprintf(S->err, sizeof(S->err), "The app nested calls (or its code) too deeply and was stopped (error while handling an error)."); return; }
  if (S->stack_hit) { snprintf(S->err, sizeof(S->err), "The app nested calls (or its code) too deeply for the radio and was stopped."); return; }
  if (status == LUA_ERRMEM) { snprintf(S->err, sizeof(S->err), "The app used all of its memory (%u KB) and was stopped.", (unsigned)(S->arena_size / 1024)); return; }
  if (!m) m = "unknown error";
  const char* p = strstr(m, "main.lua:");
  if (p == m) {
    p += 9;
    int line = atoi(p);
    while (*p >= '0' && *p <= '9') p++;
    if (*p == ':') p++;
    while (*p == ' ') p++;
    snprintf(S->err, sizeof(S->err), "Line %d: %s", line, p);
  } else {
    snprintf(S->err, sizeof(S->err), "%s", m);
  }
}

struct Tramp { int ref; Pusher push; void* ctx; };
static int tramp(lua_State* L) {
  Tramp* t = (Tramp*) lua_touserdata(L, 1);
  lua_settop(L, 0);
  if (t->ref != LUA_NOREF && t->ref != LUA_REFNIL) lua_rawgeti(L, LUA_REGISTRYINDEX, t->ref);
  int n = t->push ? t->push(L, t->ctx) : 0;
  if (lua_type(L, -n - 1) != LUA_TFUNCTION) return 0;   // nothing to call
  lua_call(L, n, 0);
  return 0;
}

static bool pcall_tramp(Tramp* t, uint32_t limit) {
  if (!S || !S->L || S->failed || S->depth > 0) return false;
  lua_State* L = S->L;
  S->depth++;
  S->killed = false; S->t0 = millis(); S->limit = limit; S->instr = 0; S->stack_hit = false;
  lua_settop(L, 0);
  lua_pushcfunction(L, msgh);
  lua_pushcfunction(L, tramp);
  lua_pushlightuserdata(L, t);
  int st = lua_pcall(L, 1, 0, 1);
  uint32_t took = millis() - S->t0;
  S->depth--;
  S->ncalls++;
  if (took > S->slowest) S->slowest = took;
  if (st != LUA_OK) {
    if (S->killed && st != LUA_ERRMEM && !S->stack_hit) {
      S->failed = true;
      snprintf(S->err, sizeof(S->err), "The app ran too long without pausing and was stopped (limit %u ms or 3 million steps in one go).", (unsigned)limit);
    } else {
      set_error(st, lua_tostring(L, -1));
    }
    lua_settop(L, 0);
    Serial.printf("APP %s stopped: %s\n", S->id, S->err);
    MSUI::app_ui_state();
    return false;
  }
  lua_settop(L, 0);
  return true;
}

bool callRef(int ref, Pusher push, void* ctx) {
  Tramp t{ ref, push, ctx };
  return pcall_tramp(&t, LIMIT_MS);
}

int ref(lua_State* L, int idx) { lua_pushvalue(L, idx); return luaL_ref(L, LUA_REGISTRYINDEX); }
void unref(lua_State* L, int r) { if (L && r != LUA_NOREF && r != LUA_REFNIL) luaL_unref(L, LUA_REGISTRYINDEX, r); }

// pcall / xpcall / coroutine.resume would catch the time-out error and let a loop go on for ever, so after a time-out
// the wrappers raise it again as soon as the protected call returns
static int rethrow_k(lua_State* L, int status, lua_KContext ctx) {
  (void)status; (void)ctx;
  if (S->killed) return luaL_error(L, KILL_MSG, (int)S->limit);
  return lua_gettop(L);
}
static int guarded(lua_State* L) {
  int n = lua_gettop(L);
  lua_pushvalue(L, lua_upvalueindex(1));
  lua_insert(L, 1);
  lua_callk(L, n, LUA_MULTRET, 0, rethrow_k);
  return rethrow_k(L, LUA_OK, 0);
}
static void wrap_guarded(lua_State* L, int tbl, const char* name) {
  lua_getfield(L, tbl, name);
  lua_pushcclosure(L, guarded, 1);
  lua_setfield(L, tbl, name);
}

// string patterns run in C where the hook cannot stop them: refuse texts long enough to block the radio
static int pattern_cost_guard(lua_State* L, bool find) {
  size_t n, pl;
  luaL_checklstring(L, 1, &n);
  const char* p = luaL_checklstring(L, 2, &pl);
  if (find && lua_toboolean(L, 4)) return 0;   // plain find
  bool anchored = pl > 0 && p[0] == '^';
  int q = 0;
  for (size_t i = 0; i < pl; i++) {
    char c = p[i];
    if (c == '%') { i++; continue; }
    if (c == '[') { i++; if (i < pl && p[i] == '^') i++; if (i < pl && p[i] == ']') i++; while (i < pl && p[i] != ']') { if (p[i] == '%') i++; i++; } continue; }
    if (c == '*' || c == '+' || c == '-' || c == '?') {
      bool last = (i + 1 >= pl) || (i + 2 == pl && (p[i + 1] == '$' || p[i + 1] == ')')) || (i + 1 < pl && p[i + 1] == ')' && i + 2 >= pl);
      if (!last) q++;
    }
  }
  double cost = anchored ? 1 : (double)n;
  for (int k = 0; k < q; k++) cost *= (double)n;
  if (cost > 1e7) return luaL_error(L, "pattern too slow for a %d-character text: use a shorter text or a simpler pattern", (int)n);
  return 0;
}
static int pat_call(lua_State* L, bool find) {
  pattern_cost_guard(L, find);
  int n = lua_gettop(L);
  lua_pushvalue(L, lua_upvalueindex(1));
  lua_insert(L, 1);
  lua_call(L, n, LUA_MULTRET);
  return lua_gettop(L);
}
static int pat_find(lua_State* L) { return pat_call(L, true); }
static int pat_other(lua_State* L) { return pat_call(L, false); }
static void wrap_pattern(lua_State* L, int tbl, const char* name, bool find) {
  lua_getfield(L, tbl, name);
  lua_pushcclosure(L, find ? pat_find : pat_other, 1);
  lua_setfield(L, tbl, name);
}

// load: text only, from a string only
static int l_load(lua_State* L) {
  size_t n;
  const char* s = luaL_checklstring(L, 1, &n);
  const char* name = luaL_optstring(L, 2, "=load");
  int st = luaL_loadbufferx(L, s, n, name, "t");
  if (st != LUA_OK) { lua_pushnil(L); lua_insert(L, -2); return 2; }
  if (!lua_isnoneornil(L, 4)) { lua_pushvalue(L, 4); if (!lua_setupvalue(L, -2, 1)) lua_pop(L, 1); }
  return 1;
}

static int l_collect(lua_State* L) {
  const char* opt = luaL_optstring(L, 1, "collect");
  if (!strcmp(opt, "count")) { lua_pushnumber(L, used() / 1024.0); return 1; }
  if (!strcmp(opt, "collect")) { lua_gc(L, LUA_GCCOLLECT); lua_pushinteger(L, 0); return 1; }
  if (!strcmp(opt, "step")) { lua_pushboolean(L, lua_gc(L, LUA_GCSTEP, 0)); return 1; }
  if (!strcmp(opt, "isrunning")) { lua_pushboolean(L, 1); return 1; }
  return luaL_error(L, "collectgarbage(\"%s\") is not available to apps", opt);
}

static int l_print(lua_State* L) {
  char line[96]; size_t o = 0;
  int n = lua_gettop(L);
  for (int i = 1; i <= n; i++) {
    size_t l; const char* s = luaL_tolstring(L, i, &l);
    if (i > 1 && o < sizeof(line) - 1) line[o++] = ' ';
    for (size_t k = 0; k < l && o < sizeof(line) - 1; k++) line[o++] = s[k] == '\n' ? ' ' : s[k];
    lua_pop(L, 1);
  }
  line[o] = 0;
  log(line);
  return 0;
}

// ------------------------------------------------------------------ app
static int app_exit(lua_State* L) { (void)L; requestStop(); return 0; }
static int app_memory(lua_State* L) { lua_pushinteger(L, (lua_Integer)used()); lua_pushinteger(L, (lua_Integer)cap()); return 2; }

// ------------------------------------------------------------------ mesh (read only)
static const char* PTYPE[16] = { "request", "response", "text", "ack", "advert", "channel", "channel data", "anon request",
                                 "path", "trace", "multipart", "control", "type 12", "type 13", "type 14", "raw" };
static const char* ROUTE[4] = { "transport flood", "flood", "direct", "transport direct" };

static void set_num(lua_State* L, const char* k, double v) { lua_pushnumber(L, v); lua_setfield(L, -2, k); }
static void set_int(lua_State* L, const char* k, lua_Integer v) { lua_pushinteger(L, v); lua_setfield(L, -2, k); }
static void set_str(lua_State* L, const char* k, const char* v) { lua_pushstring(L, v); lua_setfield(L, -2, k); }
static void set_bool(lua_State* L, const char* k, bool v) { lua_pushboolean(L, v); lua_setfield(L, -2, k); }

static uint32_t now_epoch() { uint32_t t = rtc_clock.getCurrentTime(); return t < 1700000000UL ? 0 : t; }

static const char* ctype(uint8_t t) {
  switch (t) { case ADV_TYPE_CHAT: return "companion"; case ADV_TYPE_REPEATER: return "repeater"; case ADV_TYPE_ROOM: return "room"; case ADV_TYPE_SENSOR: return "sensor"; default: return "node"; }
}

static int mesh_self(lua_State* L) {
  NodePrefs* p = MSUI::T->prefs();
  lua_createtable(L, 0, 8);
  set_str(L, "name", p->node_name);
  set_num(L, "freq", p->freq); set_num(L, "bw", p->bw); set_int(L, "sf", p->sf); set_int(L, "cr", p->cr);
  set_int(L, "tx_power", p->tx_power_dbm); set_num(L, "airtime_factor", p->airtime_factor);
  char k[13]; MSUI::hex6(the_mesh.self_id.pub_key, k); set_str(L, "key", k);
  return 1;
}

static int mesh_contact_count(lua_State* L) { lua_pushinteger(L, the_mesh.getNumContacts()); return 1; }

static int mesh_contacts(lua_State* L) {
  int want = (int) luaL_optinteger(L, 1, 30);
  if (want < 1) want = 1; if (want > 100) want = 100;
  int n = the_mesh.getNumContacts();
  struct Slot { uint16_t idx; uint32_t mod; };
  Slot* s = n > 0 ? (Slot*) alloc(sizeof(Slot) * n) : nullptr;
  if (n > 0 && !s) return luaL_error(L, "not enough memory");
  ContactInfo c;
  int m = 0;
  for (int i = 0; i < n; i++) if (the_mesh.getContactByIdx(i, c)) { s[m].idx = i; s[m].mod = c.lastmod; m++; }
  // newest heard first: partial selection sort (want <= 100)
  int take = m < want ? m : want;
  for (int i = 0; i < take; i++) {
    int b = i;
    for (int j = i + 1; j < m; j++) if (s[j].mod > s[b].mod) b = j;
    Slot t = s[i]; s[i] = s[b]; s[b] = t;
  }
  uint32_t now = now_epoch();
  lua_createtable(L, take, 0);
  for (int i = 0; i < take; i++) {
    if (!the_mesh.getContactByIdx(s[i].idx, c)) continue;
    lua_createtable(L, 0, 9);
    set_str(L, "name", c.name);
    set_str(L, "type", ctype(c.type));
    char k[13]; MSUI::hex6(c.id.pub_key, k); set_str(L, "key", k);
    set_int(L, "heard", c.lastmod);
    if (now && c.lastmod && now >= c.lastmod) set_int(L, "age", now - c.lastmod);
    if (c.gps_lat || c.gps_lon) { set_num(L, "lat", c.gps_lat / 1e6); set_num(L, "lon", c.gps_lon / 1e6); }
    if (c.out_path_len != OUT_PATH_UNKNOWN) set_int(L, "hops", c.out_path_len & 63);
    set_bool(L, "favourite", c.isFav());
    lua_rawseti(L, -2, i + 1);
  }
  dealloc(s);
  return 1;
}

static int mesh_packets(lua_State* L) {
  int want = (int) luaL_optinteger(L, 1, 20);
  if (want < 1) want = 1; if (want > 48) want = 48;
  MSUplink::RfPkt* pk = (MSUplink::RfPkt*) alloc(sizeof(MSUplink::RfPkt) * 48);
  if (!pk) return luaL_error(L, "not enough memory");
  int n = MSUplink::recentPackets(pk, 48);
  if (n > want) n = want;
  lua_createtable(L, n, 0);
  for (int i = 0; i < n; i++) {
    const MSUplink::RfPkt& p = pk[i];
    lua_createtable(L, 0, 10);
    set_int(L, "time", p.ts >= 1700000000UL ? p.ts : 0);
    set_int(L, "age", (millis() - p.ms) / 1000);   // from the radio's uptime clock: right even before the time is set
    set_int(L, "ms", p.ms);
    set_num(L, "snr", p.snr4 / 4.0);
    set_int(L, "rssi", p.rssi);
    set_int(L, "len", p.len);
    if (p.len >= 2) {
      uint8_t hdr = p.raw[0];
      int route = hdr & 3, type = (hdr >> 2) & 15;
      set_int(L, "type", type);
      set_str(L, "kind", PTYPE[type]);
      set_str(L, "route", ROUTE[route]);
      int o = (route == 0 || route == 3) ? 5 : 1;
      if (o < p.len) {
        int hsz = (p.raw[o] >> 6) + 1, hops = p.raw[o] & 63;
        set_int(L, "hops", hops);
        if (hops && o + hsz * hops < (int)sizeof(p.raw)) set_int(L, "last_hop", p.raw[o + 1 + hsz * (hops - 1)]);
      }
    }
    lua_rawseti(L, -2, i + 1);
  }
  dealloc(pk);
  return 1;
}

static int mesh_packets_seen(lua_State* L) { lua_pushinteger(L, MSUplink::packetsSeen()); return 1; }
static int mesh_logging(lua_State* L) { lua_pushboolean(L, MSUplink::captureOn()); return 1; }
static int mesh_repeaters_heard(lua_State* L) { lua_pushinteger(L, MSUplink::uniqueLastHops((int) luaL_optinteger(L, 1, 3600))); return 1; }

static int mesh_hourly(lua_State* L) {
  uint16_t h[24];
  MSUplink::hourly(h);
  lua_createtable(L, 24, 0);
  for (int i = 0; i < 24; i++) { lua_pushinteger(L, h[i]); lua_rawseti(L, -2, i + 1); }
  return 1;
}

static int mesh_stats(lua_State* L) {
  if (millis() - S->stats_asked > 5000) { S->stats_asked = millis(); MSCmd::stats(1); MSCmd::stats(2); }   // local companion query, no radio TX
  const MSCmd::Reply* r = MSCmd::lastRadio();
  const MSCmd::Reply* p = MSCmd::lastPackets();
  if (!r && !p) { lua_pushnil(L); return 1; }
  lua_createtable(L, 0, 16);
  set_int(L, "uptime", millis() / 1000);
  if (r) {
    set_int(L, "noise_floor", r->noise_floor); set_int(L, "rssi", r->last_rssi); set_num(L, "snr", r->last_snr4 / 4.0);
    set_int(L, "tx_air_s", r->air_tx_s); set_int(L, "rx_air_s", r->air_rx_s);
    set_int(L, "radio_age", (millis() - r->at_ms) / 1000);
  }
  if (p) {
    set_int(L, "recv", p->pk_recv); set_int(L, "sent", p->pk_sent);
    set_int(L, "recv_flood", p->pk_recv_flood); set_int(L, "recv_direct", p->pk_recv_direct);
    set_int(L, "sent_flood", p->pk_sent_flood); set_int(L, "sent_direct", p->pk_sent_direct);
    set_int(L, "recv_errors", p->pk_recv_err);
    set_int(L, "packets_age", (millis() - p->at_ms) / 1000);
  }
  return 1;
}

static int mesh_uplink(lua_State* L) {
  MSUplink::Stats st; MSUplink::getStats(st);
  lua_createtable(L, 0, 10);
  set_str(L, "state", MSUplink::stateText());
  set_bool(L, "sharing", MSUplink::shareOn());
  set_bool(L, "connected", st.mqtt_connected);
  set_int(L, "heard_total", st.heard_total); set_int(L, "heard_hour", st.heard_hour);
  set_int(L, "sent_total", st.sent_total); set_int(L, "sent_hour", st.sent_hour);
  set_int(L, "to_upload", st.pending_old);
  set_num(L, "best_snr", st.best_snr4 / 4.0);
  set_str(L, "iata", MSUplink::iata());
  return 1;
}

// ------------------------------------------------------------------ gps
static int gps_position(lua_State* L) {
  double lat, lon;
  if (!MSUI::my_position(lat, lon)) { lua_pushnil(L); return 1; }
  lua_pushnumber(L, lat); lua_pushnumber(L, lon);
  return 2;
}
static int gps_info(lua_State* L) {
  LocationProvider* lp = MSUI::T->sensors() ? MSUI::T->sensors()->getLocationProvider() : nullptr;
  lua_createtable(L, 0, 6);
  set_bool(L, "enabled", MSUI::T->prefs()->gps_enabled);
  bool v = lp && lp->isValid();
  set_bool(L, "valid", v);
  if (lp) set_int(L, "sats", lp->satellitesCount());
  if (v) { set_num(L, "lat", lp->getLatitude() / 1e6); set_num(L, "lon", lp->getLongitude() / 1e6); set_num(L, "alt", lp->getAltitude() / 1000.0); }
  return 1;
}

// ------------------------------------------------------------------ sys
static int sys_millis(lua_State* L) { lua_pushinteger(L, millis()); return 1; }
static int sys_time(lua_State* L) { lua_pushinteger(L, now_epoch()); return 1; }
static int sys_clock(lua_State* L) {
  char b[12]; MSUI::fmt_clock(b, sizeof(b), (uint32_t) luaL_optinteger(L, 1, now_epoch()));
  lua_pushstring(L, b); return 1;
}
static int sys_date(lua_State* L) {
  uint32_t t = (uint32_t) luaL_optinteger(L, 1, now_epoch());
  if (t < 1700000000UL) { lua_pushstring(L, "----------"); return 1; }
  time_t tt = t; struct tm lt; localtime_r(&tt, &lt);
  char b[24]; snprintf(b, sizeof(b), "%04d-%02d-%02d %02d:%02d", lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday, lt.tm_hour, lt.tm_min);
  lua_pushstring(L, b); return 1;
}
static int sys_battery(lua_State* L) {
  int mv = MSUI::T->board()->getBattMilliVolts();
  int p = (mv - 3300) * 100 / (4150 - 3300); p = p < 0 ? 0 : p > 100 ? 100 : p;
  lua_pushinteger(L, mv); lua_pushinteger(L, p); return 2;
}
static int sys_wifi(lua_State* L) {
  bool c = MSWifi::connected();
  lua_pushboolean(L, c);
  if (c) { lua_pushstring(L, MSWifi::ssid()); return 2; }
  return 1;
}
static int sys_firmware(lua_State* L) { lua_pushstring(L, MS_FW_VERSION); return 1; }
static int sys_uptime(lua_State* L) { lua_pushinteger(L, millis() / 1000); return 1; }

// ------------------------------------------------------------------ store: /apps/<id>/s.<name>, 8 values of 2 KB
static const int STORE_MAX = 8;
static const size_t STORE_VAL_MAX = 2048;
static bool good_name(const char* s) {
  size_t n = strlen(s);
  if (n < 1 || n > 10) return false;
  for (size_t i = 0; i < n; i++) { char c = s[i]; if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return false; }
  return true;
}
static void store_path(char* out, size_t n, const char* name) { snprintf(out, n, "/spiffs/apps/%s/s.%s", S->id, name); }

// names of this app's values (into names[STORE_MAX][11]); returns how many
static int store_names(char (*names)[11]) {
  char pre[24]; int pl = snprintf(pre, sizeof(pre), "apps/%s/s.", S->id);
  int n = 0;
  DIR* d = opendir("/spiffs");
  if (!d) return 0;
  struct dirent* e;
  while ((e = readdir(d)) && n < STORE_MAX + 4) {
    const char* nm = e->d_name; if (*nm == '/') nm++;
    if (strncmp(nm, pre, pl) == 0 && strlen(nm + pl) <= 10) { if (n < STORE_MAX) strlcpy(names[n], nm + pl, 11); n++; }
  }
  closedir(d);
  return n;
}

static int store_get(lua_State* L) {
  const char* name = luaL_checkstring(L, 1);
  if (!good_name(name)) return luaL_error(L, "store names are 1-10 characters a-z, 0-9 or _");
  char path[48]; store_path(path, sizeof(path), name);
  char* buf = (char*) alloc(STORE_VAL_MAX + 1);
  if (!buf) return luaL_error(L, "not enough memory");
  FILE* f = fopen(path, "rb");
  size_t n = 0;
  if (f) { n = fread(buf, 1, STORE_VAL_MAX, f); fclose(f); }
  if (f) lua_pushlstring(L, buf, n); else lua_pushnil(L);
  dealloc(buf);
  return 1;
}

static int store_set(lua_State* L) {
  const char* name = luaL_checkstring(L, 1);
  if (!good_name(name)) return luaL_error(L, "store names are 1-10 characters a-z, 0-9 or _");
  char path[48]; store_path(path, sizeof(path), name);
  if (lua_isnoneornil(L, 2)) { ::remove(path); lua_pushboolean(L, 1); return 1; }
  size_t n; const char* v = luaL_tolstring(L, 2, &n);
  if (n > STORE_VAL_MAX) return luaL_error(L, "store values are at most %d bytes", (int)STORE_VAL_MAX);
  struct stat st;
  if (stat(path, &st) != 0) {
    char names[STORE_MAX][11];
    if (store_names(names) >= STORE_MAX) { lua_pushboolean(L, 0); lua_pushfstring(L, "an app can keep at most %d values", STORE_MAX); return 2; }
  }
  FILE* f = fopen(path, "wb");
  size_t w = f ? fwrite(v, 1, n, f) : 0;
  if (f) fclose(f);
  if (!f || w != n) { ::remove(path); lua_pushboolean(L, 0); lua_pushliteral(L, "could not save (flash full?)"); return 2; }
  lua_pushboolean(L, 1);
  return 1;
}

static int store_remove(lua_State* L) {
  const char* name = luaL_checkstring(L, 1);
  if (!good_name(name)) return luaL_error(L, "store names are 1-10 characters a-z, 0-9 or _");
  char path[48]; store_path(path, sizeof(path), name);
  ::remove(path);
  return 0;
}

static int store_list(lua_State* L) {
  char names[STORE_MAX][11];
  int n = store_names(names);
  if (n > STORE_MAX) n = STORE_MAX;
  lua_createtable(L, n, 0);
  for (int i = 0; i < n; i++) { lua_pushstring(L, names[i]); lua_rawseti(L, -2, i + 1); }
  return 1;
}

// ------------------------------------------------------------------ timer
static int add_timer(lua_State* L, bool repeat) {
  lua_Integer ms = luaL_checkinteger(L, 1);
  luaL_checktype(L, 2, LUA_TFUNCTION);
  if (ms < 100) ms = 100;
  if (ms > 86400000) ms = 86400000;
  int slot = -1;
  for (int i = 0; i < MAX_TIMERS; i++) if (S->timers[i].ref == LUA_NOREF) { slot = i; break; }
  if (slot < 0) return luaL_error(L, "an app can have at most %d timers", MAX_TIMERS);
  Timer& t = S->timers[slot];
  t.ref = ref(L, 2);
  t.every = (uint32_t) ms; t.next = millis() + (uint32_t) ms; t.repeat = repeat;
  t.id = ++S->next_timer_id; if (!t.id) t.id = ++S->next_timer_id;
  lua_pushinteger(L, t.id);
  return 1;
}
static int timer_every(lua_State* L) { return add_timer(L, true); }
static int timer_after(lua_State* L) { return add_timer(L, false); }
static int timer_cancel(lua_State* L) {
  lua_Integer id = luaL_checkinteger(L, 1);
  for (int i = 0; i < MAX_TIMERS; i++) if (S->timers[i].ref != LUA_NOREF && S->timers[i].id == id) { unref(L, S->timers[i].ref); S->timers[i].ref = LUA_NOREF; }
  return 0;
}

// ------------------------------------------------------------------ http
static const size_t HTTP_MAX = 16 * 1024;
static int http_get(lua_State* L) {
  const char* url = luaL_checkstring(L, 1);
  luaL_checktype(L, 2, LUA_TFUNCTION);
  if (!S->http_ok) return luaL_error(L, "this app has no web permission (app.json \"permissions\": {\"http\": true})");
  if (strncmp(url, "https://", 8) && strncmp(url, "http://", 7)) return luaL_error(L, "http.get needs an http:// or https:// address");
  if (strlen(url) > 190) return luaL_error(L, "address too long");
  if (S->http_ref != LUA_NOREF) { lua_pushboolean(L, 0); lua_pushstring(L, "a request is already running"); return 2; }
  if (!MSWifi::connected()) { lua_pushboolean(L, 0); lua_pushstring(L, "Wi-Fi is not connected"); return 2; }
  char err[80];
  if (!Net::start(url, HTTP_MAX, Net::APP, err, sizeof(err))) { lua_pushboolean(L, 0); lua_pushstring(L, err); return 2; }
  S->http_ref = ref(L, 2);
  lua_pushboolean(L, 1);
  return 1;
}

struct HttpCtx { int status; const char* body; size_t len; const char* err; };
static int push_http(lua_State* L, void* c) {
  HttpCtx* h = (HttpCtx*) c;
  lua_pushinteger(L, h->status);
  if (h->body) lua_pushlstring(L, h->body, h->len); else lua_pushnil(L);
  if (h->err && *h->err) lua_pushstring(L, h->err); else lua_pushnil(L);
  return 3;
}
void httpDone(int status, char* body, size_t len, const char* err) {
  if (!S || !S->L || S->http_ref == LUA_NOREF) { if (body) heap_caps_free(body); return; }
  int r = S->http_ref;
  S->http_ref = LUA_NOREF;
  HttpCtx h{ status, body, len, err };
  callRef(r, push_http, &h);
  if (body) heap_caps_free(body);
  if (S->L && !S->failed) luaL_unref(S->L, LUA_REGISTRYINDEX, r);   // safe outside a call: the slot already exists
}

// ------------------------------------------------------------------ home
static int home_set(lua_State* L) {
  const char* t = luaL_optstring(L, 1, "");
  strlcpy(S->home, t, sizeof(S->home));
  for (char* p = S->home; *p; p++) if (*p == '\n') *p = ' ';
  return 0;
}
static int home_clear(lua_State* L) { (void)L; S->home[0] = 0; return 0; }

// ------------------------------------------------------------------ setup
static int setup(lua_State* L) {
  const char* app_name = (const char*) lua_touserdata(L, 1);
  const char* app_ver = (const char*) lua_touserdata(L, 2);
  lua_settop(L, 0);
  luaL_requiref(L, LUA_GNAME, luaopen_base, 1); lua_pop(L, 1);
  luaL_requiref(L, LUA_TABLIBNAME, luaopen_table, 1); lua_pop(L, 1);
  luaL_requiref(L, LUA_STRLIBNAME, luaopen_string, 1); lua_pop(L, 1);
  luaL_requiref(L, LUA_MATHLIBNAME, luaopen_math, 1); lua_pop(L, 1);
  luaL_requiref(L, LUA_UTF8LIBNAME, luaopen_utf8, 1); lua_pop(L, 1);
  luaL_requiref(L, LUA_COLIBNAME, luaopen_coroutine, 1); lua_pop(L, 1);

  lua_pushglobaltable(L);
  int g = lua_gettop(L);
  // no files, no bytecode
  lua_pushnil(L); lua_setfield(L, g, "dofile");
  lua_pushnil(L); lua_setfield(L, g, "loadfile");
  lua_pushcfunction(L, l_load); lua_setfield(L, g, "load");
  lua_pushcfunction(L, l_collect); lua_setfield(L, g, "collectgarbage");
  lua_pushcfunction(L, l_print); lua_setfield(L, g, "print");
  wrap_guarded(L, g, "pcall");
  wrap_guarded(L, g, "xpcall");
  lua_getfield(L, g, "coroutine"); { int co = lua_gettop(L); wrap_guarded(L, co, "resume"); } lua_pop(L, 1);
  lua_getfield(L, g, "string");
  { int st = lua_gettop(L);
    lua_pushnil(L); lua_setfield(L, st, "dump");
    wrap_pattern(L, st, "find", true); wrap_pattern(L, st, "match", false);
    wrap_pattern(L, st, "gmatch", false); wrap_pattern(L, st, "gsub", false); }
  lua_pop(L, 1);

  static const luaL_Reg app_f[] = { { "exit", app_exit }, { "memory", app_memory }, { nullptr, nullptr } };
  luaL_newlib(L, app_f);
  set_str(L, "id", S->id); set_str(L, "name", app_name); set_str(L, "version", app_ver);
  lua_setfield(L, g, "app");

  static const luaL_Reg mesh_f[] = { { "self", mesh_self }, { "contacts", mesh_contacts }, { "contact_count", mesh_contact_count },
    { "packets", mesh_packets }, { "packets_seen", mesh_packets_seen }, { "logging", mesh_logging }, { "repeaters_heard", mesh_repeaters_heard },
    { "hourly", mesh_hourly }, { "stats", mesh_stats }, { "uplink", mesh_uplink }, { nullptr, nullptr } };
  luaL_newlib(L, mesh_f); lua_setfield(L, g, "mesh");
  static const luaL_Reg gps_f[] = { { "position", gps_position }, { "info", gps_info }, { nullptr, nullptr } };
  luaL_newlib(L, gps_f); lua_setfield(L, g, "gps");
  static const luaL_Reg sys_f[] = { { "millis", sys_millis }, { "time", sys_time }, { "clock", sys_clock }, { "date", sys_date },
    { "battery", sys_battery }, { "wifi", sys_wifi }, { "firmware", sys_firmware }, { "uptime", sys_uptime }, { nullptr, nullptr } };
  luaL_newlib(L, sys_f); lua_setfield(L, g, "sys");
  static const luaL_Reg store_f[] = { { "get", store_get }, { "set", store_set }, { "remove", store_remove }, { "list", store_list }, { nullptr, nullptr } };
  luaL_newlib(L, store_f); lua_setfield(L, g, "store");
  static const luaL_Reg timer_f[] = { { "every", timer_every }, { "after", timer_after }, { "cancel", timer_cancel }, { nullptr, nullptr } };
  luaL_newlib(L, timer_f); lua_setfield(L, g, "timer");
  static const luaL_Reg http_f[] = { { "get", http_get }, { nullptr, nullptr } };
  luaL_newlib(L, http_f); lua_setfield(L, g, "http");
  static const luaL_Reg json_f[] = { { "decode", MSJson::luaDecode }, { "encode", MSJson::luaEncode }, { nullptr, nullptr } };
  luaL_newlib(L, json_f); lua_setfield(L, g, "json");
  static const luaL_Reg home_f[] = { { "set", home_set }, { "clear", home_clear }, { nullptr, nullptr } };
  luaL_newlib(L, home_f); lua_setfield(L, g, "home");

  MSUI::app_ui_open(L);   // leaves the ui table on the stack
  lua_setfield(L, g, "ui");
  lua_settop(L, 0);
  return 0;
}

struct Chunk { const char* src; size_t n; };
static int push_chunk(lua_State* L, void* c) {
  Chunk* k = (Chunk*) c;
  int st = luaL_loadbufferx(L, k->src, k->n, "=main.lua", "t");
  if (st == LUA_ERRERR) luaL_error(L, "the code is nested too deeply to compile on the radio");
  if (st != LUA_OK) lua_error(L);   // syntax error: message is "main.lua:N: ..."
  return 0;
}

struct NamedCall { const char* name; };
static int push_global(lua_State* L, void* c) { lua_getglobal(L, ((NamedCall*)c)->name); return 0; }

bool start(const char* id, const char* src, size_t n, size_t arena_bytes, bool http_allowed, char* err, size_t errcap) {
  if (!ensure()) { snprintf(err, errcap, "Not enough memory to start apps."); return false; }
  unload();
  memset(S, 0, sizeof(State));
  for (int i = 0; i < MAX_TIMERS; i++) S->timers[i].ref = LUA_NOREF;
  S->http_ref = LUA_NOREF;
  strlcpy(S->id, id, sizeof(S->id));
  S->http_ok = http_allowed;
  log_clear();
  size_t big = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM);
  if (big < arena_bytes + 24 * 1024) {
    snprintf(S->err, sizeof(S->err), "Not enough free memory to start this app now (it needs %u KB, %u KB free).", (unsigned)(arena_bytes / 1024), (unsigned)(big / 1024));
    S->failed = true; strlcpy(err, S->err, errcap); return false;
  }
  S->arena = heap_caps_malloc(arena_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!S->arena) { snprintf(S->err, sizeof(S->err), "Not enough free memory to start this app now."); S->failed = true; strlcpy(err, S->err, errcap); return false; }
  S->arena_size = arena_bytes;
  S->heap = multi_heap_register(S->arena, arena_bytes);
  if (!S->heap) { heap_caps_free(S->arena); S->arena = nullptr; snprintf(S->err, sizeof(S->err), "Could not set up the app's memory."); S->failed = true; strlcpy(err, S->err, errcap); return false; }
  S->arena_size = multi_heap_free_size(S->heap);   // what the app really has
  S->L = lua_newstate(l_alloc, nullptr);
  if (!S->L) { unload(); S->failed = true; snprintf(S->err, sizeof(S->err), "The app's memory is too small to start Lua."); strlcpy(err, S->err, errcap); return false; }
  lua_atpanic(S->L, panic);
  S->stack_min = 65535;
  lua_sethook(S->L, hook, LUA_MASKCOUNT | LUA_MASKCALL, HOOK_EVERY);
  lua_gc(S->L, LUA_GCINC, 120, 200, 0);   // collect early: the arena is small (a full arena also forces a collection)
  const MSApps::Info* inf = MSApps::find(id);
  // libraries (protected: a too-small arena reports instead of panicking)
  lua_pushcfunction(S->L, setup);
  lua_pushlightuserdata(S->L, (void*)(inf ? inf->name : id));
  lua_pushlightuserdata(S->L, (void*)(inf ? inf->version : ""));
  S->killed = false; S->t0 = millis(); S->limit = LIMIT_START_MS;
  int st = lua_pcall(S->L, 2, 0, 0);
  if (st != LUA_OK) {
    set_error(st, lua_tostring(S->L, -1));
    strlcpy(err, S->err, errcap);
    unload(); S->failed = true;
    return false;
  }
  MSUI::app_ui_state();
  Chunk k{ src, n };
  Tramp t{ LUA_NOREF, push_chunk, &k };
  if (!pcall_tramp(&t, LIMIT_START_MS)) { strlcpy(err, S->err, errcap); return false; }
  lua_gc(S->L, LUA_GCCOLLECT);
  Serial.printf("APP %s started: %u of %u bytes used\n", S->id, (unsigned)used(), (unsigned)S->arena_size);
  return true;
}

void unload() {
  if (!S) return;
  bool had = S->L || S->arena;
  if (S->L) {
    if (!S->failed) { NamedCall c{ "on_close" }; Tramp t{ LUA_NOREF, push_global, &c }; pcall_tramp(&t, LIMIT_MS); }
    MSUI::app_ui_reset();
    Net::cancel(Net::APP);
    lua_close(S->L);
    S->L = nullptr;
  } else {
    MSUI::app_ui_reset();
  }
  if (S->arena) { heap_caps_free(S->arena); S->arena = nullptr; }
  S->heap = nullptr;
  S->home[0] = 0;
  S->http_ref = LUA_NOREF;
  for (int i = 0; i < MAX_TIMERS; i++) S->timers[i].ref = LUA_NOREF;
  S->depth = 0;
  if (had) { Serial.printf("APP %s unloaded\n", S->id); MSUI::app_ui_state(); }
}

void tick() {
  if (!S) return;
  if (S->L && S->failed && S->depth == 0) {   // error during a call: free everything, keep the message
    char keep[sizeof(S->err)]; strlcpy(keep, S->err, sizeof(keep));
    unload();
    S->failed = true; strlcpy(S->err, keep, sizeof(S->err));
    MSUI::app_ui_state();
    return;
  }
  if (S->L && S->stop_req && S->depth == 0) { S->stop_req = false; unload(); return; }
  if (!S->L || S->failed) return;
  uint32_t now = millis();
  for (int i = 0; i < MAX_TIMERS && S->L && !S->failed; i++) {
    Timer& t = S->timers[i];
    if (t.ref == LUA_NOREF || (int32_t)(now - t.next) < 0) continue;
    int r = t.ref;
    if (t.repeat) { t.next += t.every; if ((int32_t)(now - t.next) > 0) t.next = now + t.every; }   // no burst after a stall
    else t.ref = LUA_NOREF;
    callRef(r, nullptr, nullptr);
    if (!t.repeat && S->L && !S->failed) luaL_unref(S->L, LUA_REGISTRYINDEX, r);
  }
}

}  // namespace Host
}  // namespace MSApps
