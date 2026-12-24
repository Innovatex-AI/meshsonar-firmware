// DM delivery retries (pure logic, unit-tested natively in test/test_retry). UITask::checkTimeouts runs decide() every
// 500 ms per outgoing DM, and next() picks how the next try goes.
//
// Policy with "Auto-retry DMs" On (the default): exactly what the official MeshCore app (v1.51) and the MeshSonar phone
// app do (lib/chat/outbox.dart), so a message is tried the same way from the V4 as from a phone (Andy, 2026-12-06: "work
// EXACTLY like the official MeshCore app", ecosystem rule 2026-12-11):
//   * up to 8 tries: 4 sent the way the radio chooses (direct along its stored route, or flood when it has none), then ONE
//     route reset (only when the radio was sending direct), then 4 more (floods, unless a reply brought a new route);
//   * each try waits for the confirmation for the firmware's own estimate x 1.2, plus a random 0-1 s before the next try
//     (official v1.51 "additional random delay between retry attempts", so a retry does not land on the confirmation);
//   * every try carries the same timestamp and text, so the receiver drops repeats; MeshCore's attempt number (low 2 bits
//     and, from the 5th try, an extra byte) keeps each packet new on the air. A text over 158 bytes leaves no room for that
//     byte, so it gets the 4 tries that can carry it (the phone app does the same: ChatService.dmTextBytesForAllTries).
// With "Auto-retry DMs" Off: one try only, then "not delivered".
// Before 2.3: 3 direct tries, a reset, 2 floods, with waits growing x1 .. x3 (an idea from the CAIRN firmware's manual).
#pragma once
#include <stdint.h>

namespace MSRetry {
  static const uint8_t MAX_DIRECT = 4, MAX_FLOOD = 4;   // the official app's and the phone app's defaults
  static const int MESHCORE_MAX_TEXT = 160;   // MeshCore MAX_TEXT_LEN (BaseChatMesh.h); UITask.cpp checks it matches
  static const uint32_t JITTER_MS = 1000;     // 0-1 s random extra wait between tries (phone app RetryPolicy.jitterMs)
  enum Action { WAIT = 0, RETRY = 1, FAIL = 2 };
  enum Plan { P_SEND = 0, P_RESET_FLOOD = 1, P_FAIL = 2 };   // P_SEND: MeshCore picks direct (route known) or flood

  // Tries made so far in this send cycle, kept in MSMessage::flags: bit 0 = deleted (kept apart), bit 1 = auto-retry
  // off, bits 2-5 = tries (0-15), bit 6 = this layout. 0.4-2.2 kept floods in bits 2-3 and direct tries in bits 4-5 with
  // bit 6 clear: read back as their sum.
  struct Cycle { uint8_t tries; bool no_auto; };
  inline Cycle unpack(uint8_t flags) {
    Cycle c;
    c.no_auto = (flags >> 1) & 1;
    c.tries = (flags & 0x40) ? ((flags >> 2) & 15) : (((flags >> 2) & 3) + ((flags >> 4) & 3));
    return c;
  }
  inline uint8_t pack(uint8_t flags, const Cycle& c) {
    uint8_t t = c.tries > 15 ? 15 : c.tries;
    return (uint8_t)((flags & 0x01) | (c.no_auto ? 2 : 0) | (t << 2) | 0x40);
  }
  inline int tries(const Cycle& c) { return c.tries; }

  // MeshCore puts attempt numbers above 3 in an extra byte after the text, which needs 2 bytes of room
  // (BaseChatMesh::composeMsgPacket returns no packet otherwise).
  inline bool attemptFits(uint32_t attempt, int text_len) { return attempt <= 3 || (attempt <= 255 && text_len <= MESHCORE_MAX_TEXT - 2); }

  // How many tries this message gets: 8, 4 for a text too long for the 5th try's extra byte, 1 with auto-retry off.
  inline int maxTries(const Cycle& c, int text_len = 0) {
    if (c.no_auto) return 1;
    return text_len > MESHCORE_MAX_TEXT - 2 ? MAX_DIRECT : MAX_DIRECT + MAX_FLOOD;
  }

  // The next try. route_known: the contact has a stored route now (out_path_len != unknown).
  inline Plan next(const Cycle& c, bool route_known, int text_len = 0) {
    int t = tries(c);
    if (t >= maxTries(c, text_len)) return P_FAIL;
    // the one route reset: after the first 4 tries, and only when the radio still holds a route (else it floods already)
    if (t == MAX_DIRECT && route_known) return P_RESET_FLOOD;
    return P_SEND;
  }
  // count a try once MeshCore took it
  inline void count(Cycle& c) { if (c.tries < 15) c.tries++; }

  inline uint32_t timeoutFor(uint32_t firmware_estimate_ms) { return firmware_estimate_ms + firmware_estimate_ms / 5; }
  // wait for the confirmation of one try: the estimate x 1.2, plus 0-1 s at random before the next try (rnd: any number)
  inline uint32_t waitFor(uint32_t firmware_estimate_ms, uint32_t rnd) {
    return timeoutFor(firmware_estimate_ms) + rnd % (JITTER_MS + 1);
  }

  // After a restart: does a message that was still out go on? As the phone app does when the radio restarts under it, the
  // tries left are made, with the same text and timestamp and the next attempt number. Not when the message is more than
  // 10 minutes old, or when its age is unknown (now = 0: the radio lost power, so its clock cannot say for how long): a
  // message must not go out by itself hours later. The saved clock can be up to a minute behind, so now may be before sent.
  static const uint32_t RESUME_MAX_S = 600, CLOCK_LAG_S = 90;
  inline bool resumes(uint32_t now_s, uint32_t sent_s, uint32_t timeout_ms) {
    if (now_s == 0 || sent_s == 0 || timeout_ms == 0) return false;
    return now_s >= sent_s ? now_s - sent_s <= RESUME_MAX_S : sent_s - now_s <= CLOCK_LAG_S;
  }

  // waiting: the message is out (flood or direct) and has a timeout; now/sent are millis() (wrap-safe). RETRY means the
  // wait is over: ask next() whether there is another try.
  inline Action decide(bool waiting, uint32_t now_ms, uint32_t sent_ms, uint32_t timeout_ms) {
    if (!waiting || timeout_ms == 0) return WAIT;
    if (now_ms - sent_ms <= timeout_ms) return WAIT;
    return RETRY;
  }
}
