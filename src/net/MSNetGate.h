// One background HTTPS job at a time (map tiles/overlays, network stats, update check/download, Lua app requests).
// Each TLS session needs ~10-15 KB of internal RAM next to the MeshSonar uplink's own session; two at once took the
// internal heap down to ~3 KB. Tasks take the gate when they start and give it back before they end.
#pragma once
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

namespace MSNetGate {
  inline SemaphoreHandle_t& sem() { static SemaphoreHandle_t s = nullptr; if (!s) s = xSemaphoreCreateMutex(); return s; }
  inline bool take(uint32_t wait_ms = 60000) { return xSemaphoreTake(sem(), pdMS_TO_TICKS(wait_ms)) == pdTRUE; }
  inline void give() { xSemaphoreGive(sem()); }
}
