// MeshSonar Firmware (GPL-3.0). See MSFsWriter.h.
#include "MSFsWriter.h"
#include <Arduino.h>
#include <SPIFFS.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <string.h>
#include <esp_system.h>

namespace MSFs {

enum Op : uint8_t { OP_APPEND = 0, OP_REPLACE, OP_ROTATE, OP_REMOVE };
struct Job { uint8_t op; char path[24]; char path2[24]; uint8_t* data; size_t n; };
static QueueHandle_t q = nullptr;
static volatile uint32_t s_pending = 0, s_dropped = 0, s_slowest = 0;

// Written in 1 KB pieces with a yield between them: SPIFFS holds one lock per call, so a 12 KB contact list in one call
// would keep the main loop's own file reads waiting for the whole write.
static bool write_chunked(File& f, const uint8_t* d, size_t n) {
  size_t o = 0;
  while (o < n) {
    size_t k = n - o > 1024 ? 1024 : n - o;
    if (f.write(d + o, k) != k) return false;
    o += k;
    if (o < n) vTaskDelay(1);
  }
  return true;
}

static void run(const Job& j) {
  uint32_t t0 = millis();
  if (j.op == OP_APPEND) {
    File f = SPIFFS.open(j.path, FILE_APPEND);
    if (f) { write_chunked(f, j.data, j.n); f.close(); }
  } else if (j.op == OP_REPLACE) {
    char tmp[32]; snprintf(tmp, sizeof(tmp), "%s.tmp", j.path);
    File f = SPIFFS.open(tmp, FILE_WRITE);
    if (f) {
      bool ok = write_chunked(f, j.data, j.n); f.close();
      if (ok) { SPIFFS.remove(j.path); SPIFFS.rename(tmp, j.path); } else SPIFFS.remove(tmp);
    }
  } else if (j.op == OP_REMOVE) {
    SPIFFS.remove(j.path);
  } else if (j.op == OP_ROTATE) {
    SPIFFS.remove(j.path2);
    SPIFFS.rename(j.path, j.path2);
  }
  uint32_t d = millis() - t0;
  if (d > s_slowest) s_slowest = d;
}

static void task(void*) {
  Job j;
  for (;;) {
    if (xQueueReceive(q, &j, portMAX_DELAY) == pdTRUE) {
      run(j);
      if (j.data) heap_caps_free(j.data);
      if (s_pending) s_pending--;
    }
  }
}

void begin() {
  if (q) return;
  q = xQueueCreate(32, sizeof(Job));   // 32: a burst of adverts queues one blob each
  if (q) xTaskCreatePinnedToCore(task, "msfs", 4096, nullptr, 1, nullptr, 0);
  // every restart (Settings, the app's reboot command, OTA, restore) goes through esp_restart(): finish queued writes
  // first so a contact or message saved just before is not lost
  if (q) esp_register_shutdown_handler([]() { drain(3000); });
}

static bool post(uint8_t op, const char* path, const char* path2, const void* data, size_t n) {
  if (!q) begin();
  Job j = {};
  j.op = op;
  strncpy(j.path, path, sizeof(j.path) - 1);
  if (path2) strncpy(j.path2, path2, sizeof(j.path2) - 1);
  if (n) {
    j.data = (uint8_t*) heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!j.data) { s_dropped++; return false; }
    memcpy(j.data, data, n); j.n = n;
  }
  s_pending++;
  if (!q || xQueueSend(q, &j, pdMS_TO_TICKS(200)) != pdTRUE) {   // full: wait a little (writes are behind), else drop
    if (j.data) heap_caps_free(j.data);
    s_pending--; s_dropped++;
    return false;
  }
  return true;
}

bool append(const char* path, const void* data, size_t n) { return post(OP_APPEND, path, nullptr, data, n); }
bool replace(const char* path, const void* data, size_t n) { return post(OP_REPLACE, path, nullptr, data, n); }
bool rotate(const char* path, const char* old_path) { return post(OP_ROTATE, path, old_path, nullptr, 0); }
bool remove(const char* path) { return post(OP_REMOVE, path, nullptr, nullptr, 0); }
void drain(uint32_t max_ms) { uint32_t t0 = millis(); while (s_pending && millis() - t0 < max_ms) delay(10); }
uint32_t pending() { return s_pending; }
uint32_t dropped() { return s_dropped; }
uint32_t slowestMs() { return s_slowest; }

}  // namespace MSFs
