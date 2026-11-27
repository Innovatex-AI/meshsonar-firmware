// DM delivery retries (pure logic, unit-tested natively). UITask::checkTimeouts runs this every 500 ms per outgoing DM.
// Attempts 0, 1, 2 (three sends). Each attempt waits the firmware's own timeout estimate plus 20 %. The last attempt
// forgets the stored route and floods, like the official app. No ACK after the last attempt: failed.
#pragma once
#include <stdint.h>

namespace MSRetry {
  static const uint8_t LAST_ATTEMPT = 2;
  enum Action { WAIT = 0, RETRY = 1, FAIL = 2 };

  inline uint32_t timeoutFor(uint32_t firmware_estimate_ms) { return firmware_estimate_ms + firmware_estimate_ms / 5; }
  inline bool floodThisAttempt(uint8_t attempt) { return attempt >= LAST_ATTEMPT; }

  // waiting: the message is sent (flood or direct) and has a timeout; now/sent are millis() (wrap-safe)
  inline Action decide(bool waiting, uint8_t attempt, uint32_t now_ms, uint32_t sent_ms, uint32_t timeout_ms) {
    if (!waiting || timeout_ms == 0) return WAIT;
    if (now_ms - sent_ms <= timeout_ms) return WAIT;
    return attempt < LAST_ATTEMPT ? RETRY : FAIL;
  }
}
