// Small JSON helpers (our own code). See MSJson.h.
#include "MSJson.h"
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <stdio.h>
#include <climits>   // before lua.hpp: this toolchain's C++ <limits.h> lacks LLONG_MAX, which luaconf.h needs for 64-bit integers
#include "lua.hpp"
#include "MSLuaHost.h"

namespace MSJson {

const char* ws(const char* p, const char* e) {
  while (p && p < e && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
  return p;
}

static const char* skip_str(const char* p, const char* e) {
  if (p >= e || *p != '"') return nullptr;
  for (p++; p < e; p++) {
    if (*p == '\\') { p++; continue; }
    if (*p == '"') return p + 1;
  }
  return nullptr;
}

const char* skip(const char* p, const char* e, int depth) {
  p = ws(p, e);
  if (!p || p >= e || depth > 24) return nullptr;
  char c = *p;
  if (c == '"') return skip_str(p, e);
  if (c == '{' || c == '[') {
    char close = c == '{' ? '}' : ']';
    p = ws(p + 1, e);
    if (p < e && *p == close) return p + 1;
    for (;;) {
      if (c == '{') {
        p = skip_str(ws(p, e), e); if (!p) return nullptr;
        p = ws(p, e); if (p >= e || *p != ':') return nullptr;
        p++;
      }
      p = skip(p, e, depth + 1); if (!p) return nullptr;
      p = ws(p, e); if (p >= e) return nullptr;
      if (*p == ',') { p++; continue; }
      if (*p == close) return p + 1;
      return nullptr;
    }
  }
  if (c == 't' && e - p >= 4 && !memcmp(p, "true", 4)) return p + 4;
  if (c == 'f' && e - p >= 5 && !memcmp(p, "false", 5)) return p + 5;
  if (c == 'n' && e - p >= 4 && !memcmp(p, "null", 4)) return p + 4;
  if (c == '-' || (c >= '0' && c <= '9')) {
    p++;
    while (p < e && ((*p >= '0' && *p <= '9') || *p == '.' || *p == 'e' || *p == 'E' || *p == '+' || *p == '-')) p++;
    return p;
  }
  return nullptr;
}

const char* get(const char* obj, const char* e, const char* key) {
  const char* p = ws(obj, e);
  if (!p || p >= e || *p != '{') return nullptr;
  size_t kl = strlen(key);
  p = ws(p + 1, e);
  if (p < e && *p == '}') return nullptr;
  for (;;) {
    p = ws(p, e);
    if (p >= e || *p != '"') return nullptr;
    const char* ks = p + 1;
    const char* ke = skip_str(p, e); if (!ke) return nullptr;
    bool match = (size_t)(ke - 1 - ks) == kl && !memcmp(ks, key, kl);
    p = ws(ke, e); if (p >= e || *p != ':') return nullptr;
    p = ws(p + 1, e);
    if (match) return p;
    p = skip(p, e); if (!p) return nullptr;
    p = ws(p, e); if (p >= e) return nullptr;
    if (*p == ',') { p++; continue; }
    return nullptr;
  }
}

static int hexv(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }

// decodes a JSON string starting at v ('"'); calls put(byte) for each output byte; returns past the closing quote
template <typename F> static const char* decode_str(const char* v, const char* e, F put) {
  if (!v || v >= e || *v != '"') return nullptr;
  for (const char* p = v + 1; p < e; p++) {
    char c = *p;
    if (c == '"') return p + 1;
    if (c != '\\') { put((uint8_t)c); continue; }
    if (++p >= e) return nullptr;
    switch (*p) {
      case 'n': put('\n'); break; case 't': put('\t'); break; case 'r': put('\r'); break;
      case 'b': put('\b'); break; case 'f': put('\f'); break;
      case 'u': {
        if (e - p < 5) return nullptr;
        uint32_t cp = 0;
        for (int i = 1; i <= 4; i++) { int h = hexv(p[i]); if (h < 0) return nullptr; cp = cp * 16 + h; }
        p += 4;
        if (cp >= 0xD800 && cp < 0xDC00 && e - p >= 7 && p[1] == '\\' && p[2] == 'u') {   // surrogate pair
          uint32_t lo = 0; bool ok = true;
          for (int i = 3; i <= 6; i++) { int h = hexv(p[i]); if (h < 0) { ok = false; break; } lo = lo * 16 + h; }
          if (ok && lo >= 0xDC00 && lo < 0xE000) { cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00); p += 6; }
        }
        if (cp < 0x80) put((uint8_t)cp);
        else if (cp < 0x800) { put(0xC0 | (cp >> 6)); put(0x80 | (cp & 63)); }
        else if (cp < 0x10000) { put(0xE0 | (cp >> 12)); put(0x80 | ((cp >> 6) & 63)); put(0x80 | (cp & 63)); }
        else { put(0xF0 | (cp >> 18)); put(0x80 | ((cp >> 12) & 63)); put(0x80 | ((cp >> 6) & 63)); put(0x80 | (cp & 63)); }
        break;
      }
      default: put((uint8_t)*p); break;   // \" \\ \/
    }
  }
  return nullptr;
}

bool str(const char* v, const char* e, char* out, size_t cap) {
  if (!cap) return false;
  size_t o = 0;
  const char* r = decode_str(ws(v, e), e, [&](uint8_t b) { if (o + 1 < cap) out[o++] = (char)b; });
  out[o] = 0;
  return r != nullptr;
}

bool num(const char* v, const char* e, double& out) {
  v = ws(v, e);
  if (!v || v >= e || !(*v == '-' || (*v >= '0' && *v <= '9'))) return false;
  char tmp[32]; size_t n = 0;
  while (v < e && n < sizeof(tmp) - 1 && ((*v >= '0' && *v <= '9') || *v == '.' || *v == 'e' || *v == 'E' || *v == '+' || *v == '-')) tmp[n++] = *v++;
  tmp[n] = 0;
  out = strtod(tmp, nullptr);
  return true;
}

bool boolean(const char* v, const char* e, bool& out) {
  v = ws(v, e);
  if (!v || v >= e) return false;
  if (e - v >= 4 && !memcmp(v, "true", 4)) { out = true; return true; }
  if (e - v >= 5 && !memcmp(v, "false", 5)) { out = false; return true; }
  return false;
}

const char* first(const char* arr, const char* e) {
  const char* p = ws(arr, e);
  if (!p || p >= e || *p != '[') return nullptr;
  p = ws(p + 1, e);
  if (p >= e || *p == ']') return nullptr;
  return p;
}

const char* next(const char* elem, const char* e) {
  const char* p = skip(elem, e); if (!p) return nullptr;
  p = ws(p, e);
  if (p >= e || *p != ',') return nullptr;
  return ws(p + 1, e);
}

bool getStr(const char* obj, const char* e, const char* key, char* out, size_t cap) {
  const char* v = get(obj, e, key);
  if (!v || !str(v, e, out, cap)) { if (cap) out[0] = 0; return false; }
  return true;
}
double getNum(const char* obj, const char* e, const char* key, double dflt) { double d; const char* v = get(obj, e, key); return v && num(v, e, d) ? d : dflt; }
bool getBool(const char* obj, const char* e, const char* key, bool dflt) { bool b; const char* v = get(obj, e, key); return v && boolean(v, e, b) ? b : dflt; }

// ------------------------------------------------------------------ Lua
struct Dec { lua_State* L; const char* s; const char* e; };

static const char* dec_value(Dec& d, const char* p, int depth);

static void dec_fail(Dec& d, const char* p) {
  luaL_error(d.L, "bad JSON at byte %d", (int)((p ? p : d.e) - d.s) + 1);
}

static const char* dec_string(Dec& d, const char* p) {
  luaL_Buffer b;
  luaL_buffinit(d.L, &b);
  lua_State* L = d.L;
  const char* r = decode_str(p, d.e, [&](uint8_t c) { luaL_addchar(&b, (char)c); });
  if (!r) dec_fail(d, p);
  luaL_pushresult(&b);
  (void)L;
  return r;
}

static const char* dec_value(Dec& d, const char* p, int depth) {
  MSApps::Host::budget_step(d.L);   // a big reply cannot hold the UI loop past the app's time budget
  p = ws(p, d.e);
  if (p >= d.e) dec_fail(d, p);
  if (depth > 20) luaL_error(d.L, "JSON nested too deep");
  luaL_checkstack(d.L, 4, "JSON");
  char c = *p;
  if (c == '"') return dec_string(d, p);
  if (c == '{') {
    lua_newtable(d.L);
    p = ws(p + 1, d.e);
    if (p < d.e && *p == '}') return p + 1;
    for (;;) {
      p = ws(p, d.e);
      if (p >= d.e || *p != '"') dec_fail(d, p);
      p = dec_string(d, p);
      p = ws(p, d.e);
      if (p >= d.e || *p != ':') dec_fail(d, p);
      p = dec_value(d, p + 1, depth + 1);
      lua_rawset(d.L, -3);
      p = ws(p, d.e);
      if (p < d.e && *p == ',') { p++; continue; }
      if (p < d.e && *p == '}') return p + 1;
      dec_fail(d, p);
    }
  }
  if (c == '[') {
    lua_newtable(d.L);
    p = ws(p + 1, d.e);
    if (p < d.e && *p == ']') return p + 1;
    for (lua_Integer i = 1;; i++) {
      p = dec_value(d, p, depth + 1);
      lua_rawseti(d.L, -2, i);
      p = ws(p, d.e);
      if (p < d.e && *p == ',') { p++; continue; }
      if (p < d.e && *p == ']') return p + 1;
      dec_fail(d, p);
    }
  }
  if (c == 't' && d.e - p >= 4 && !memcmp(p, "true", 4)) { lua_pushboolean(d.L, 1); return p + 4; }
  if (c == 'f' && d.e - p >= 5 && !memcmp(p, "false", 5)) { lua_pushboolean(d.L, 0); return p + 5; }
  if (c == 'n' && d.e - p >= 4 && !memcmp(p, "null", 4)) { lua_pushnil(d.L); return p + 4; }
  if (c == '-' || (c >= '0' && c <= '9')) {
    char tmp[40]; size_t n = 0; bool flt = false;
    while (p < d.e && n < sizeof(tmp) - 1 && ((*p >= '0' && *p <= '9') || *p == '.' || *p == 'e' || *p == 'E' || *p == '+' || *p == '-')) {
      if (*p == '.' || *p == 'e' || *p == 'E') flt = true;
      tmp[n++] = *p++;
    }
    tmp[n] = 0;
    if (!flt && n < 18) lua_pushinteger(d.L, (lua_Integer)strtoll(tmp, nullptr, 10));
    else lua_pushnumber(d.L, (lua_Number)strtod(tmp, nullptr));
    return p;
  }
  dec_fail(d, p);
  return nullptr;
}

int luaDecode(lua_State* L) {
  size_t n;
  const char* s = luaL_checklstring(L, 1, &n);
  Dec d{ L, s, s + n };
  const char* p = dec_value(d, s, 0);
  p = ws(p, d.e);
  if (p != d.e) dec_fail(d, p);
  return 1;
}

// json.encode builds the text in a growable buffer held by a userdata (freed by its __gc, so an error part-way through
// never leaks memory)
struct EncBuf { char* p; size_t n, cap; };

static int encbuf_gc(lua_State* L) {
  EncBuf* b = (EncBuf*)lua_touserdata(L, 1);
  void* ud; lua_Alloc f = lua_getallocf(L, &ud);
  if (b->p) f(ud, b->p, b->cap, 0);
  b->p = nullptr; b->cap = b->n = 0;
  return 0;
}

static void eb_add(lua_State* L, EncBuf* b, const char* s, size_t n) {
  if (b->n + n > b->cap) {
    size_t nc = b->cap ? b->cap * 2 : 256;
    while (nc < b->n + n) nc *= 2;
    if (nc > 64 * 1024) luaL_error(L, "json.encode: result over 64 KB");
    void* ud; lua_Alloc f = lua_getallocf(L, &ud);
    char* np = (char*)f(ud, b->p, b->cap, nc);
    if (!np) luaL_error(L, "not enough memory");
    b->p = np; b->cap = nc;
  }
  memcpy(b->p + b->n, s, n);
  b->n += n;
}
static void eb_str(lua_State* L, EncBuf* b, const char* s) { eb_add(L, b, s, strlen(s)); }
static void eb_chr(lua_State* L, EncBuf* b, char c) { eb_add(L, b, &c, 1); }

static void enc_str(lua_State* L, EncBuf* b, const char* s, size_t n) {
  eb_chr(L, b, '"');
  for (size_t i = 0; i < n; i++) {
    unsigned char c = (unsigned char)s[i];
    if (c == '"' || c == '\\') { char t[2] = { '\\', (char)c }; eb_add(L, b, t, 2); }
    else if (c == '\n') eb_str(L, b, "\\n");
    else if (c == '\r') eb_str(L, b, "\\r");
    else if (c == '\t') eb_str(L, b, "\\t");
    else if (c < 0x20) { char t[8]; snprintf(t, sizeof(t), "\\u%04x", c); eb_str(L, b, t); }
    else eb_chr(L, b, (char)c);
  }
  eb_chr(L, b, '"');
}

// encodes the value at the top of the stack and pops it
static void enc_value(lua_State* L, EncBuf* b, int depth) {
  MSApps::Host::budget_step(L);
  if (depth > 20) luaL_error(L, "json.encode: nested too deep (or a loop)");
  int t = lua_type(L, -1);
  switch (t) {
    case LUA_TNIL: eb_str(L, b, "null"); break;
    case LUA_TBOOLEAN: eb_str(L, b, lua_toboolean(L, -1) ? "true" : "false"); break;
    case LUA_TNUMBER: {
      char t2[32];
      if (lua_isinteger(L, -1)) snprintf(t2, sizeof(t2), "%lld", (long long)lua_tointeger(L, -1));
      else { double v = lua_tonumber(L, -1); if (!isfinite(v)) strcpy(t2, "null"); else snprintf(t2, sizeof(t2), "%.10g", v); }
      eb_str(L, b, t2);
      break;
    }
    case LUA_TSTRING: { size_t n; const char* s = lua_tolstring(L, -1, &n); enc_str(L, b, s, n); break; }
    case LUA_TTABLE: {
      luaL_checkstack(L, 6, "json.encode");
      lua_Integer len = (lua_Integer)lua_rawlen(L, -1);
      if (len > 0) {
        eb_chr(L, b, '[');
        for (lua_Integer i = 1; i <= len; i++) {
          if (i > 1) eb_chr(L, b, ',');
          lua_rawgeti(L, -1, i);
          enc_value(L, b, depth + 1);
        }
        eb_chr(L, b, ']');
        break;
      }
      lua_pushnil(L);
      if (!lua_next(L, -2)) { eb_str(L, b, "[]"); break; }   // empty table
      lua_pop(L, 2);
      eb_chr(L, b, '{');
      bool firstk = true;
      lua_pushnil(L);
      while (lua_next(L, -2)) {
        int kt = lua_type(L, -2);
        if (kt != LUA_TSTRING && kt != LUA_TNUMBER) { lua_pop(L, 1); continue; }
        if (!firstk) eb_chr(L, b, ',');
        firstk = false;
        lua_pushvalue(L, -2);
        size_t kn; const char* ks = lua_tolstring(L, -1, &kn);   // on the copy, so lua_next keeps its key
        enc_str(L, b, ks, kn);
        lua_pop(L, 1);
        eb_chr(L, b, ':');
        enc_value(L, b, depth + 1);
      }
      eb_chr(L, b, '}');
      break;
    }
    default: luaL_error(L, "json.encode: cannot encode a %s", lua_typename(L, t));
  }
  lua_pop(L, 1);
}

int luaEncode(lua_State* L) {
  luaL_checkany(L, 1);
  lua_settop(L, 1);
  EncBuf* b = (EncBuf*)lua_newuserdatauv(L, sizeof(EncBuf), 0);
  b->p = nullptr; b->n = b->cap = 0;
  lua_newtable(L);
  lua_pushcfunction(L, encbuf_gc);
  lua_setfield(L, -2, "__gc");
  lua_setmetatable(L, -2);
  lua_pushvalue(L, 1);
  enc_value(L, b, 0);
  lua_pushlstring(L, b->p ? b->p : "", b->n);
  return 1;
}

}  // namespace MSJson
