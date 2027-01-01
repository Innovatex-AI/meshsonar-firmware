// Just enough of MeshCore to run StatsPush on a computer: a clock, and a list of what was sent.
#pragma once
#include <Arduino.h>
#include <vector>
#define PAYLOAD_TYPE_GRP_DATA 0x06
extern uint32_t g_clock;
namespace mesh {
struct GroupChannel { uint8_t hash[1]; uint8_t secret[32]; };
struct Packet { std::vector<uint8_t> plain; };
struct Utils { static void sha256(uint8_t* h, size_t n, const uint8_t*, int) { memset(h, 7, n); } };
struct LocalIdentity {
  uint8_t pub_key[32] = { 1, 2, 3, 4, 5, 6 };
  void sign(uint8_t* sig, const uint8_t*, int) const { memset(sig, 0x5A, 64); }
};
struct RTCClock {
  uint32_t getCurrentTime() { return g_clock + millis() / 1000; }
  uint32_t getCurrentTimeUnique() { static uint32_t last; uint32_t t = getCurrentTime(); last = t > last ? t : last + 1; return last; }
};
struct RNG { uint32_t nextInt(uint32_t lo, uint32_t hi) { return lo + (hi - lo) / 2; } };
struct Sent { unsigned long at; char how; std::vector<uint8_t> plain; };
class Mesh {
 public:
  LocalIdentity self_id;
  RTCClock rtc;
  RNG rng;
  std::vector<Sent> sent;
  Packet pkt;
  RTCClock* getRTCClock() { return &rtc; }
  RNG* getRNG() { return &rng; }
  Packet* createGroupDatagram(uint8_t, const GroupChannel&, const uint8_t* d, size_t n) { pkt.plain.assign(d, d + n); return &pkt; }
  void sendZeroHop(Packet* p) { sent.push_back({ millis(), 'z', p->plain }); }
  void sendDirect(Packet* p, const uint8_t*, uint8_t) { sent.push_back({ millis(), 'p', p->plain }); }
};
}
