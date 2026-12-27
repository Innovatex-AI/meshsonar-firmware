// What MeshSonar knows about one repeater or room: when it was last heard, how much it passed on, its
// neighbors, its share of the region's traffic and its battery. Read from
// the "facts" of GET /v1/nodes/<key>/checkup (MSNetStats fetches it). Plain numbers only, no verdict and no advice.
// Pure C++ (host tests: test/test_nodefacts).
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace MSNodeFacts {
  struct Facts {
    uint32_t heard;           // UTC of the newest packet from it or through it (0 = not known)
    char by[33];              // the observer that heard that packet ("" = not known)
    int32_t relayed24h, relayed7d;   // packets it passed on (-1 = not known)
    int32_t neighbours;       // repeaters linked with it in 7 days, less those not seen for 2 days, as on every front (-1 = not known)
    int32_t neighbours_quiet; // linked in 7 days, but not seen for 2 days
    float share24h;           // its part of the region's packets, 0 to 1 (-1 = not known)
    int32_t rank, rank_of;    // its place among the region's repeaters (0 = not known)
    int32_t batt_mv;          // newest battery reading (0 = no reading)
    uint32_t batt_at;         // UTC of that reading (0 = not known)
  };
  uint32_t isoUtc(const char* s);                                  // "2026-12-26T23:58:32.780Z"; 0 = not a time
  bool parse(const char* body, const char* end, Facts& f);         // false: the answer holds no facts
  void ago(char* out, size_t n, uint32_t now, uint32_t then);      // "just now", "4 min ago", "23 h ago", "4 days ago"
  void number(char* out, size_t n, int32_t v);                     // 13488 -> "13,488"
  void text(char* out, size_t n, const Facts& f, uint32_t now);    // the lines of the contact page
}
