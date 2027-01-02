#include "StatsPushCodec.h"
#include <string.h>

namespace statspush {
namespace {

struct W {
  uint8_t b[MAX_BODY];
  int n = 0;
  void u8(uint32_t v) { if (n < MAX_BODY) b[n++] = (uint8_t)v; }
  void u16(uint32_t v) { u8(v); u8(v >> 8); }
  void u24(uint32_t v) { u16(v); u8(v >> 16); }
  void u32(uint32_t v) { u16(v); u16(v >> 16); }
};

// 20 mV steps from 2.00 V: 1..255 = 2.02 .. 7.10 V, 0 = no reading
uint8_t volt(uint16_t mv) {
  if (mv == 0) return 0;
  int v = ((int)mv - 2000 + 10) / 20;
  return v < 1 ? 1 : v > 255 ? 255 : (uint8_t)v;
}

}  // namespace

bool Part::add(Section id, const uint8_t* data, int n) {
  if (n < 0 || n > 255 || n + 2 > room()) return false;
  body_[len_++] = id;
  body_[len_++] = (uint8_t)n;
  memcpy(&body_[len_], data, n);
  len_ += n;
  return true;
}

void Report::clear() {
  for (int i = 0; i < MAX_PARTS; i++) p_[i].clear();
  parts_ = 0;
}

bool Report::add(Section id, const uint8_t* data, int n) {
  for (int i = 0; i < MAX_PARTS; i++) {
    if (p_[i].add(id, data, n)) {
      if (i + 1 > parts_) parts_ = i + 1;
      return true;
    }
  }
  return false;
}

bool Report::addBasic(const Basic& b) {
  W w;
  w.u8(volt(b.batt_mv)); w.u8(volt(b.batt_min_mv)); w.u8(volt(b.batt_max_mv));
  w.u8((uint8_t)b.temp_c);
  w.u16(b.uptime_h);
  w.u16(b.restarts); w.u8(b.reset_reason);
  w.u8(b.fw_major); w.u8(b.fw_minor); w.u8(b.fw_patch); w.u8(b.fw_build);
  w.u8((uint8_t)b.noise_dbm);
  w.u24(b.tx_air_s); w.u24(b.rx_air_s); w.u24(b.recv); w.u24(b.sent);
  w.u16(b.rx_errors);
  w.u8(b.queue);
  const char* name = b.board ? b.board : "";
  for (int i = 0; i < 20 && name[i]; i++) w.u8(name[i]);
  return add(SEC_BASIC, w.b, w.n);
}

bool Report::addLink(const Link& l) {
  W w;
  w.u8((uint8_t)l.rssi); w.u8((uint8_t)l.snr_x4);
  w.u16(l.sent_flood); w.u16(l.sent_direct); w.u16(l.recv_flood); w.u16(l.recv_direct);
  w.u16(l.direct_dups); w.u16(l.flood_dups);
  return add(SEC_LINK, w.b, w.n);
}

bool Report::addRadio(const Radio& r) {
  W w;
  w.u32(r.freq_khz); w.u16(r.bw_100hz); w.u8(r.sf); w.u8(r.cr); w.u8((uint8_t)r.tx_dbm);
  w.u8(r.repeat); w.u8(r.flood_max); w.u8(r.flood_max_unscoped); w.u8(r.flood_max_advert);
  w.u8(r.advert_min_half); w.u8(r.flood_advert_h); w.u8(r.path_hash_mode); w.u8(r.airtime_x10);
  return add(SEC_RADIO, w.b, w.n);
}

bool Report::addRegions(const char* names) {
  int n = names ? (int)strlen(names) : 0;
  if (n == 0) return false;
  if (n > 40) {  // cut at a whole name
    n = 40;
    while (n > 0 && names[n] != ',') n--;
  }
  return n > 0 && add(SEC_REGIONS, (const uint8_t*)names, n);
}

bool Report::addGps(bool present, bool fix, uint8_t sats) {
  uint8_t b[2] = { (uint8_t)((present ? 1 : 0) | (fix ? 2 : 0)), sats };
  return add(SEC_GPS, b, 2);
}

bool Report::addMemory(uint16_t heap_kb, uint16_t fs_free_kb) {
  W w;
  w.u16(heap_kb); w.u16(fs_free_kb);
  return add(SEC_MEMORY, w.b, w.n);
}

bool Report::addWifi(int8_t rssi, bool connected) {
  uint8_t b[2] = { (uint8_t)rssi, (uint8_t)(connected ? 1 : 0) };
  return add(SEC_WIFI, b, 2);
}

bool Report::addAlert(Alert a, int16_t value) {
  uint8_t b[3] = { a, (uint8_t)value, (uint8_t)((uint16_t)value >> 8) };
  return add(SEC_ALERT, b, 3);
}

int Report::addNeighbors(const Neighbor* list, int count, int offset) {
  if (count <= 0) return 0;
  if (offset < 0 || offset >= count) offset = 0;
  int done = 0;
  for (int i = 0; i < MAX_PARTS && done < count; i++) {
    int fit = (p_[i].room() - 2 - 1) / 6;  // section header, total count
    if (fit <= 0) continue;
    uint8_t b[MAX_BODY];
    int n = 0;
    b[n++] = count > 255 ? 255 : (uint8_t)count;
    for (int k = 0; k < fit && done < count; k++, done++) {
      const Neighbor& nb = list[(offset + done) % count];
      memcpy(&b[n], nb.prefix, 4);
      n += 4;
      b[n++] = (uint8_t)nb.snr_x4;
      b[n++] = nb.age_10min;
    }
    p_[i].add(SEC_NEIGHBORS, b, n);
    if (i + 1 > parts_) parts_ = i + 1;
  }
  return done;
}

int frame(uint8_t* out, Kind kind, const Report& r, int i, const uint8_t* pub_key, uint32_t time) {
  int n = 0;
  out[n++] = (uint8_t)((VERSION << 4) | kind);
  out[n++] = (uint8_t)((i << 4) | r.parts());
  memcpy(&out[n], pub_key, 6);
  n += 6;
  out[n++] = (uint8_t)time; out[n++] = (uint8_t)(time >> 8);
  out[n++] = (uint8_t)(time >> 16); out[n++] = (uint8_t)(time >> 24);
  memcpy(&out[n], r.part(i).body(), r.part(i).size());
  return n + r.part(i).size();
}

int signedMessage(uint8_t* out, const uint8_t* framed, int framed_len) {
  out[0] = (uint8_t)(DATA_TYPE & 0xFF);
  out[1] = (uint8_t)(DATA_TYPE >> 8);
  memcpy(&out[2], framed, framed_len);
  return framed_len + 2;
}

}  // namespace statspush
