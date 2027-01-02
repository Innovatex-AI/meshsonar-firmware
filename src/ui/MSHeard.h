// MeshSonar Firmware (GPL-3.0). T-Deck: what this radio heard, kept for the Analyze tab. Every packet is counted once into
// five-minute, hour and day counters (PSRAM, saved every two hours), so a day or a week can be shown without reading a log.
#pragma once
#ifdef MS_TDECK_UI
#include <stdint.h>

namespace MSHeard {
enum Win : uint8_t { W_HOUR, W_DAY, W_WEEK };
// N counters, one for each of the newest N steps of time; key = the number of the newest step
template <int N> struct Roll {
  uint32_t key; uint16_t v[N];
  void add(uint32_t k) {
    if (k > key) { if (k - key >= (uint32_t)N) { for (auto& x : v) x = 0; } else for (uint32_t q = key + 1; q <= k; q++) v[q % N] = 0; key = k; }
    if (key - k < (uint32_t)N && v[k % N] < 0xFFFF) v[k % N]++;
  }
  uint16_t at(uint32_t k) const { return k <= key && key - k < (uint32_t)N ? v[k % N] : 0; }
  uint32_t sum(uint32_t now) const { uint32_t s = 0; for (uint32_t i = 0; i < (uint32_t)N; i++) if (now >= i) s += at(now - i); return s; }
};
struct Count {
  Roll<12> m5; Roll<24> hr; Roll<7> day;
  void add(uint32_t ts) { m5.add(ts / 300); hr.add(ts / 3600); day.add(ts / 86400); }
  uint32_t sum(Win w, uint32_t now) const { return w == W_HOUR ? m5.sum(now / 300) : w == W_DAY ? hr.sum(now / 3600) : day.sum(now / 86400); }
};
struct Rpt  { uint8_t h[3], sz; uint32_t last; int8_t snr4, best4, rssi, pad; Count c; };     // a repeater heard by this radio (last hop)
struct Link { uint8_t a[3], b[3], sz, me; uint32_t last; Count c; };                          // b heard a (me = this radio is b)
struct Slot { uint32_t key; uint16_t type[16], hops[9], sz[3], n; uint32_t air_ms; };          // all packets of one step of time
struct Sum  { uint32_t type[16], hops[9], sz[3], n, air_ms; };
static const int MAX_RPT = 160, MAX_LINK = 300;

void begin();                       // starts counting (loads what was saved)
void loop(uint32_t now_ms);         // saves now and then
uint32_t seq();                     // changes with every packet
int rpts(); const Rpt* rpt(int i);
int links(); const Link* link(int i);
Sum sum(Win w, uint32_t now);      // everything in the window
int bars(Win w, uint32_t now, uint32_t* out, int max);   // packets per step, oldest first: 12 x 5 min, 24 x 1 h, 28 x 6 h
uint32_t since();                   // when counting started (UTC), 0 = nothing heard yet
void packet(const uint8_t* raw, size_t len, int8_t snr4, int8_t rssi, uint32_t ts);   // one packet (the raw listener and tests)
}
#endif
