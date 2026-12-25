// The app's settings calls over Bluetooth (2.4.6): one request and one answer, each cut into frames of the companion link.
// Pure (no Arduino): test/test_apiframes. docs/APP-INTEGRATION.md, "Over Bluetooth".
//   request  [F4][id][part][parts][bytes]   joined: "GET /status" or "POST /settings", a newline, a form body
//   answer   [FC][id][part][parts][bytes]   joined: HTTP status as u16 little-endian, then the JSON body
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>

namespace MSApiFrames {

static const uint8_t CMD_REQ = 0xF4, PUSH_RESP = 0xFC;
static const size_t FRAME = 172, HEAD = 4, CHUNK = FRAME - HEAD, REQ_MAX = 1200;   // a line and a body of up to 1,024 bytes
static const size_t RESP_MAX = 255 * CHUNK - 2;

struct Request {
  char text[REQ_MAX + 1];
  size_t n = 0;
  uint8_t id = 0, parts = 0, next = 0;
  bool open = false;
  void clear() { n = 0; next = 0; open = false; }
  // 0: more parts to come, 1: complete (text), -1: not a request we can use (answer 400 with this id)
  int add(const uint8_t* f, size_t len) {
    if (len < HEAD || f[0] != CMD_REQ) return -1;
    if (f[2] == 0) { clear(); id = f[1]; parts = f[3]; open = true; }   // part 0 always starts over
    size_t k = len - HEAD;
    bool good = open && f[1] == id && f[2] == next && f[3] == parts && parts > 0 && next < parts && n + k <= REQ_MAX;
    if (!good) { clear(); id = f[1]; return -1; }
    memcpy(text + n, f + HEAD, k); n += k; text[n] = 0;
    if (++next < parts) return 0;
    open = false;
    return 1;
  }
};

struct Answer {
  const char* body = nullptr;
  size_t n = 0;          // body bytes; the status takes two more
  uint16_t status = 0;
  uint8_t id = 0;
  int part = -1;         // next part to send, -1: nothing
  void start(uint8_t id_, uint16_t status_, const char* body_, size_t n_) { id = id_; status = status_; body = body_; n = n_ > RESP_MAX ? RESP_MAX : n_; part = 0; }
  bool busy() const { return part >= 0; }
  uint8_t parts() const { return (uint8_t)((n + 2 + CHUNK - 1) / CHUNK); }
  size_t frame(uint8_t* out) {   // the next frame, or 0
    if (part < 0) return 0;
    out[0] = PUSH_RESP; out[1] = id; out[2] = (uint8_t)part; out[3] = parts();
    size_t k = HEAD, from;
    if (part == 0) { out[k++] = (uint8_t)status; out[k++] = (uint8_t)(status >> 8); from = 0; } else from = (size_t)part * CHUNK - 2;
    size_t m = n - from; if (m > FRAME - k) m = FRAME - k;
    memcpy(out + k, body + from, m);
    if (++part >= parts()) part = -1;
    return k + m;
  }
};

// value of a key in "a=1&b=x%20y", decoded; false when it is not there
inline bool form(const char* s, const char* key, char* out, size_t cap) {
  out[0] = 0;
  size_t kl = strlen(key);
  for (const char* p = s; p && *p;) {
    const char* e = strchr(p, '&'); if (!e) e = p + strlen(p);
    if ((size_t)(e - p) >= kl && memcmp(p, key, kl) == 0 && (p + kl == e || p[kl] == '=')) {
      const char* v = p + kl < e ? p + kl + 1 : e;
      auto hex = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
      size_t n = 0;
      for (; v < e && n + 1 < cap; v++) {
        if (*v == '+') out[n++] = ' ';
        else if (*v == '%' && e - v > 2 && hex(v[1]) >= 0 && hex(v[2]) >= 0) { out[n++] = (char)(hex(v[1]) * 16 + hex(v[2])); v += 2; }
        else out[n++] = *v;
      }
      out[n] = 0;
      return true;
    }
    p = *e ? e + 1 : e;
  }
  return false;
}

}  // namespace MSApiFrames
