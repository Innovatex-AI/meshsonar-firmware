// Minimal strict JSON checker for the native tests: parses one value, records the TOP-LEVEL keys of an object with their
// type and raw text. Rejects trailing data, bad escapes, control characters in strings and duplicate top-level keys.
#pragma once
#include <string>
#include <vector>
#include <cstring>
#include <cstdlib>
#include <cctype>
#include <cstdint>

struct JField { std::string key; char type; std::string raw; std::string str; };   // type: s n b z o a

class JsonLite {
  const char* p; const char* e; int depth = 0;
  void ws() { while (p < e && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++; }
  bool str(std::string* out) {
    if (p >= e || *p != '"') return false;
    p++;
    while (p < e && *p != '"') {
      unsigned char c = *p;
      if (c < 0x20) return false;
      if (c == '\\') {
        p++; if (p >= e) return false;
        char x = *p;
        if (x == 'u') { for (int i = 0; i < 4; i++) { p++; if (p >= e || !isxdigit((unsigned char)*p)) return false; } if (out) *out += '?'; }
        else if (strchr("\"\\/bfnrt", x)) { if (out) *out += (x == 'n' ? '\n' : x == 't' ? '\t' : x); }
        else return false;
        p++;
        continue;
      }
      if (out) *out += (char)c;
      p++;
    }
    if (p >= e) return false;
    p++;
    return true;
  }
  bool num() {
    const char* s = p;
    if (p < e && *p == '-') p++;
    if (p >= e || !isdigit((unsigned char)*p)) return false;
    if (*p == '0') p++; else while (p < e && isdigit((unsigned char)*p)) p++;
    if (p < e && *p == '.') { p++; if (p >= e || !isdigit((unsigned char)*p)) return false; while (p < e && isdigit((unsigned char)*p)) p++; }
    if (p < e && (*p == 'e' || *p == 'E')) { p++; if (p < e && (*p == '+' || *p == '-')) p++; if (p >= e || !isdigit((unsigned char)*p)) return false; while (p < e && isdigit((unsigned char)*p)) p++; }
    return p > s;
  }
  bool lit(const char* w) { size_t n = strlen(w); if ((size_t)(e - p) < n || strncmp(p, w, n) != 0) return false; p += n; return true; }
  bool value(char* type, std::string* sval) {
    ws();
    if (p >= e) return false;
    if (*p == '"') { *type = 's'; return str(sval); }
    if (*p == '{') { *type = 'o'; return obj(false); }
    if (*p == '[') { *type = 'a'; return arr(); }
    if (*p == 't') { *type = 'b'; return lit("true"); }
    if (*p == 'f') { *type = 'b'; return lit("false"); }
    if (*p == 'n') { *type = 'z'; return lit("null"); }
    *type = 'n'; return num();
  }
  bool arr() {
    p++; ws();
    if (p < e && *p == ']') { p++; return true; }
    for (;;) { char t; if (!value(&t, nullptr)) return false; ws(); if (p < e && *p == ',') { p++; continue; } if (p < e && *p == ']') { p++; return true; } return false; }
  }
  bool obj(bool top) {
    if (++depth > 16) return false;
    p++; ws();
    if (p < e && *p == '}') { p++; depth--; return true; }
    for (;;) {
      ws(); std::string k;
      if (!str(&k)) return false;
      ws(); if (p >= e || *p != ':') return false; p++; ws();
      const char* vs = p; char t; std::string sv;
      if (!value(&t, &sv)) return false;
      if (top) { for (auto& f : fields) if (f.key == k) return false; fields.push_back({k, t, std::string(vs, p - vs), sv}); }
      ws();
      if (p < e && *p == ',') { p++; continue; }
      if (p < e && *p == '}') { p++; depth--; return true; }
      return false;
    }
  }
public:
  std::vector<JField> fields;
  bool parseObject(const char* s, size_t n) {
    p = s; e = s + n; fields.clear(); depth = 0;
    ws(); if (p >= e || *p != '{') return false;
    if (!obj(true)) return false;
    ws(); return p == e;
  }
  const JField* get(const char* k) const { for (auto& f : fields) if (f.key == k) return &f; return nullptr; }
};

// base64url without padding -> bytes; false on a bad character
inline bool b64url_decode(const char* in, size_t n, std::string& out) {
  auto v = [](char c) -> int {
    if (c >= 'A' && c <= 'Z') return c - 'A'; if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52; if (c == '-') return 62; if (c == '_') return 63; return -1; };
  out.clear(); uint32_t acc = 0; int bits = 0;
  for (size_t i = 0; i < n; i++) { int x = v(in[i]); if (x < 0) return false; acc = (acc << 6) | x; bits += 6; if (bits >= 8) { bits -= 8; out += (char)((acc >> bits) & 0xFF); } }
  return n % 4 != 1;
}
