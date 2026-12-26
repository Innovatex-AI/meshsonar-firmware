// MeshSonar Firmware (GPL-3.0). See MSInboxCore.h.
#include "MSInboxCore.h"
#include <string.h>

namespace MSInboxCore {

int convert(const uint8_t* in, int n, uint8_t* out, int cap, uint8_t ver) {
  if (n < 1 || !isMessage(in[0])) return 0;
  uint8_t c = in[0];
  bool v3in = c == RESP_CONTACT_MSG_V3 || c == RESP_CHANNEL_MSG_V3;
  bool legacy_in = c == RESP_CONTACT_MSG || c == RESP_CHANNEL_MSG;
  if (c == RESP_CHANNEL_DATA || (ver >= 3 && v3in) || (ver < 3 && legacy_in)) {   // already right
    if (n > cap) return 0;
    memcpy(out, in, n);
    return n;
  }
  if (ver >= 3) {   // legacy -> V3: no SNR known
    if (n + 3 > cap || n + 3 > FRAME_CAP) return 0;
    out[0] = c == RESP_CONTACT_MSG ? RESP_CONTACT_MSG_V3 : RESP_CHANNEL_MSG_V3;
    out[1] = 0; out[2] = 0; out[3] = 0;
    memcpy(out + 4, in + 1, n - 1);
    return n + 3;
  }
  if (n < 4 || n - 3 > cap) return 0;   // V3 -> legacy
  out[0] = c == RESP_CONTACT_MSG_V3 ? RESP_CONTACT_MSG : RESP_CHANNEL_MSG;
  memcpy(out + 1, in + 4, n - 4);
  return n - 3;
}

void Box::begin(Frame* storage, int c) {
  q = storage; cap = c; head = 0; n = 0;
  for (auto& s : infl) s.used = false;
  _dirty = false;
}

int Box::inFlight() const {
  int k = 0;
  for (const auto& s : infl) if (s.used) k++;
  return k;
}

Box::Slot* Box::slot(const void* link, bool create) {
  for (auto& s : infl) if (s.used && s.link == link) return &s;
  if (!create) return nullptr;
  for (auto& s : infl) if (!s.used) { s.used = true; s.link = link; return &s; }
  return nullptr;
}

void Box::removeAt(int i) {   // shift the older ones up one place: the ring keeps its order
  for (int k = i; k > 0; k--) at(k) = at(k - 1);
  head = (head + 1) % cap;
  n--;
}

// "MS:<id>", also with the sender's position behind it ("MM:O_L2VS7sTA:39.99497,-82.97965")
bool pingShape(const char* t, size_t n) {
  for (size_t i = 3; i < n; i++) if (t[i] == ':') {
    size_t p = i + 1; bool comma = false;
    for (; p < n && ((t[p] >= '0' && t[p] <= '9') || t[p] == '.' || t[p] == '-' || t[p] == ',' || t[p] == ' '); p++) comma |= t[p] == ',';
    if (p < n || !comma) return false;
    n = i; break;
  }
  if (n < 9 || n > 27 || !(t[0] >= 'A' && t[0] <= 'Z' && t[1] >= 'A' && t[1] <= 'Z' && t[2] == ':')) return false;
  for (size_t i = 3; i < n; i++) {
    char c = t[i];
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '-')) return false;
  }
  return true;
}

bool Box::isPing(const Frame& f) const {   // V3 channel frame: code, snr, 2 reserved, slot, path, type, timestamp 4, "Name: text"
  if (f.buf[0] != RESP_CHANNEL_MSG_V3 || f.len <= 11 || !pingSlot || !pingSlot(f.buf[4])) return false;
  const char* t = (const char*)f.buf + 11;
  size_t len = f.len - 11;
  for (size_t i = 0; i + 1 < len; i++) if (t[i] == ':' && t[i + 1] == ' ') { t += i + 2; len -= i + 2; break; }
  return pingShape(t, len);
}

