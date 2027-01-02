// MeshSonar Firmware (GPL-3.0). T-Deck: the people records and the heard list (MSPeople.h).
#ifdef MS_TDECK_UI
#include "MSPeople.h"
#include <string.h>

namespace MSPeople {
size_t clean(char* out, size_t cap, const char* in) {
  size_t o = 0; const uint8_t* s = (const uint8_t*)(in ? in : "");
  while (*s) {
    int n = *s < 0x80 ? 1 : (*s & 0xE0) == 0xC0 && *s >= 0xC2 ? 2 : (*s & 0xF0) == 0xE0 ? 3 : (*s & 0xF8) == 0xF0 && *s < 0xF5 ? 4 : 0;
    bool ok = n > 0 && !(n == 1 && (*s < 0x20 || *s == 0x7F));
    for (int i = 1; ok && i < n; i++) ok = (s[i] & 0xC0) == 0x80;
    if (!ok) { s++; continue; }
    if (o + n >= cap) break;
    memcpy(out + o, s, n); o += n; s += n;
  }
  out[o] = 0;
  return o;
}
bool sameName(const char* a, const char* b) {
  for (;; a++, b++) {
    uint8_t x = *a, y = *b;
    if (x >= 'A' && x <= 'Z') x += 32;
    if (y >= 'A' && y <= 'Z') y += 32;
    if (x != y) return false;
    if (!x) return true;
  }
}
static uint32_t sum(const uint8_t* p, size_t n) { uint32_t h = 2166136261u; while (n--) h = (h ^ *p++) * 16777619u; return h; }
static void put32(uint8_t* p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = v >> (8 * i); }
static uint32_t get32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

// ---- records
Rec* Store::mut(const uint8_t* k) { for (int i = 0; i < n_; i++) if (!memcmp(r_[i].key, k, 6)) return &r_[i]; return nullptr; }
const Rec* Store::find(const uint8_t* k) const { return const_cast<Store*>(this)->mut(k); }
const Rec* Store::byName(const char* real, size_t cut) const {
  size_t n = strlen(real); if (!n) return nullptr;
  for (int i = 0; i < n_; i++) if (!strcmp(r_[i].real, real) || (n + 3 >= cut && strlen(r_[i].real) > cut && !strncmp(r_[i].real, real, n))) return &r_[i];
  return nullptr;
}
bool Store::set(const uint8_t* k, const char* nick, const char* note, int bl) {
  Rec* r = mut(k);
  if (!r) {
    if ((!nick || !*nick) && (!note || !*note) && bl <= 0) return true;   // nothing to keep
    if (n_ >= max_) return false;
    r = &r_[n_++]; memset(r, 0, sizeof(*r)); memcpy(r->key, k, 6);
  }
  if (nick) clean(r->nick, sizeof(r->nick), nick);
  if (note) clean(r->note, sizeof(r->note), note);
  if (bl >= 0) { blocked_ += (bl != 0) - (r->blocked != 0); r->blocked = bl != 0; }
  if (!r->nick[0] && !r->note[0] && !r->blocked) { int i = r - r_; memmove(r, r + 1, (n_ - i - 1) * sizeof(Rec)); n_--; }
  dirty = true;
  return true;
}
bool Store::realName(const uint8_t* k, const char* name) {
  Rec* r = mut(k); if (!r || !name || !*name || !strcmp(r->real, name)) return false;
  strncpy(r->real, name, 31); r->real[31] = 0; dirty = true;
  return true;
}
// "MSP1", count 2, then per record: key 6, flags 1, and nick, note, real as length + bytes; a check sum at the end
size_t Store::encode(uint8_t* out, size_t cap) const {
  size_t n = 10; for (int i = 0; i < n_; i++) n += 10 + strlen(r_[i].nick) + strlen(r_[i].note) + strlen(r_[i].real);
  if (!out) return n;
  if (n > cap) return 0;
  memcpy(out, "MSP1", 4); out[4] = n_; out[5] = n_ >> 8; size_t o = 6;
  for (int i = 0; i < n_; i++) {
    const Rec& r = r_[i]; memcpy(out + o, r.key, 6); o += 6; out[o++] = r.blocked;
    const char* const T[3] = { r.nick, r.note, r.real };
    for (const char* s : T) { uint8_t l = strlen(s); out[o++] = l; memcpy(out + o, s, l); o += l; }
  }
  put32(out + o, sum(out, o));
  return o + 4;
}
bool Store::decode(const uint8_t* in, size_t n) {
  n_ = blocked_ = 0;
  if (n < 10 || memcmp(in, "MSP1", 4)) return false;
  bool good = get32(in + n - 4) == sum(in, n - 4);
  int c = in[4] | in[5] << 8; size_t o = 6, e = n - 4;
  for (int i = 0; i < c && n_ < max_; i++) {
    if (o + 7 > e) return false;
    Rec& r = r_[n_]; memset(&r, 0, sizeof(r)); memcpy(r.key, in + o, 6); r.blocked = in[o + 6] & 1; o += 7;
    char* d[3] = { r.nick, r.note, r.real }; static const size_t M[3] = { NICK, NOTE, 31 };
    for (int k = 0; k < 3; k++) {
      if (o >= e) return false;
      size_t l = in[o++]; if (l > M[k] || o + l > e) return false;
      memcpy(d[k], in + o, l); o += l;
    }
    blocked_ += r.blocked; n_++;
  }
  return good;
}

// ---- heard
const Heard* HeardList::find(const uint8_t* k, int len) const { for (int i = 0; i < n_; i++) if (!memcmp(h_[i].key, k, len)) return &h_[i]; return nullptr; }
void HeardList::add(const Heard& x) {
  Heard v = x; int i = 0;
  for (; i < n_; i++) if (!memcmp(h_[i].key, x.key, 32)) {
    v.seen |= h_[i].seen;
    if (!v.lat && !v.lon) { v.lat = h_[i].lat; v.lon = h_[i].lon; }
    break;
  }
  if (i == n_) { if (n_ < max_) n_++; else i = n_ - 1; }
  memmove(h_ + 1, h_, i * sizeof(Heard));
  h_[0] = v; dirty = true;
}
void HeardList::seenAll() { for (int i = 0; i < n_; i++) if (!h_[i].seen) { h_[i].seen = 1; dirty = true; } }
int HeardList::unseen() const { int c = 0; for (int i = 0; i < n_; i++) c += !h_[i].seen; return c; }
size_t HeardList::encode(uint8_t* out, size_t cap) const {
  size_t n = 6 + n_ * sizeof(Heard) + 4;
  if (!out) return n;
  if (n > cap) return 0;
  memcpy(out, "MSH1", 4); out[4] = n_; out[5] = n_ >> 8; memcpy(out + 6, h_, n_ * sizeof(Heard));
  put32(out + n - 4, sum(out, n - 4));
  return n;
}
bool HeardList::decode(const uint8_t* in, size_t n) {
  n_ = 0;
  if (n < 10 || memcmp(in, "MSH1", 4) || get32(in + n - 4) != sum(in, n - 4)) return false;
  int c = in[4] | in[5] << 8; if (n != 10 + c * sizeof(Heard)) return false;
  n_ = c < max_ ? c : max_; memcpy(h_, in + 6, n_ * sizeof(Heard));
  for (int i = 0; i < n_; i++) h_[i].name[31] = 0;
  return true;
}
}
#endif
