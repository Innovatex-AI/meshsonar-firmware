// Small JSON writer into a fixed buffer and hex helpers, shared by the web server (MSWeb.cpp) and the local app API
// (MSAppApi.cpp).
#pragma once
#include <Arduino.h>

namespace MSWeb {

// small JSON writer into a fixed buffer
struct JOut {
  char* p; size_t cap; size_t n; bool full;
  void init(char* buf, size_t c) { p = buf; cap = c; n = 0; full = false; if (cap) p[0] = 0; }
  void raw(const char* s) { while (*s) put(*s++); }
  void put(char c) { if (n + 1 < cap) { p[n++] = c; p[n] = 0; } else full = true; }
  void str(const char* s) {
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
  void key(const char* k) { if (n && p[n - 1] != '{' && p[n - 1] != '[') put(','); str(k); put(':'); }
  void kstr(const char* k, const char* v) { key(k); str(v); }
  void knum(const char* k, long v) { key(k); char b[16]; snprintf(b, sizeof(b), "%ld", v); raw(b); }
  void kuint(const char* k, unsigned long v) { key(k); char b[16]; snprintf(b, sizeof(b), "%lu", v); raw(b); }
  void kflt(const char* k, double v, int dec) { key(k); char b[24]; snprintf(b, sizeof(b), "%.*f", dec, v); raw(b); }
  void kbool(const char* k, bool v) { key(k); raw(v ? "true" : "false"); }
  void comma() { if (n && p[n - 1] != '{' && p[n - 1] != '[') put(','); }
};

inline void hexOf(const uint8_t* b, int n, char* out) {
  static const char H[] = "0123456789ABCDEF";
  for (int i = 0; i < n; i++) { out[2 * i] = H[b[i] >> 4]; out[2 * i + 1] = H[b[i] & 15]; }
  out[2 * n] = 0;
}
inline bool hexTo(const char* s, uint8_t* out, int n) {
  for (int i = 0; i < n; i++) {
    int v = 0;
    for (int k = 0; k < 2; k++) {
      char c = s[2 * i + k]; v <<= 4;
      if (c >= '0' && c <= '9') v |= c - '0'; else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
      else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10; else return false;
    }
    out[i] = (uint8_t)v;
  }
  return true;
}

}  // namespace MSWeb
