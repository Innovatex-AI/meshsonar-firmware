// MeshSonar settings backup format (our own code). See MSBackupFmt.h.
#include "MSBackupFmt.h"
#include "MSJson.h"
#include <string.h>
#include <stdio.h>
#include <math.h>

namespace MSBackupFmt {

static Scratch* SC = nullptr;
void setScratch(Scratch* s) { SC = s; }

static const char* const GNAME[G_COUNT] = { "display", "drive", "sharing", "region" };
static const char* const GTITLE[G_COUNT] = { "Screen, sounds and map", "Drive settings", "MeshSonar sharing and brokers", "Region" };
const char* groupName(int g) { return g >= 0 && g < G_COUNT ? GNAME[g] : "?"; }
const char* groupTitle(int g) { return g >= 0 && g < G_COUNT ? GTITLE[g] : "?"; }
int groupByName(const char* n, size_t len) {
  for (int g = 0; g < G_COUNT; g++) if (strlen(GNAME[g]) == len && strncmp(GNAME[g], n, len) == 0) return g;
  return -1;
}

// What a backup may hold, by NVS namespace and key (the owning file in brackets). Left out on purpose: msui/lset+lhash
// (lock PIN), msui/clkt (clock), mswifi (passwords), msapp (app tokens), mstcp (trusted app addresses: counted only),
// msdrive/key+drvid+keybad (drive upload key), msup/seq (record numbering), msota, msnet/d (downloaded figures).
const Key KEYS[] = {
  // Screen, sounds and map [MSUISettings, MSUI, MSTouch, MSTheme, MSUINotify, MSUIHome, MSUINodes, MSUIMap]
  { G_DISPLAY, "msui", "scrto", T_U32, 0 }, { G_DISPLAY, "msui", "bri", T_U8, 0 }, { G_DISPLAY, "msui", "chbn", T_BOOL, 0 }, { G_DISPLAY, "msui", "tz", T_U8, 0 },
  { G_DISPLAY, "msui", "bempty", T_U16, 0 }, { G_DISPLAY, "msui", "bfull", T_U16, 0 }, { G_DISPLAY, "msui", "saver", T_BOOL, 0 },
  { G_DISPLAY, "msui", "btn2", T_U8, 0 }, { G_DISPLAY, "msui", "fontl", T_BOOL, 0 }, { G_DISPLAY, "msui", "theme", T_U8, 0 },
  { G_DISPLAY, "msui", "rot", T_U8, 0 }, { G_DISPLAY, "msui", "rlock", T_BOOL, 0 }, { G_DISPLAY, "msui", "rmap", T_BLOB, 4 },
  { G_DISPLAY, "msui", "tsens", T_U8, 0 }, { G_DISPLAY, "msui", "wakebtn", T_BOOL, 0 }, { G_DISPLAY, "msui", "c24", T_BOOL, 0 },
  { G_DISPLAY, "msui", "units", T_U8, 0 }, { G_DISPLAY, "msui", "lktiles", T_BLOB, 8 }, { G_DISPLAY, "msui", "lklist", T_BOOL, 0 },
  { G_DISPLAY, "msui", "lktext", T_BOOL, 0 },
  { G_DISPLAY, "msntf", "buz", T_BOOL, 0 }, { G_DISPLAY, "msntf", "vol", T_U8, 0 }, { G_DISPLAY, "msntf", "fl", T_BOOL, 0 },
  { G_DISPLAY, "msntf", "ev", T_U8, 0 }, { G_DISPLAY, "msntf", "qon", T_BOOL, 0 }, { G_DISPLAY, "msntf", "qs", T_U16, 0 },
  { G_DISPLAY, "msntf", "qe", T_U16, 0 },
  { G_DISPLAY, "msmute", "m", T_BLOB, 224 },
  { G_DISPLAY, "mshome", "mask", T_U32, 0 }, { G_DISPLAY, "mshome", "chart", T_U8, 0 },
  { G_DISPLAY, "msnodes", "sort", T_U8, 0 },
  { G_DISPLAY, "msmap", "online", T_BOOL, 0 }, { G_DISPLAY, "msmap", "marks", T_BOOL, 0 }, { G_DISPLAY, "msmap", "pulses", T_BOOL, 0 },
  { G_DISPLAY, "msmap", "cov", T_BOOL, 0 }, { G_DISPLAY, "msmap", "rpts", T_BOOL, 0 }, { G_DISPLAY, "msmap", "follow", T_BOOL, 0 },
  { G_DISPLAY, "msmap", "trail", T_BOOL, 0 },
  // Drive [MSDrive] (not the upload key)
  { G_DRIVE, "msdrive", "int", T_U16, 0 }, { G_DRIVE, "msdrive", "dist", T_U16, 0 }, { G_DRIVE, "msdrive", "listen", T_U8, 0 },
  { G_DRIVE, "msdrive", "uplive", T_BOOL, 0 }, { G_DRIVE, "msdrive", "upmin", T_U8, 0 }, { G_DRIVE, "msdrive", "tw", T_BOOL, 0 },
  { G_DRIVE, "msdrive", "homer", T_U16, 0 }, { G_DRIVE, "msdrive", "homela", T_I32, 0 }, { G_DRIVE, "msdrive", "homelo", T_I32, 0 },
  // MeshSonar sharing, uplink and brokers [MSUplink, MSBrokers]
  { G_SHARING, "msup", "cap", T_BOOL, 0 }, { G_SHARING, "msup", "share", T_BOOL, 0 }, { G_SHARING, "msup", "smode", T_U8, 0 },
  { G_SHARING, "msup", "wd", T_BOOL, 0 }, { G_SHARING, "msup", "bkmax", T_U32, 0 },
  { G_SHARING, "msup", "owner", T_STR, 64 }, { G_SHARING, "msup", "ownname", T_STR, 32 },
  { G_SHARING, "msbrk", "s0", T_STR, 31 }, { G_SHARING, "msbrk", "s1", T_STR, 31 },
  // Region [MSUplink IATA, MSMapNet map region, MSNetStats manual region]
  { G_REGION, "msup", "iata", T_STR, 7 }, { G_REGION, "msup", "iatax", T_BOOL, 0 },
  { G_REGION, "msmap", "region", T_STR, 47 }, { G_REGION, "msnet", "manual", T_STR, 23 },
};
const int NKEYS = sizeof(KEYS) / sizeof(KEYS[0]);

const Key* findKey(const char* ns, const char* key) {
  for (int i = 0; i < NKEYS; i++) if (!strcmp(KEYS[i].ns, ns) && !strcmp(KEYS[i].key, key)) return &KEYS[i];
  return nullptr;
}
const Key* findKeyJson(const char* nk, size_t len) {
  for (int i = 0; i < NKEYS; i++) {
    size_t a = strlen(KEYS[i].ns), b = strlen(KEYS[i].key);
    if (a + 1 + b == len && !strncmp(nk, KEYS[i].ns, a) && nk[a] == '.' && !strncmp(nk + a + 1, KEYS[i].key, b)) return &KEYS[i];
  }
  return nullptr;
}

// ------------------------------------------------------------------ writer
void Out::str(const char* s) {
  put('"');
  for (; *s; s++) {
    unsigned char c = (unsigned char)*s;
    if (c == '"' || c == '\\') { put('\\'); put(c); }
    else if (c == '\n') raw("\\n");
    else if (c == '\r') raw("\\r");
    else if (c == '\t') raw("\\t");
    else if (c < 0x20) { char u[8]; snprintf(u, sizeof(u), "\\u%04x", c); raw(u); }
    else put(c);
  }
  put('"');
}
void Out::hex(const uint8_t* b, size_t len) {
  static const char H[] = "0123456789ABCDEF";
  for (size_t i = 0; i < len; i++) { put(H[b[i] >> 4]); put(H[b[i] & 15]); }
}
void Out::knum(const char* k, int64_t v) { key(k); char b[24]; snprintf(b, sizeof(b), "%lld", (long long)v); raw(b); }

void writeVal(Out& o, const Key& k, const Val& v) {
  char b[24];
  switch (k.type) {
    case T_BOOL: o.raw(v.num ? "true" : "false"); break;
    case T_STR: o.str(v.str); break;
    case T_BLOB: o.put('"'); o.hex(v.blob, v.blob_len); o.put('"'); break;
    default: snprintf(b, sizeof(b), "%lld", (long long)v.num); o.raw(b); break;
  }
}

int writeSettings(Out& o, Store& s, uint32_t mask) {
  int n = 0;
  o.key("settings"); o.put('{');
  for (int g = 0; g < G_COUNT; g++) {
    if (!(mask & (1u << g))) continue;
    o.key(GNAME[g]); o.put('{');
    for (int i = 0; i < NKEYS; i++) {
      if (KEYS[i].group != g) continue;
      Val& v = SC->v;
      memset(&v, 0, sizeof(v));
      if (!s.get(KEYS[i], v)) continue;
      char nk[32]; snprintf(nk, sizeof(nk), "%s.%s", KEYS[i].ns, KEYS[i].key);
      o.key(nk); writeVal(o, KEYS[i], v); n++;
    }
    o.put('}');
  }
  o.put('}');
  return n;
}

void writeChannel(Out& o, const Channel& c) {
  o.sep(); o.put('{');
  o.knum("i", c.idx); o.kstr("name", c.name); o.khex("key", c.key, 16);
  o.put('}');
}

static int path_bytes(uint8_t len) {
  if (len == 0xFF) return 0;
  int b = (len & 0x3F) * ((len >> 6) + 1);
  return b > PATH_MAX_BYTES ? PATH_MAX_BYTES : b;
}

void writeContact(Out& o, const Contact& c) {
  o.sep(); o.put('{');
  o.khex("key", c.pub, 32); o.kstr("name", c.name);
  o.knum("type", c.type); o.knum("flags", c.flags); o.knum("path_len", c.path_len);
  o.khex("path", c.path, path_bytes(c.path_len));
  o.knum("lat", c.lat); o.knum("lon", c.lon); o.knum("advert_ts", c.advert_ts); o.knum("lastmod", c.lastmod);
  if (c.advert_len) o.khex("advert", c.advert, c.advert_len);
  o.put('}');
}

// ------------------------------------------------------------------ reader
static int hexv(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
int unhex(const char* s, size_t len, uint8_t* out, size_t cap) {
  if (len % 2 || len / 2 > cap) return -1;
  for (size_t i = 0; i < len / 2; i++) {
    int a = hexv(s[2 * i]), b = hexv(s[2 * i + 1]);
    if (a < 0 || b < 0) return -1;
    out[i] = (uint8_t)(a << 4 | b);
  }
  return (int)(len / 2);
}
// a JSON string value into out (decoded); its decoded length must be < cap
static bool get_str(const char* v, const char* e, char* out, size_t cap) {
  v = MSJson::ws(v, e);
  return v && v < e && *v == '"' && MSJson::str(v, e, out, cap);
}
// a hex string value into bytes; -1 = bad
static int get_hex(const char* v, const char* e, uint8_t* out, size_t cap) {
  char* tmp = SC->tmp;
  if (!get_str(v, e, tmp, sizeof(SC->tmp))) return -1;
  return unhex(tmp, strlen(tmp), out, cap);
}
static bool get_int(const char* v, const char* e, int64_t& out, double lo, double hi) {
  double d;
  if (!v || !MSJson::num(v, e, d) || d != floor(d) || d < lo || d > hi) return false;
  out = (int64_t)d; return true;
}

bool readVal(const Key& k, const char* v, const char* e, Val& out) {
  memset(&out, 0, sizeof(out));
  switch (k.type) {
    case T_BOOL: { bool b; if (!MSJson::boolean(v, e, b)) return false; out.num = b; return true; }
    case T_U8: return get_int(v, e, out.num, 0, 255);
    case T_U16: return get_int(v, e, out.num, 0, 65535);
    case T_U32: return get_int(v, e, out.num, 0, 4294967295.0);
    case T_I32: return get_int(v, e, out.num, -2147483648.0, 2147483647.0);
    case T_STR: return get_str(v, e, out.str, sizeof(out.str)) && strlen(out.str) <= k.max;   // too long: refused, never cut
    case T_BLOB: { int n = get_hex(v, e, out.blob, k.max); if (n < 0) return false; out.blob_len = (uint16_t)n; return true; }
  }
  return false;
}

// walks an object's members: fn(key, key_len, value) for each
template <typename F> static bool each_member(const char* obj, const char* e, F fn) {
  const char* p = MSJson::ws(obj, e);
  if (!p || p >= e || *p != '{') return false;
  p = MSJson::ws(p + 1, e);
  if (p < e && *p == '}') return true;
  while (p && p < e) {
    if (*p != '"') return false;
    const char* ks = p + 1; const char* ke = ks;
    while (ke < e && *ke != '"') { if (*ke == '\\') ke++; ke++; }
    if (ke >= e) return false;
    p = MSJson::ws(ke + 1, e);
    if (!p || p >= e || *p != ':') return false;
    const char* v = MSJson::ws(p + 1, e);
    const char* ve = MSJson::skip(v, e);
    if (!ve) return false;
    fn(ks, (size_t)(ke - ks), v);
    p = MSJson::ws(ve, e);
    if (p < e && *p == ',') { p = MSJson::ws(p + 1, e); continue; }
    return p < e && *p == '}';
  }
  return false;
}

int readSettings(const char* obj, const char* e, uint32_t mask, Store& s, int* skipped) {
  int applied = 0, skip = 0;
  each_member(obj, e, [&](const char* gk, size_t gl, const char* gv) {
    int g = groupByName(gk, gl);
    if (g < 0 || !(mask & (1u << g))) return;
    each_member(gv, e, [&](const char* k, size_t kl, const char* v) {
      const Key* key = findKeyJson(k, kl);
      Val& val = SC->v;
      if (!key || key->group != g || !readVal(*key, v, e, val)) { skip++; return; }
      if (s.put(*key, val)) applied++; else skip++;
    });
  });
  if (skipped) *skipped = skip;
  return applied;
}

bool readChannel(const char* obj, const char* e, Channel& c) {
  memset(&c, 0, sizeof(c));
  int64_t i;
  if (!get_int(MSJson::get(obj, e, "i"), e, i, 0, 255)) return false;
  c.idx = (int)i;
  const char* nv = MSJson::get(obj, e, "name");
  if (!nv || !get_str(nv, e, c.name, sizeof(c.name))) return false;
  const char* kv = MSJson::get(obj, e, "key");
  return kv && get_hex(kv, e, c.key, 16) == 16;
}

bool readContact(const char* obj, const char* e, Contact& c) {
  memset(&c, 0, sizeof(c));
  const char* v = MSJson::get(obj, e, "key");
  if (!v || get_hex(v, e, c.pub, 32) != 32) return false;
  v = MSJson::get(obj, e, "name");
  if (!v || !get_str(v, e, c.name, sizeof(c.name))) return false;
  int64_t n;
  if (!get_int(MSJson::get(obj, e, "type"), e, n, 0, 255)) return false;
  c.type = (uint8_t)n;
  c.flags = get_int(MSJson::get(obj, e, "flags"), e, n, 0, 255) ? (uint8_t)n : 0;
  c.path_len = get_int(MSJson::get(obj, e, "path_len"), e, n, 0, 255) ? (uint8_t)n : 0xFF;
  v = MSJson::get(obj, e, "path");
  int pb = v ? get_hex(v, e, c.path, PATH_MAX_BYTES) : 0;
  if (pb < 0 || pb != path_bytes(c.path_len)) { c.path_len = 0xFF; memset(c.path, 0, sizeof(c.path)); }   // unusable route: flood
  c.lat = get_int(MSJson::get(obj, e, "lat"), e, n, -2147483648.0, 2147483647.0) ? (int32_t)n : 0;
  c.lon = get_int(MSJson::get(obj, e, "lon"), e, n, -2147483648.0, 2147483647.0) ? (int32_t)n : 0;
  c.advert_ts = get_int(MSJson::get(obj, e, "advert_ts"), e, n, 0, 4294967295.0) ? (uint32_t)n : 0;
  c.lastmod = get_int(MSJson::get(obj, e, "lastmod"), e, n, 0, 4294967295.0) ? (uint32_t)n : 0;
  v = MSJson::get(obj, e, "advert");
  int al = v ? get_hex(v, e, c.advert, sizeof(c.advert)) : 0;
  c.advert_len = al > 0 ? (uint8_t)al : 0;
  return true;
}

}  // namespace MSBackupFmt
