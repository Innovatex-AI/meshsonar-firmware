// DM delivery retries (pure logic, unit-tested natively in test/test_retry). UITask::checkTimeouts runs decide() every
// 500 ms per outgoing DM, and next() picks how the next try goes.
//
// Policy with "Auto-retry DMs" On (the default, 0.4): up to 3 tries on the stored route (direct), then the route is
// forgotten and up to 2 floods. A contact with no stored route starts with the floods (2 tries). Each wait is the
// firmware's own timeout estimate plus 20 %, growing by half of that per try (x1, x1.5, x2, x2.5, x3) plus 0-25 % random
// jitter, so two radios retrying each other do not stay in step. Every try carries the same timestamp and text, so the
// receiver drops repeats (MeshCore's attempt number, sent in the low 2 bits and, from the 5th try, in an extra byte,
// keeps each packet unique on the air). The schedule (3 direct, reset, 2 floods, growing jittered waits) is an idea
// described in the CAIRN firmware's manual (no licence: idea only); this code is ours.
// With "Auto-retry DMs" Off: one try only (direct when a route is stored, else flood), then "not delivered".
// Before 0.4: three tries, the third forgetting the route and flooding, each waiting the estimate plus 20 %.
#pragma once
#include <stdint.h>

namespace MSRetry {
  static const uint8_t MAX_DIRECT = 3, MAX_FLOOD = 2;
  static const int MESHCORE_MAX_TEXT = 160;   // MeshCore MAX_TEXT_LEN (BaseChatMesh.h); UITask.cpp checks it matches
  enum Action { WAIT = 0, RETRY = 1, FAIL = 2 };
  enum Plan { P_SEND = 0, P_RESET_FLOOD = 1, P_FAIL = 2 };   // P_SEND: MeshCore picks direct (route known) or flood

  // tries made so far in this send cycle, kept in MSMessage::flags (bit 0 = deleted, kept apart)
  struct Cycle { uint8_t direct, flood; bool no_auto; };
  inline Cycle unpack(uint8_t flags) { Cycle c; c.no_auto = (flags >> 1) & 1; c.flood = (flags >> 2) & 3; c.direct = (flags >> 4) & 3; return c; }
  inline uint8_t pack(uint8_t flags, const Cycle& c) {
    return (uint8_t)((flags & 0xC1) | (c.no_auto ? 2 : 0) | ((c.flood & 3) << 2) | ((c.direct & 3) << 4));
  }
  inline int tries(const Cycle& c) { return c.direct + c.flood; }
  inline int maxTries(const Cycle& c) { return c.no_auto ? 1 : MAX_DIRECT + MAX_FLOOD; }

  // The next try. route_known: the contact has a stored route now (out_path_len != unknown).
  inline Plan next(const Cycle& c, bool route_known) {
    if (c.no_auto && tries(c) >= 1) return P_FAIL;
    if (route_known && c.direct < MAX_DIRECT) return P_SEND;
    if (c.flood < MAX_FLOOD) return route_known ? P_RESET_FLOOD : P_SEND;
    return P_FAIL;
  }
  // count a try after MeshCore said how it went out
  inline void count(Cycle& c, bool went_flood) { if (went_flood) { if (c.flood < 3) c.flood++; } else if (c.direct < 3) c.direct++; }

  // MeshCore puts attempt numbers above 3 in an extra byte after the text, which needs 2 bytes of room
  // (BaseChatMesh::composeMsgPacket returns no packet otherwise).
  inline bool attemptFits(uint32_t attempt, int text_len) { return attempt <= 3 || (attempt <= 255 && text_len <= MESHCORE_MAX_TEXT - 2); }

  inline uint32_t timeoutFor(uint32_t firmware_estimate_ms) { return firmware_estimate_ms + firmware_estimate_ms / 5; }
  // wait for try number k (0 = first) of a cycle: base x (2 + k) / 2, plus jitter 0-25 % of base (rnd: any random number)
  inline uint32_t waitFor(uint32_t firmware_estimate_ms, int k, uint32_t rnd) {
    uint32_t base = timeoutFor(firmware_estimate_ms);
    if (k < 0) k = 0;
    if (k > 4) k = 4;
    return base * (uint32_t)(2 + k) / 2 + (uint32_t)((uint64_t)base * (rnd & 0xFF) / 1024);
  }

  // waiting: the message is out (flood or direct) and has a timeout; now/sent are millis() (wrap-safe). RETRY means the
  // wait is over: ask next() whether there is another try.
  inline Action decide(bool waiting, uint32_t now_ms, uint32_t sent_ms, uint32_t timeout_ms) {
    if (!waiting || timeout_ms == 0) return WAIT;
    if (now_ms - sent_ms <= timeout_ms) return WAIT;
    return RETRY;
  }
}