// As MeshCore's own list: the oldest channel message makes room, and with only direct messages waiting the new one is not
// kept. false = no room was made.
bool Box::makeRoom(bool for_ping) {
  if (n < cap) return true;
  for (int i = 0; i < n; i++) if (isPing(at(i))) { removeAt(i); dropped_pings++; return true; }
  if (for_ping) { dropped_pings++; return false; }
  for (int i = 0; i < n; i++) if (isChannel(at(i).buf[0])) { removeAt(i); dropped++; return true; }
  dropped++;
  return false;
}

bool Box::pushBack(const uint8_t* f, int len) {
  if (!q || cap <= 0) return false;
  Frame tmp;
  int m = convert(f, len, tmp.buf, FRAME_CAP, 3);
  if (m <= 0) return false;
  tmp.len = (uint8_t)m;
  if (!makeRoom(isPing(tmp))) return true;   // taken from MeshCore, not kept
  at(n) = tmp;
  n++;
  _dirty = true;
  return true;
}

bool Box::pushFront(const Frame& f) {
  if (!q || cap <= 0) return false;
  if (!makeRoom(false)) removeAt(n - 1);   // it was here before the newest one
  head = (head + cap - 1) % cap;
  q[head] = f;
  n++;
  _dirty = true;
  return true;
}

bool Box::push(const uint8_t* f, int len) {
  if (!pushBack(f, len)) return false;
  pushed++;
  return true;
}

int Box::onSync(const void* link, uint8_t ver, uint8_t* out) {
  Slot* s = slot(link, false);
  if (s) { s->used = false; confirmed++; _dirty = true; }   // it asked for the next one: the last one arrived
  while (n > 0) {
    Frame f = at(0);
    head = (head + 1) % cap;
    n--;
    _dirty = true;
    int m = convert(f.buf, f.len, out, FRAME_CAP, ver);
    if (m <= 0) { dropped++; continue; }   // cannot be told in this version (never for MeshCore's own frames)
    Slot* d = slot(link, true);
    if (!d) { pushFront(f); return 0; }   // no slot (more links than MAX_LINKS): let MeshCore answer
    d->f = f;
    served++;
    return m;
  }
  return 0;
}

void Box::onPassReply(const void* link, const uint8_t* f, int len) {
  if (len < 1 || !isMessage(f[0])) return;
  Slot* d = slot(link, true);
  if (!d) return;
  int m = convert(f, len, d->f.buf, FRAME_CAP, 3);
  if (m <= 0) { d->used = false; return; }
  d->f.len = (uint8_t)m;
  pushed++; served++;
  _dirty = true;
}

void Box::linkLost(const void* link) {
  Slot* s = slot(link, false);
  if (!s) return;
  s->used = false;
  pushFront(s->f);
  requeued++;
}

size_t Box::serialize(uint8_t* out, size_t ocap) const {
  if (ocap < 8) return 0;
  size_t o = 0;
  out[o++] = 'M'; out[o++] = 'S'; out[o++] = 'I'; out[o++] = 'B'; out[o++] = 1;   // magic, version
  size_t cnt_at = o; o += 2; out[o++] = 0;
  uint16_t cnt = 0;
  auto put = [&](const Frame& f) {
    if (o + 1 + f.len > ocap) return;
    out[o++] = f.len; memcpy(out + o, f.buf, f.len); o += f.len; cnt++;
  };
  for (const auto& s : infl) if (s.used) put(s.f);
  for (int i = 0; i < n; i++) put(at(i));
  out[cnt_at] = (uint8_t)(cnt & 0xFF); out[cnt_at + 1] = (uint8_t)(cnt >> 8);
  return o;
}

bool Box::load(const uint8_t* in, size_t len) {
  if (len < 8 || memcmp(in, "MSIB", 4) != 0 || in[4] != 1) return false;
  uint16_t cnt = (uint16_t)(in[5] | (in[6] << 8));
  size_t o = 8;
  for (uint16_t i = 0; i < cnt && o < len; i++) {
    uint8_t l = in[o++];
    if (l == 0 || o + l > len) break;
    pushBack(in + o, l);
    o += l;
  }
  _dirty = false;
  return true;
}

}  // namespace MSInboxCore
