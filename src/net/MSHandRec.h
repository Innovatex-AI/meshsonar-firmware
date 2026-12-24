// BLE hand-off records (docs/handoff-protocol.md): which journal records a phone app is offered, and the bytes of a
// BK_REC / LIVE_REC frame. Pure code, no Arduino: host tests in test/test_handrec.
#pragma once
#include <stdint.h>
#include <string.h>

namespace MSHandRec {

struct Rec {
  uint32_t seq, ts; uint16_t ms; int32_t lat, lon; int8_t snr4, rssi; uint8_t kind, len;
  char region[4];                    // the region it was heard in, 3 ASCII
  uint8_t raw[184];
};

static const size_t FRAME_MAX = 176, HDR = 25, REGION = 3;
static const uint8_t KIND_REGION = 0x80;   // in the kind byte: the record's region follows the 25-byte header
static const uint8_t VERSION = 3;          // the newest hand-off protocol this radio speaks

// The version BK_INFO_RESP answers. An app that asked for less than 3 is told 2, as firmware 0.4 to 2.4 always said.
inline uint8_t answer(uint8_t asked) { return asked >= VERSION ? VERSION : 2; }

// A v1 or v2 app publishes every record under the one region in BK_INFO_RESP, so it is offered only that region's
// records. A v3 app reads the region from each record and is offered all of them. A record whose region is not known
// yet is offered to no app.
inline bool offered(const char* region, const char* current, bool v3) {
  if (!region[0]) return false;
  return v3 || (strlen(current) == 3 && strcmp(region, current) == 0);
}

inline size_t header(bool v3) { return v3 ? HDR + REGION : HDR; }
inline size_t partMax(bool v3) { return FRAME_MAX - header(v3); }
inline uint8_t parts(const Rec& r, bool v3) { return r.len ? (uint8_t)((r.len + partMax(v3) - 1) / partMax(v3)) : 1; }

inline void put16(uint8_t* p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
inline void put32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

// Writes part `part` of r into out (FRAME_MAX bytes); returns the frame length.
inline size_t frame(uint8_t* out, uint8_t code, const Rec& r, uint8_t part, bool v3) {
  size_t max = partMax(v3), off = (size_t)part * max, take = r.len > off ? r.len - off : 0, h = header(v3);
  if (take > max) take = max;
  out[0] = code; put32(out + 1, r.seq); put32(out + 5, r.ts); put16(out + 9, r.ms);
  put32(out + 11, (uint32_t)r.lat); put32(out + 15, (uint32_t)r.lon);
  out[19] = (uint8_t)r.snr4; out[20] = (uint8_t)r.rssi; out[21] = v3 ? (uint8_t)(r.kind | KIND_REGION) : r.kind;
  out[22] = part; out[23] = parts(r, v3); out[24] = r.len;
  if (v3) memcpy(out + HDR, r.region, REGION);
  if (take) memcpy(out + h, r.raw + off, take);
  return h + take;
}

}  // namespace MSHandRec
