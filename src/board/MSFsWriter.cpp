// MeshSonar Firmware (GPL-3.0). See MSFsWriter.h.
#include "MSFsWriter.h"
#include <Arduino.h>
#include <SPIFFS.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <string.h>
#include <esp_system.h>

// SPIFFS (ESP-IDF 4.4) has a cleaning call but no public way to it: its handle is taken from the "used bytes" call, which
// the linker sends through here (platformio.ini, --wrap). SPIFFS_gc takes the file system's own lock.
extern "C" {
  int32_t SPIFFS_gc(void* fs, uint32_t size);
  int32_t __real_SPIFFS_info(void* fs, uint32_t* total, uint32_t* used);
  static void* volatile s_fs = nullptr;
  int32_t __wrap_SPIFFS_info(void* fs, uint32_t* total, uint32_t* used) { s_fs = fs; return __real_SPIFFS_info(fs, total, used); }
}

namespace MSFs {

enum Op : uint8_t { OP_APPEND = 0, OP_REPLACE, OP_ROTATE, OP_REMOVE };
struct Job { uint8_t op; char path[24]; char path2[24]; uint8_t* data; size_t n; };
static QueueHandle_t q = nullptr;
static volatile uint32_t s_pending = 0, s_dropped = 0, s_slowest = 0;

static volatile bool s_hurry = false;                    // a restart is waiting for the queue: no pauses

// The flash chip serves one request at a time, and the program itself runs from it: while SPIFFS works, the screen and the
// mesh stand still. So the writer rests between its steps, long enough for a full pass of the main loop.
static volatile uint32_t s_hold_until = 0;               // hold(): 0 = no hold
static bool held() { uint32_t u = s_hold_until; return u && !s_hurry && (int32_t)(u - millis()) > 0; }
static uint32_t s_waited = 0;                            // ms the job at hand waited: not its own time
static void wait_held() { uint32_t t0 = millis(); while (held() && s_waited + (millis() - t0) < 2500) vTaskDelay(pdMS_TO_TICKS(10)); s_waited += millis() - t0; }
static void rest() { if (!s_hurry) vTaskDelay(pdMS_TO_TICKS(25)); wait_held(); }

// Written in 1 KB pieces with a rest between them: SPIFFS holds one lock per call, so a 12 KB contact list in one call
// would keep the main loop's own file reads waiting for the whole write.
static bool write_chunked(File& f, const uint8_t* d, size_t n) {
  size_t o = 0;
  while (o < n) {
    size_t k = n - o > 1024 ? 1024 : n - o;
    if (f.write(d + o, k) != k) return false;
    o += k;
    rest();
  }
  return true;
}

static volatile uint32_t s_wrote = 0;                    // ms the jobs took so far
static void run(const Job& j) {
  uint32_t t0 = millis(), w0 = s_waited;
  if (j.op == OP_APPEND) {
    File f = SPIFFS.open(j.path, FILE_APPEND);
    if (f) { write_chunked(f, j.data, j.n); f.close(); }
  } else if (j.op == OP_REPLACE) {
    char tmp[32]; snprintf(tmp, sizeof(tmp), "%s.tmp", j.path);
    File f = SPIFFS.open(tmp, FILE_WRITE);
    if (f) {
      bool ok = write_chunked(f, j.data, j.n); f.close();
      rest();
      if (ok) { SPIFFS.remove(j.path); SPIFFS.rename(tmp, j.path); } else SPIFFS.remove(tmp);
    }
  } else if (j.op == OP_REMOVE) {
    SPIFFS.remove(j.path);
  } else if (j.op == OP_ROTATE) {
    SPIFFS.remove(j.path2);
    SPIFFS.rename(j.path, j.path2);
  }
  uint32_t d = millis() - t0 - (s_waited - w0);
  if (d > s_slowest) s_slowest = d;
  s_wrote += d;
}

static volatile uint32_t gc_ready = 0, gc_steps = 0, gc_slowest = 0;

// One step: asks for one page more ready space than last time. SPIFFS answers at once while it has that much, and cleans
// one block when it does not (asking for more makes it clean up to ten in one go, seen: 10 s). Returns true while there is
// more to do.
static const uint32_t STEP = 256;
static bool idle_step() {
  static uint32_t want = 0;
  if (!s_fs || held() || millis() < 60000) return false;           // the first minute belongs to starting up
  for (;;) {
    if (want >= IDLE_FREE) { gc_ready = want; want = 0; return false; }   // enough: start over at the next check
    uint32_t t0 = millis();
    int32_t rc = SPIFFS_gc(s_fs, want + STEP);
    uint32_t d = millis() - t0;
    if (rc != 0) { want = 0; return false; }             // nothing left to clean
    want += STEP;
    if (d >= 5) { gc_ready = want; gc_steps++; if (d > gc_slowest) gc_slowest = d; return true; }
  }
}

static void task(void*) {
  Job j;
  SPIFFS.usedBytes();                                    // sets s_fs
  bool more = false;
  for (;;) {
    if (xQueueReceive(q, &j, pdMS_TO_TICKS(more ? 200 : 20000)) != pdTRUE) { more = idle_step(); continue; }
    {
      s_waited = 0; wait_held();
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
void drain(uint32_t max_ms) { uint32_t t0 = millis(); s_hurry = true; while (s_pending && millis() - t0 < max_ms) delay(10); s_hurry = false; }
void hold(uint32_t ms) { uint32_t u = (millis() + ms) | 1; if (!held() || (int32_t)(u - s_hold_until) > 0) s_hold_until = u; }
uint32_t pending() { return s_pending; }
uint32_t dropped() { return s_dropped; }
uint32_t wroteMs() { return s_wrote; }
uint32_t slowestMs() { return s_slowest; }
void idleStats(uint32_t* ready, uint32_t* steps, uint32_t* slowest_ms) { *ready = gc_ready; *steps = gc_steps; *slowest_ms = gc_slowest; }

}  // namespace MSFs
