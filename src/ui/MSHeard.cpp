// MeshSonar Firmware (GPL-3.0). See MSHeard.h.
#ifdef MS_TDECK_UI
#include "MSUIPriv.h"
#include "MSHeard.h"
#include "MSUplink.h"
#include "MSFsWriter.h"
#include <SPIFFS.h>
#include <Packet.h>
#include <esp_heap_caps.h>

namespace MSHeard {
struct Mem {
  uint32_t magic, since; uint16_t nr, nl;
  Slot m5[12], hr[168];
  Rpt r[MAX_RPT]; Link l[MAX_LINK];
};
static Mem* M = nullptr; static uint32_t s_seq = 1, saved_seq = 1, saved_ms = 0;
static const uint32_t MAGIC = 0x31484D53;
static const char* PATH = "/msheard.bin";

static bool same(const uint8_t* a, int as, const uint8_t* b, int bs) {   // IDs of 2 and 3 bytes can be the same repeater, one byte says too little
  if (as == bs) return memcmp(a, b, as) == 0;
  return as > 1 && bs > 1 && memcmp(a, b, LV_MIN(as, bs)) == 0;
}
static Rpt* rpt_for(const uint8_t* h, int sz, uint32_t ts) {
  Rpt* old = nullptr;
  for (int i = 0; i < M->nr; i++) { Rpt& r = M->r[i]; if (same(r.h, r.sz, h, sz)) { if (sz > r.sz) { memcpy(r.h, h, sz); r.sz = sz; } return &r; } if (!old || r.last < old->last) old = &r; }
  Rpt* r = M->nr < MAX_RPT ? &M->r[M->nr++] : old;
  memset(r, 0, sizeof(*r)); memcpy(r->h, h, sz); r->sz = sz; r->best4 = -128; return r;
}
static void link_add(const uint8_t* a, const uint8_t* b, int sz, uint32_t ts) {
  Link* old = nullptr; Link* l = nullptr;
  for (int i = 0; i < M->nl; i++) {
    Link& q = M->l[i];
    if (q.sz == sz && q.me == !b && memcmp(q.a, a, sz) == 0 && (!b || memcmp(q.b, b, sz) == 0)) { l = &q; break; }
    if (!old || q.last < old->last) old = &q;
  }
  if (!l) { l = M->nl < MAX_LINK ? &M->l[M->nl++] : old; memset(l, 0, sizeof(*l)); memcpy(l->a, a, sz); if (b) memcpy(l->b, b, sz); l->sz = sz; l->me = !b; }
  l->last = ts; l->c.add(ts);
}
static void slot_add(Slot& s, uint32_t key, int type, int hops, int sz, uint32_t air) {
  if (s.key != key) { memset(&s, 0, sizeof(s)); s.key = key; }
  s.type[type]++; s.hops[LV_MIN(hops, 8)]++; if (hops) s.sz[sz - 1]++; s.n++; s.air_ms += air;
}
void packet(const uint8_t* raw, size_t len, int8_t snr4, int8_t rssi, uint32_t ts) {
  if (!M || len < 2 || len > MAX_TRANS_UNIT) return;
  static mesh::Packet pk; if (!pk.readFrom(raw, (uint8_t)len)) return;
  int type = pk.getPayloadType() & 15, hops = pk.getPathHashCount(), sz = pk.getPathHashSize();
  if (sz < 1 || sz > 3 || hops * sz > MAX_PATH_SIZE) return;
  if (type == PAYLOAD_TYPE_TRACE) hops = 0;   // a trace's path holds signal figures, not IDs
  uint32_t air = radio_driver.getEstAirtimeFor((int)len);
  slot_add(M->m5[ts / 300 % 12], ts / 300, type, hops, sz, air); slot_add(M->hr[ts / 3600 % 168], ts / 3600, type, hops, sz, air);
  if (!M->since) M->since = ts;
  s_seq++;
  if (!pk.isRouteFlood()) return;             // a direct packet's path is the way still to go
  const uint8_t* from = nullptr; int fs = sz;
  if (hops) from = pk.path + (hops - 1) * sz;
  else if (type == PAYLOAD_TYPE_ADVERT && pk.payload_len > PUB_KEY_SIZE + 4 + SIGNATURE_SIZE && (pk.payload[PUB_KEY_SIZE + 4 + SIGNATURE_SIZE] & 15) == ADV_TYPE_REPEATER) { from = pk.payload; fs = 3; }
  if (!from) return;
  Rpt* r = rpt_for(from, fs, ts); r->last = ts; r->snr4 = r->c.day.sum(ts / 86400) ? (int8_t)((r->snr4 * 3 + snr4) / 4) : snr4; if (snr4 > r->best4) r->best4 = snr4; r->rssi = rssi; r->c.add(ts);
  for (int i = LV_MAX(0, hops - 16); i + 1 < hops; i++) link_add(pk.path + i * sz, pk.path + (i + 1) * sz, sz, ts);
  if (hops) link_add(from, nullptr, sz, ts);
}
static void on_raw(const uint8_t* raw, size_t len, int8_t snr4) { packet(raw, len, snr4, MSUplink::lastRawRssi(), rtc_clock.getCurrentTime()); }

// the file: head, the slots, then only the repeaters and links in use
static size_t fixed() { return offsetof(Mem, r); }
void begin() {
  if (M) return;
  M = (Mem*) heap_caps_calloc(1, sizeof(Mem), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); if (!M) return;
  File f = SPIFFS.open(PATH, "r");
  if (f) {
    bool ok = f.size() > fixed() && f.read((uint8_t*)M, fixed()) == fixed() && M->magic == MAGIC && M->nr <= MAX_RPT && M->nl <= MAX_LINK && f.size() == fixed() + M->nr * sizeof(Rpt) + M->nl * sizeof(Link);
    ok = ok && f.read((uint8_t*)M->r, M->nr * sizeof(Rpt)) == M->nr * sizeof(Rpt) && f.read((uint8_t*)M->l, M->nl * sizeof(Link)) == M->nl * sizeof(Link);
    f.close(); if (!ok) memset(M, 0, sizeof(Mem));
  }
  M->magic = MAGIC; saved_ms = millis();
  MSUplink::addRawListener(on_raw);
}
void loop(uint32_t now) {
  if (!M) { if (now > 3000) begin(); return; }
  if (now - saved_ms < 7200000UL || s_seq == saved_seq) return;
  saved_ms = now; saved_seq = s_seq;
  size_t n = fixed() + M->nr * sizeof(Rpt) + M->nl * sizeof(Link); uint8_t* b = (uint8_t*) heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); if (!b) return;
  memcpy(b, M, fixed()); memcpy(b + fixed(), M->r, M->nr * sizeof(Rpt)); memcpy(b + fixed() + M->nr * sizeof(Rpt), M->l, M->nl * sizeof(Link));
  MSFs::replace(PATH, b, n); heap_caps_free(b);
}
uint32_t seq() { return s_seq; }
uint32_t since() { return M ? M->since : 0; }
int rpts() { return M ? M->nr : 0; } const Rpt* rpt(int i) { return &M->r[i]; }
int links() { return M ? M->nl : 0; } const Link* link(int i) { return &M->l[i]; }
Sum sum(Win w, uint32_t now) {
  Sum s; memset(&s, 0, sizeof(s)); if (!M) return s;
  uint32_t k = w == W_HOUR ? now / 300 : now / 3600; int n = w == W_HOUR ? 12 : w == W_DAY ? 24 : 168; const Slot* q = w == W_HOUR ? M->m5 : M->hr; int m = w == W_HOUR ? 12 : 168;
  for (int i = 0; i < m; i++) {
    if (!q[i].n || q[i].key > k || k - q[i].key >= (uint32_t)n) continue;
    auto add = [](uint32_t* a, const uint16_t* b, int c) { for (int j = 0; j < c; j++) a[j] += b[j]; };
    add(s.type, q[i].type, 16); add(s.hops, q[i].hops, 9); add(s.sz, q[i].sz, 3); add(&s.n, &q[i].n, 1); s.air_ms += q[i].air_ms;
  }
  return s;
}
int bars(Win w, uint32_t now, uint32_t* out, int max) {
  int n = w == W_HOUR ? 12 : w == W_DAY ? 24 : 28; if (!M || n > max) return 0;
  for (int i = 0; i < n; i++) out[i] = 0;
  uint32_t k = w == W_HOUR ? now / 300 : now / 3600; const Slot* q = w == W_HOUR ? M->m5 : M->hr; int m = w == W_HOUR ? 12 : 168, per = w == W_WEEK ? 6 : 1;
  for (int i = 0; i < m; i++) if (q[i].n && q[i].key <= k) { uint32_t ago = (k - q[i].key) / per; if (ago < (uint32_t)n) out[n - 1 - ago] += q[i].n; }
  return n;
}
}
#endif
