// MeshSonar Firmware (GPL-3.0). See MSMsgSyncCore.h.
#include "MSMsgSyncCore.h"
#include <string.h>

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

}  // namespace MSMsgSyncCore
