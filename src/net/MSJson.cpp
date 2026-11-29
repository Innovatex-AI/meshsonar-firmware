// Small JSON helpers (our own code). See MSJson.h.
#include "MSJson.h"
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <stdio.h>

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

}  // namespace MSJson
