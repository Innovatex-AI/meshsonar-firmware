// Web console internals shared by the web server task (MSWeb.cpp) and the UI loop side (MSUIWebCon.cpp).
//
// Thread model: the web server runs in its own task on core 0. Everything that belongs to the UI loop (UITask's message
// store, MSCmd, MSWifi/MSUplink state, LVGL) is only touched on the UI loop: the web task fills ONE Job, and the UI
// loop runs it in MSWeb::serviceUI() and signals back. Sessions, the access code and the request log belong to
// MSWeb.cpp and are guarded by its own mutex, so both sides may call the functions below.
#pragma once
#include <Arduino.h>

namespace MSWebCon {

static const int MAX_SESSIONS = 8;

struct Session {
  char tok[33];        // 32 hex chars (128-bit random)
  uint32_t ip;         // address that was approved / logged in
  uint32_t created;    // RTC (UTC) seconds, 0 if the clock was not set
  uint32_t seen_ms;    // millis() of the last request (RAM only)
  uint8_t via;         // 0 = approved on the radio, 1 = access code
  char ua[28];         // short browser description
};

struct Req { uint32_t ms; uint32_t ip; uint16_t status; char path[30]; };

// sessions (copies; index is the position in the list)
int  sessions(Session* out, int max);
bool revoke(int idx);
void revokeAll();

// on/off (saved)
bool enabled();
void setEnabled(bool on);

// optional fixed access code (4..8 digits, saved as a salted hash)
bool codeSet();
void setCode(const char* digits);   // "" or nullptr clears
uint32_t lockoutLeft();             // seconds of lock-out left after 5 wrong codes

// recent requests, newest first
int recent(Req* out, int max);
uint32_t requestCount();

// browser waiting for approval on the radio
bool pending(uint32_t& ip, char* ua, size_t ua_len);
void answer(bool yes);              // UI loop (dialog) or console

// ------------------------------------------------------------------ UI loop jobs
enum JobType : uint8_t { J_NONE, J_STATUS, J_CONVS, J_THREAD, J_SEND, J_CONTACTS, J_TAP, J_SETTINGS, J_SET, J_WIFI_FORGET,
                         J_ASK, J_SHOT_BEGIN, J_SHOT_STRIP, J_SHOT_END };

struct Job {
  uint8_t type;
  int a, b, c;
  uint8_t key[6];
  char s[200];
  char* out; size_t cap; size_t len;   // JSON reply written by the UI side (PSRAM buffer owned by the web task)
  int status;                          // HTTP status (200 ok)
  const uint8_t* data; size_t data_len;   // screenshot strip (owned by the UI side until J_SHOT_END)
  int w, h, stride, rows;
};

void runJob(Job& j);                   // MSUIWebCon.cpp, UI loop only
void shotHousekeeping(bool web_using); // MSUIWebCon.cpp, frees an abandoned screenshot buffer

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

}  // namespace MSWebCon
