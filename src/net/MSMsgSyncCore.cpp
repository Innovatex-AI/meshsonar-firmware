// MeshSonar Firmware (GPL-3.0). See MSMsgSyncCore.h.
#include "MSMsgSyncCore.h"
#include "../ui/MSUtf8.h"
#include <string.h>
#include <algorithm>

namespace MSMsgSyncCore {

static void put32(uint8_t* p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }

static size_t payload(const Rec& r, uint8_t* p) {   // u8 n, sender, text
  size_t n = strnlen(r.sender, 23), t = strnlen(r.text, 163);
  p[0] = (uint8_t)n; memcpy(p + 1, r.sender, n); memcpy(p + 1 + n, r.text, t);
  return 1 + n + t;
}

int recParts(const Rec& r) {
  uint8_t p[1 + 23 + 163];
  return (int)((payload(r, p) + PART_MAX - 1) / PART_MAX);
}

size_t recFrame(const Rec& r, int part, uint8_t* out) {
  uint8_t p[1 + 23 + 163];
  size_t total = payload(r, p), off = (size_t)part * PART_MAX;
  if (off >= total) return 0;
  size_t take = total - off > PART_MAX ? PART_MAX : total - off;
  out[0] = PUSH_REC; put32(out + 1, r.id);
  out[5] = r.kind; out[6] = r.status; out[7] = r.flags; out[8] = (uint8_t)r.snr4; out[9] = r.hops;
  memcpy(out + 10, r.key, 6);
  put32(out + 16, r.ts); put32(out + 20, r.sender_ts);
  out[24] = (uint8_t)part; out[25] = (uint8_t)((total + PART_MAX - 1) / PART_MAX); out[26] = (uint8_t)total;
  memcpy(out + REC_HDR, p + off, take);
  return REC_HDR + take;
}

void Session::get(uint32_t from, uint8_t max) {
  _asked = _page = true;
  _from = from; _max = max ? max : DEFAULT_MAX;
  _last = 0; _sent = 0; _part = 0;
}

void Session::changed(uint32_t id, uint32_t now_ms) {
  if (!_asked || !id) return;
  if (!_low_set) { _low_set = true; _low = id; _low_ms = now_ms; }
  else if (id < _low) _low = id;
}

size_t Session::next(Book& b, uint8_t* out, uint32_t now_ms) {
  if (_page) {
    int n = b.count();
    Rec r;
    bool found = false;
    for (int i = 0; i < n && !found; i++) {
      uint32_t id = b.idAt(i);
      if (id < _from) continue;
      if (id != _from) { _from = id; _part = 0; }   // the record a part belonged to left the ring, or a gap in the ids
      if (b.get(i, r)) found = true; else _from = id + 1;
    }
    if (found && _sent < _max) {
      size_t len = recFrame(r, _part, out);
      if (++_part >= recParts(r)) { _part = 0; _last = r.id; _from = r.id + 1; _sent++; }
      return len;
    }
    _page = false;
    out[0] = PUSH_DONE;
    put32(out + 1, _last); put32(out + 5, n ? b.idAt(n - 1) : 0); put32(out + 9, n ? b.idAt(0) : 0);
    put32(out + 13, b.storeId());
    out[17] = found ? 1 : 0; out[18] = _sent;
    return 19;
  }
  if (_low_set && now_ms - _low_ms >= CHANGED_SETTLE_MS) {
    _low_set = false;
    int n = b.count();
    out[0] = PUSH_CHANGED; put32(out + 1, _low); put32(out + 5, n ? b.idAt(n - 1) : 0);
    return 9;
  }
  return 0;
}

// ---------------------------------------------------------------- the phone's messages for the radio
static uint32_t get32(const uint8_t* p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

void Stage::clear() {
  if (_p) { _free(_p); _p = nullptr; }
  for (auto& b : _block) if (b) { _free(b); b = nullptr; }
  _n = 0; _nomem = false;
}

bool Stage::add(const uint8_t* h, const uint8_t* p, size_t n) {   // p: u8 name length, name, text
  size_t name = p[0];
  if (name + 1 > n || _n >= MAX) return false;
  Staged*& b = _block[_n / BLOCK];
  if (!b) { b = (Staged*)_alloc(sizeof(Staged) * BLOCK); if (!b) { _nomem = true; return false; } }
  Staged& r = b[_n % BLOCK];
  memset(&r, 0, sizeof(r));
  r.kind = h[5]; r.status = h[6]; r.flags = h[7]; r.snr4 = (int8_t)h[8]; r.hops = h[9];
  memcpy(r.key, h + 10, 6);
  r.ts = get32(h + 16); r.sender_ts = get32(h + 20);
  char t[256];
  memcpy(t, p + 1, name); t[name] = 0; utf8_copy(r.sender, t, sizeof(r.sender));
  memcpy(t, p + 1 + name, n - 1 - name); t[n - 1 - name] = 0; utf8_copy(r.text, t, sizeof(r.text));
  _n++;
  return true;
}

bool Stage::put(const uint8_t* f, size_t n) {
  if (n <= REC_HDR || n > OUT_MAX || f[0] != CMD_PUT) return false;
  uint8_t part = f[24], parts = f[25];
  size_t total = f[26], take = n - REC_HDR;
  if (_p && _p->next && (part != _p->next || parts != _p->hdr[25] || total != _p->hdr[26] || memcmp(f + 1, _p->hdr + 1, 23) != 0)) _p->next = 0;
  if (total == 0 || parts != (total + PART_MAX - 1) / PART_MAX || part >= parts) return false;
  size_t off = (size_t)part * PART_MAX;
  if (take != (total - off > PART_MAX ? PART_MAX : total - off)) { if (_p) _p->next = 0; return false; }
  if (parts == 1) return add(f, f + REC_HDR, total);
  if (part == 0) {
    if (!_p) { _p = (Partial*)_alloc(sizeof(Partial)); if (!_p) { _nomem = true; return false; } }
    memcpy(_p->hdr, f, REC_HDR);
  } else if (!_p || _p->next != part) return false;   // its first part was lost
  memcpy(_p->buf + off, f + REC_HDR, take);
  _p->next = part + 1;
  if (_p->next < parts) return true;
  _p->next = 0;
  return add(_p->hdr, _p->buf, total);
}

// The radio and MeshCore cut long texts: a long one also matches when it is the beginning of the other. A short one
// ("ok", "okay") must be equal.
static const size_t CUT_MIN = 100;
static bool sameText(const char* a, const char* b) {
  size_t i = 0;
  while (a[i] && a[i] == b[i]) i++;
  return a[i] == b[i] || (i >= CUT_MIN && (!a[i] || !b[i]));
}
static bool sameChat(uint8_t conv, const uint8_t* a, const uint8_t* b) { return conv ? memcmp(a + 1, b + 1, 5) == 0 : memcmp(a, b, 6) == 0; }
static bool within(uint32_t a, uint32_t b, uint32_t s) { return a > b ? a - b <= s : b - a <= s; }

bool sameMessage(const Item& a, const Item& b) {
  if (a.kind != b.kind || !sameChat(convOf(a.kind), a.key, b.key)) return false;
  if (a.sender_ts && b.sender_ts) { if (a.sender_ts != b.sender_ts) return false; }
  else if (!within(a.ts, b.ts, 600)) return false;   // a side without the sender's time: by when it was received
  return sameText(a.text, b.text);
}

static const uint8_t GONE = 0xFF;   // as a kind: does not fit any more

int mergePlan(const Item* have, int nh, Item* add, int na, int keep, Item* out, int& added) {
  added = 0;
  int n = 0;
  for (int i = 0; i < na; i++) {
    bool drop = add[i].flags & MF_SKIP || add[i].kind > 4 || !add[i].text[0];
    for (int j = 0; j < nh && !drop; j++) drop = sameMessage(have[j], add[i]);
    for (int j = 0; j < n && !drop; j++) drop = sameMessage(add[j], add[i]);   // sent twice
    if (!drop) { Item t = add[i]; add[n++] = t; }
  }
  if (!n) return 0;
  std::sort(add, add + n, [](const Item& a, const Item& b) { return a.ts != b.ts ? a.ts < b.ts : a.src < b.src; });
  // The place of a new message: where the fewest stored ones are on the wrong side of it. With stored times in order that
  // is after the last one not newer; one stored time from a wrong clock does not drag everything to its side. Later times
  // never get an earlier place, so one pass over the places is enough.
  int w = 0, from = 0, chats = 0;
  auto chat = [](const Item& x) { return !(x.flags & MF_DELETED) && convOf(x.kind) == 0; };
  auto emit = [&](const Item& x) { out[w++] = x; if (chat(x)) chats++; };
  for (int i = 0; i < n; i++) {
    int score = 0, best = 0, at = from;
    for (int p = from; p < nh; p++) {
      score += have[p].ts > add[i].ts ? 1 : -1;
      if (score <= best) { best = score; at = p + 1; }
    }
    while (from < at) emit(have[from++]);
    emit(add[i]);
  }
  while (from < nh) emit(have[from++]);

  // What no longer fits, one at a time from the oldest: the same choice as UITask::ringTake.
  int over = w - keep, others = w - chats, lo = 0, other = 0;
  for (; over > 0; over--) {
    while (out[lo].kind == GONE) lo++;
    int gone = lo;
    if (chat(out[lo]) && chats < CHAT_KEEP && others > 0) {
      if (other < lo) other = lo;
      while (out[other].kind == GONE || chat(out[other])) other++;
      gone = other;
    }
    if (chat(out[gone])) chats--; else others--;
    out[gone].kind = GONE;
  }
  int kept = 0;
  for (int i = 0; i < w; i++) if (out[i].kind != GONE) { out[kept++] = out[i]; if (!out[i].id) added++; }
  return kept;
}

int mergeMark(const Item* out, int n, uint8_t conv, const uint8_t key[6], uint32_t was) {
  auto mine = [&](const Item& m) { return !(m.flags & (MF_DELETED | MF_SKIP)) && convOf(m.kind) == conv && memcmp(m.key, key, 6) == 0; };
  int mark = -1;
  for (int i = 0; i < n; i++) if (out[i].id && out[i].id <= was && mine(out[i])) mark = i;
  bool any = mark >= 0;
  int m = mark;
  for (int i = mark + 1; i < n; i++) {
    if (!mine(out[i])) continue;
    if (incoming(out[i].kind)) {
      if (out[i].id || !(out[i].flags & MF_READ)) break;
      any = true;
    }
    m = i;
  }
  return any ? m : -1;   // only messages of our own: no mark needed
}

size_t putAckFrame(const PutAck& a, uint8_t* o) {
  o[0] = PUSH_PUT_ACK; o[1] = a.op; o[2] = a.ok ? 1 : 0;
  o[3] = (uint8_t)a.staged; o[4] = a.staged >> 8; o[5] = (uint8_t)a.added; o[6] = a.added >> 8; o[7] = (uint8_t)a.room; o[8] = a.room >> 8;
  put32(o + 9, a.store_id); put32(o + 13, a.newest_id);
  return PUT_ACK_LEN;
}

}  // namespace MSMsgSyncCore
