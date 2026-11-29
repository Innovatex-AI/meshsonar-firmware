// TLS tasks and the core 0 task watchdog.
// A TLS handshake's elliptic-curve maths runs for seconds (mbedTLS memory is in PSRAM, which is slower), in a task
// on core 0. The idle task on core 0 could then miss the 5 s task watchdog and the radio restarted ("task-wdt",
// coredump 2026-11-29: msnet in mbedtls_ecp). Each TLS task calls tlsWdtBegin() first and tlsWdtEnd() just before
// it deletes itself; the core 0 idle check is off only while at least one TLS task runs.
#pragma once
#include <Arduino.h>
#include <freertos/FreeRTOS.h>

namespace MSTlsWdt {
inline portMUX_TYPE& mux() { static portMUX_TYPE m = portMUX_INITIALIZER_UNLOCKED; return m; }
inline int& users() { static int n = 0; return n; }
inline void begin() {
  bool first; portENTER_CRITICAL(&mux()); first = users()++ == 0; portEXIT_CRITICAL(&mux());
  if (first) disableCore0WDT();
}
inline void end() {
  bool last; portENTER_CRITICAL(&mux()); last = --users() == 0; if (users() < 0) users() = 0; portEXIT_CRITICAL(&mux());
  if (last) enableCore0WDT();
}
}  // namespace MSTlsWdt
