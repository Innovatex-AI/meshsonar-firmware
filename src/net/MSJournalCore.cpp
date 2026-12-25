// MeshSonar offline journal core: see MSJournalCore.h.
#include "MSJournalCore.h"
#include <string.h>

namespace MSJ {

uint8_t crc8(const uint8_t* p, size_t n, uint8_t c) {
  for (size_t i = 0; i < n; i++) {
    c ^= p[i];
    for (int k = 0; k < 8; k++) c = (c & 0x80) ? (uint8_t)((c << 1) ^ 0x07) : (uint8_t)(c << 1);
  }
  return c;
}

static inline void put16(uint8_t* p, uint16_t v) { p[0] = v; p[1] = v >> 8; }
static inline void put32(uint8_t* p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
static inline uint16_t get16(const uint8_t* p) { return p[0] | (p[1] << 8); }
static inline uint32_t get32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }

static bool region_valid(const char* c) {
  for (int i = 0; i < 3; i++) { char x = c[i]; if (!((x >= 'A' && x <= 'Z') || (x >= '0' && x <= '9'))) return false; }
  return true;
}

// ------------------------------------------------------------------ regions
void Core::reg_add(const char* code, int d) {
  const char* c = code && code[0] ? code : "";
  int free_i = -1;
  for (int i = 0; i < NREG; i++) {
    if (i > 0 && !reg[i].code[0]) { if (free_i < 0) free_i = i; continue; }
    if (strcmp(reg[i].code, c) == 0) { reg[i].n = (int32_t)reg[i].n + d < 0 ? 0 : reg[i].n + d; return; }
  }
  if (d <= 0) {   // a code that fell into "*"
    for (int i = 1; i < NREG; i++) if (strcmp(reg[i].code, "*") == 0) { if (reg[i].n) reg[i].n--; return; }
    return;
  }
  if (free_i >= 0 && free_i < NREG - 1) { strncpy(reg[free_i].code, c, 3); reg[free_i].code[3] = 0; reg[free_i].n = d; return; }
  for (int i = 1; i < NREG; i++) if (strcmp(reg[i].code, "*") == 0) { reg[i].n += d; return; }
  strcpy(reg[NREG - 1].code, "*"); reg[NREG - 1].n = d;
}

int Core::regionCounts(RegionCount* out, int max) const {
  int k = 0;
  for (int i = 0; i < NREG && k < max; i++) if ((i == 0 || reg[i].code[0]) && reg[i].n) out[k++] = reg[i];
  return k;
}
uint32_t Core::waitingIn(const char* code) const {
  const char* c = code ? code : "";
  for (int i = 0; i < NREG; i++) if ((i == 0 || reg[i].code[0]) && strcmp(reg[i].code, c) == 0) return reg[i].n;
  return 0;
}
bool Core::regionPendingAny() const { return reg[0].n > 0; }

// ------------------------------------------------------------------ records
int Core::parse(const uint8_t* p, uint32_t room, Rec& r) const {
  if (room < REC_HDR || p[0] == 0xFF) return 0;
  if (p[0] != 0xA6) return -1;
  uint8_t len = p[2];
  if (len > RAW_MAX || REC_HDR + len > room) return -1;
  uint8_t c = crc8(p, 24); c = crc8(p + REC_HDR, len, c);
  if (c != p[24]) return -1;
  r.kind = p[1]; r.len = len; r.flags = p[3];
  r.seq = get32(p + 4); r.ts = get32(p + 8); r.ms = get16(p + 12);
  r.lat = (int32_t)get32(p + 14); r.lon = (int32_t)get32(p + 18);
  r.snr4 = (int8_t)p[22]; r.rssi = (int8_t)p[23];
  if (p[25] == 0xFF && p[26] == 0xFF && p[27] == 0xFF) r.region[0] = 0;
  else { memcpy(r.region, p + 25, 3); r.region[3] = 0; if (!region_valid(r.region)) r.region[0] = 0; }
  r.ack = p[28];
  memcpy(r.raw, p + REC_HDR, len);
  return (int)(REC_HDR + len);
}

bool Core::load(int s) {
  if (s == sb_sec && ix[s].ver == sb_ver) return true;
  if (!fl->read((uint32_t)s * SECTOR, sb, SECTOR)) { sb_sec = -1; return false; }
  sb_sec = s; sb_ver = ix[s].ver;
  return true;
}

void Core::scan_sector(int s) {
  SecIdx& x = ix[s];
  x.used = SEC_HDR; x.waiting = 0; x.nopos = 0; x.out = 0; x.last_seq = x.first_seq ? x.first_seq - 1 : 0; x.first_ts = 0;
  Rec r;
  uint32_t o = SEC_HDR;
  bool clean = true;
  while (o < SECTOR) {
    int n = parse(sb + o, SECTOR - o, r);
    if (n == 0) break;
    if (n < 0) { clean = false; break; }
    if (!x.first_ts) x.first_ts = r.ts ? r.ts : 1;
    x.last_seq = r.seq; x.out += OUT_HDR + r.len;
    if (r.seq >= next_seq) next_seq = r.seq + 1;
    if (r.waiting()) { x.waiting++; if (r.regionPending()) x.nopos++; reg_add(r.region, 1); }
    o += n;
  }
  x.used = (uint16_t)o;
  if (clean) for (uint32_t k = o; k < SECTOR; k++) if (sb[k] != 0xFF) { clean = false; break; }
  if (!clean) x.used = SECTOR;   // torn or foreign bytes: nothing more is written into this sector
}

bool Core::begin(Flash* f, SecIdx* idx, uint8_t* buf) {
  fl = f; ix = idx; sb = buf; sb_sec = -1;
  nsec = f->size() / SECTOR;
  head = -1; max_gen = 0; next_seq = 1; lost_n = expired_n = 0;
  memset(reg, 0, sizeof(reg));
  memset(ix, 0, sizeof(SecIdx) * nsec);
  for (uint32_t s = 0; s < nsec; s++) {
    uint8_t h[SEC_HDR];
    if (!fl->read(s * SECTOR, h, SEC_HDR)) continue;
    if (get32(h) != MAGIC || get32(h + 4) == 0 || get32(h + 4) == 0xFFFFFFFF) continue;
    ix[s].gen = get32(h + 4); ix[s].first_seq = get32(h + 8);
    if (ix[s].gen > max_gen) { max_gen = ix[s].gen; head = (int)s; }
  }
  for (uint32_t s = 0; s < nsec; s++) {
    if (!ix[s].gen) continue;
    if (!load((int)s)) { ix[s].gen = 0; continue; }
    scan_sector((int)s);
    if (ix[s].first_seq >= next_seq) next_seq = ix[s].first_seq + 1;
  }
  sb_sec = -1;
  return true;
}

// sectors in ring order: oldest first, the head last
static inline int ring_at(int head, uint32_t nsec, uint32_t k) { return (int)((head + 1 + k) % nsec); }

int Core::sec_of(uint32_t seq) const {
  if (head < 0) return -1;
  for (uint32_t k = 0; k < nsec; k++) {
    int s = ring_at(head, nsec, k);
    if (ix[s].gen && seq >= ix[s].first_seq && seq <= ix[s].last_seq) return s;
  }
  return -1;
}

void Core::forget_sector(int s) {   // the oldest sector is reused: its waiting records are lost
  SecIdx& x = ix[s];
  if (x.gen && x.waiting && load(s)) {
    Rec r; uint32_t o = SEC_HDR;
    while (o < x.used) { int n = parse(sb + o, SECTOR - o, r); if (n <= 0) break; if (r.waiting()) { reg_add(r.region, -1); lost_n++; } o += n; }
  }
  memset(&x, 0, sizeof(x));
  if (sb_sec == s) sb_sec = -1;
}

bool Core::open_next() {
  int s = head < 0 ? 0 : (int)((head + 1) % nsec);
  forget_sector(s);
  if (!fl->erase((uint32_t)s)) return false;
  uint8_t h[SEC_HDR];
  memset(h, 0xFF, sizeof(h));
  put32(h, MAGIC); put32(h + 4, ++max_gen); put32(h + 8, next_seq);
  if (!fl->write((uint32_t)s * SECTOR, h, SEC_HDR)) return false;
  SecIdx& x = ix[s];
  memset(&x, 0, sizeof(x));
  x.gen = max_gen; x.first_seq = next_seq; x.last_seq = next_seq - 1; x.used = SEC_HDR; x.ver = 1;
  head = s;
  return true;
}

uint32_t Core::append(Rec& r) {
  if (!fl) return 0;
  if (r.len > RAW_MAX) r.len = RAW_MAX;
  uint32_t need = REC_HDR + r.len;
  if (r.seq > next_seq) next_seq = r.seq;   // a seq given out ahead (the device wrapper numbers records when queued)
  if (head < 0 || ix[head].used + need > SECTOR) if (!open_next()) return 0;
  r.seq = next_seq;
  r.ack = 0xFF;
  uint8_t b[REC_HDR + RAW_MAX];
  b[0] = 0xA6; b[1] = r.kind; b[2] = r.len; b[3] = r.flags;
  put32(b + 4, r.seq); put32(b + 8, r.ts); put16(b + 12, r.ms);
  put32(b + 14, (uint32_t)r.lat); put32(b + 18, (uint32_t)r.lon);
  b[22] = (uint8_t)r.snr4; b[23] = (uint8_t)r.rssi;
  memcpy(b + REC_HDR, r.raw, r.len);
  uint8_t c = crc8(b, 24); b[24] = crc8(b + REC_HDR, r.len, c);
  if (r.region[0] && region_valid(r.region)) memcpy(b + 25, r.region, 3);
  else { memset(b + 25, 0xFF, 3); r.region[0] = 0; }
  b[28] = 0xFF;
  SecIdx& x = ix[head];
  if (!fl->write((uint32_t)head * SECTOR + x.used, b, need)) { x.used = SECTOR; return 0; }   // that sector is done
  x.used += need; x.out += OUT_HDR + r.len; x.ver++;
  x.last_seq = r.seq;
  if (!x.first_ts) x.first_ts = r.ts ? r.ts : 1;
  if (r.waiting()) { x.waiting++; if (r.regionPending()) x.nopos++; reg_add(r.region, 1); }
  next_seq++;
  return r.seq;
}

uint32_t Core::mark(uint32_t a, uint32_t b, uint8_t bits) {
  if (!fl || head < 0 || b < a) return 0;
  uint32_t changed = 0;
  for (uint32_t k = 0; k < nsec; k++) {
    int s = ring_at(head, nsec, k);
    SecIdx& x = ix[s];
    if (!x.gen || x.waiting == 0 || x.last_seq < a || x.first_seq > b) continue;
    if (!load(s)) continue;
    Rec r; uint32_t o = SEC_HDR;
    while (o < x.used) {
      int n = parse(sb + o, SECTOR - o, r);
      if (n <= 0) break;
      if (r.seq >= a && r.seq <= b && r.waiting()) {
        uint8_t v = (uint8_t)(r.ack & ~bits);
        if (fl->write((uint32_t)s * SECTOR + o + 28, &v, 1)) {
          sb[o + 28] = v;
          x.waiting--; if (r.regionPending() && x.nopos) x.nopos--;
          reg_add(r.region, -1);
          changed++;
        }
      }
      o += n;
    }
    x.ver++; sb_ver = x.ver;   // the cache was patched in place
    if (x.first_seq > b) break;
  }
  return changed;
}

bool Core::setRegion(uint32_t seq, const char* code) {
  if (!code || !region_valid(code)) return false;
  int s = sec_of(seq);
  if (s < 0 || !load(s)) return false;
  SecIdx& x = ix[s];
  Rec r; uint32_t o = SEC_HDR;
  while (o < x.used) {
    int n = parse(sb + o, SECTOR - o, r);
    if (n <= 0) return false;
    if (r.seq == seq) {
      if (!r.regionPending()) return false;
      if (!fl->write((uint32_t)s * SECTOR + o + 25, code, 3)) return false;
      memcpy(sb + o + 25, code, 3);
      if (r.waiting()) { if (x.nopos) x.nopos--; reg_add("", -1); reg_add(code, 1); }
      x.ver++; sb_ver = x.ver;
      return true;
    }
    o += n;
  }
  return false;
}

uint32_t Core::expire(uint32_t cutoff) {
  if (!fl || head < 0) return 0;
  uint32_t n0 = 0;
  for (uint32_t k = 0; k < nsec; k++) {
    int s = ring_at(head, nsec, k);
    SecIdx& x = ix[s];
    if (!x.gen) continue;
    if (x.first_ts >= cutoff) break;   // this and newer sectors start after the cutoff
    if (!x.waiting) continue;
    if (!load(s)) continue;
    Rec r; uint32_t o = SEC_HDR;
    while (o < x.used) {
      int n = parse(sb + o, SECTOR - o, r);
      if (n <= 0) break;
      if (r.waiting() && r.ts < cutoff) {
        uint8_t v = (uint8_t)(r.ack & ~A_DROPPED);
        if (fl->write((uint32_t)s * SECTOR + o + 28, &v, 1)) {
          sb[o + 28] = v; x.waiting--; if (r.regionPending() && x.nopos) x.nopos--; reg_add(r.region, -1); n0++;
        }
      }
      o += n;
    }
    x.ver++; sb_ver = x.ver;
  }
  expired_n += n0;
  return n0;
}

int Core::next(uint32_t from, bool waiting_only, Want want, void* ud, Rec& out, int budget, uint32_t* resume) {
  if (resume) *resume = from;
  if (!fl || head < 0) return -1;
  for (uint32_t k = 0; k < nsec; k++) {
    int s = ring_at(head, nsec, k);
    SecIdx& x = ix[s];
    if (!x.gen || x.last_seq < from || x.last_seq < x.first_seq) continue;
    if (waiting_only && !x.waiting) continue;
    if (budget-- <= 0) { if (resume) *resume = from > x.first_seq ? from : x.first_seq; return 0; }
    if (!load(s)) continue;
    uint32_t o = SEC_HDR;
    while (o < x.used) {
      int n = parse(sb + o, SECTOR - o, out);
      if (n <= 0) break;
      o += n;
      if (out.seq < from) continue;
      if (waiting_only && !out.waiting()) continue;
      if (want && !want(out, ud)) continue;
      return 1;
    }
    from = x.last_seq + 1;
    if (resume) *resume = from;
  }
  return -1;
}

int Core::prev(uint32_t from, bool waiting_only, Want want, void* ud, Rec& out, int budget, uint32_t* resume) {
  if (resume) *resume = from;
  if (!fl || head < 0) return -1;
  for (uint32_t k = nsec; k-- > 0;) {
    int s = ring_at(head, nsec, k);
    SecIdx& x = ix[s];
    if (!x.gen || x.first_seq > from || x.last_seq < x.first_seq) continue;
    if (waiting_only && !x.waiting) continue;
    if (budget-- <= 0) { if (resume) *resume = from < x.last_seq ? from : x.last_seq; return 0; }
    if (!load(s)) continue;
    // records in a sector are in seq order: keep the last match <= from
    bool found = false; Rec r; uint32_t o = SEC_HDR;
    while (o < x.used) {
      int n = parse(sb + o, SECTOR - o, r);
      if (n <= 0) break;
      o += n;
      if (r.seq > from) break;
      if (waiting_only && !r.waiting()) continue;
      if (want && !want(r, ud)) continue;
      out = r; found = true;
    }
    if (found) return 1;
    if (x.first_seq == 0) return -1;
    from = x.first_seq - 1;
    if (resume) *resume = from;
  }
  return -1;
}

uint32_t Core::outSize() const { uint32_t n = 0; for (uint32_t s = 0; s < nsec; s++) n += ix[s].out; return n; }
bool Core::outSeek(uint32_t off, uint32_t& start, uint32_t& seq) const {
  uint32_t at = 0;
  if (head >= 0) for (uint32_t k = 0; k < nsec; k++) {
    const SecIdx& x = ix[ring_at(head, nsec, k)];
    if (off < at + x.out) { start = at; seq = x.first_seq; return true; }
    at += x.out;
  }
  return false;
}

uint32_t Core::waiting() const { uint32_t n = 0; for (uint32_t s = 0; s < nsec; s++) n += ix[s].waiting; return n; }
uint32_t Core::firstWaitingSeq() const {
  if (head < 0) return 0;
  for (uint32_t k = 0; k < nsec; k++) { int s = ring_at(head, nsec, k); if (ix[s].gen && ix[s].waiting) return ix[s].first_seq; }
  return 0;
}
uint32_t Core::lastWaitingSeq() const {
  if (head < 0) return 0;
  for (uint32_t k = nsec; k-- > 0;) { int s = ring_at(head, nsec, k); if (ix[s].gen && ix[s].waiting) return ix[s].last_seq; }
  return 0;
}
uint32_t Core::oldestWaitingTs() const {
  if (head < 0) return 0;
  for (uint32_t k = 0; k < nsec; k++) { int s = ring_at(head, nsec, k); if (ix[s].gen && ix[s].waiting) return ix[s].first_ts; }
  return 0;
}
uint32_t Core::usedSectors() const { uint32_t n = 0; for (uint32_t s = 0; s < nsec; s++) if (ix[s].gen) n++; return n; }
uint32_t Core::bytesUsed() const { uint32_t n = 0; for (uint32_t s = 0; s < nsec; s++) if (ix[s].gen) n += ix[s].used; return n; }
int Core::usedSectorAt(uint32_t want) const {
  if (head < 0) return -1;
  uint32_t i = 0;
  for (uint32_t k = 0; k < nsec; k++) { int s = ring_at(head, nsec, k); if (ix[s].gen) { if (i == want) return s; i++; } }
  return -1;
}

}  // namespace MSJ
