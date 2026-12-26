#include "MSPathCore.h"
#include <string.h>

namespace MSPathCore {

bool valid(uint8_t len) { int sz = (len >> 6) + 1; return sz <= 3 && (len & 63) * sz <= MAX_BYTES; }

bool same(const Path& a, uint8_t len, const uint8_t* hop) {
  int n = len & 63, sz = (len >> 6) + 1, as = a.size(), m = sz < as ? sz : as;
  if (n != a.hops()) return false;
  for (int i = 0; i < n; i++) if (memcmp(a.at(i), hop + i * sz, m) != 0) return false;
  return true;
}

bool add(Rec& r, uint8_t len, const uint8_t* hop, int8_t snr4, int8_t rssi, uint32_t now) {
  if (!valid(len)) return false;
  int bytes = (len & 63) * ((len >> 6) + 1);
  for (int i = 0; i < r.n; i++) {
    Path& p = r.p[i];
    if (!same(p, len, hop)) continue;
    if (p.copies < 255) p.copies++;
    if (snr4 > p.snr4) { p.snr4 = snr4; p.rssi = rssi; }
    if ((len >> 6) > (p.len >> 6)) { p.len = len; memcpy(p.hop, hop, bytes); }   // the longer IDs say more
    return false;
  }
  if (r.n >= MAX_PATHS) { if (r.more < 255) r.more++; return false; }
  Path& p = r.p[r.n++];
  p.len = len; p.copies = 1; p.snr4 = snr4; p.rssi = rssi;
  uint32_t dt = (now - r.t0) / 100; p.dt100 = dt > 65535 ? 65535 : (uint16_t)dt;
  if (bytes) memcpy(p.hop, hop, bytes);
  return true;
}

int copies(const Rec& r) { int n = r.more; for (int i = 0; i < r.n; i++) n += r.p[i].copies; return n; }

size_t packedSize(const Rec& r) {
  size_t n = 6; for (int i = 0; i < r.n; i++) n += 6 + r.p[i].hops() * r.p[i].size();
  return n;
}
size_t pack(const Rec& r, uint8_t* o, size_t room) {
  size_t need = packedSize(r);
  if (need > room) return 0;
  memcpy(o, &r.id, 4); o[4] = r.n; o[5] = r.more; o += 6;
  for (int i = 0; i < r.n; i++) {
    const Path& p = r.p[i]; int b = p.hops() * p.size();
    o[0] = p.len; o[1] = p.copies; o[2] = (uint8_t)p.snr4; o[3] = (uint8_t)p.rssi; memcpy(o + 4, &p.dt100, 2);
    memcpy(o + 6, p.hop, b); o += 6 + b;
  }
  return need;
}
size_t unpack(Rec& r, const uint8_t* in, size_t len) {
  memset(&r, 0, sizeof(r));
  if (len < 6 || in[4] > MAX_PATHS) return 0;
  memcpy(&r.id, in, 4); r.n = in[4]; r.more = in[5];
  size_t k = 6;
  for (int i = 0; i < r.n; i++) {
    Path& p = r.p[i];
    if (k + 6 > len || !valid(in[k])) { memset(&r, 0, sizeof(r)); return 0; }
    p.len = in[k]; p.copies = in[k + 1]; p.snr4 = (int8_t)in[k + 2]; p.rssi = (int8_t)in[k + 3]; memcpy(&p.dt100, in + k + 4, 2);
    size_t b = (size_t)(p.hops() * p.size());
    if (k + 6 + b > len) { memset(&r, 0, sizeof(r)); return 0; }
    memcpy(p.hop, in + k + 6, b); k += 6 + b;
  }
  return r.id ? k : 0;
}

Rec* Store::byId(uint32_t id) {
  if (!recs || !id) return nullptr;
  for (int i = 0; i < KEEP; i++) if (recs[i].id == id) return &recs[i];
  return nullptr;
}
Rec* Store::byHash(const uint8_t* h) {
  static const uint8_t none[HASH] = {};
  if (!recs || memcmp(h, none, HASH) == 0) return nullptr;
  for (int i = 0; i < KEEP + WAIT; i++) if (memcmp(recs[i].hash, h, HASH) == 0) return &recs[i];
  return nullptr;
}
Rec* Store::wait(const uint8_t* h, uint32_t now) {
  if (!recs) return nullptr;
  Rec* r = &recs[KEEP + _whead]; _whead = (_whead + 1) % WAIT;
  memset(r, 0, sizeof(*r)); memcpy(r->hash, h, HASH); r->t0 = now;
  return r;
}
Rec* Store::slot() { Rec* r = &recs[_head]; _head = (_head + 1) % KEEP; return r; }
Rec* Store::claim(const uint8_t* h, uint32_t id) {
  Rec* w = byHash(h);
  if (!w || !id) return nullptr;
  if (w->id) return w;                 // already a message
  Rec* r = slot(); *r = *w; r->id = id;
  memset(w, 0, sizeof(*w));
  return r;
}
Rec* Store::make(uint32_t id, const uint8_t* h, uint32_t t0) {
  if (!recs || !id) return nullptr;
  Rec* r = byId(id);
  if (!r) { r = slot(); memset(r, 0, sizeof(*r)); r->id = id; r->t0 = t0; }
  memcpy(r->hash, h, HASH);            // a try again is another packet of the same message
  return r;
}
size_t Store::save(uint8_t* out, size_t room) const {
  size_t k = 0;
  for (int i = 0; recs && i < KEEP; i++) {
    const Rec& r = recs[(_head - 1 - i + 2 * KEEP) % KEEP];
    if (!r.id || !r.n) continue;
    size_t b = pack(r, out + k, room - k);
    if (!b) break;
    k += b;
  }
  return k;
}
int Store::load(const uint8_t* in, size_t len) {
  if (!recs) return 0;
  int n = 0; size_t k = 0;
  while (n < KEEP) {                   // newest first in the file: filled from the end, so the oldest is reused first
    size_t b = unpack(recs[KEEP - 1 - n], in + k, len - k);
    if (!b) break;
    k += b; n++;
  }
  _head = 0;
  return n;
}
}
