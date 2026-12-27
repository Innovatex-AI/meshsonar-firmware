// MeshSonar web server on the local Wi-Fi (port 80, WebServer in its own task on core 0). It serves:
//   /          a small page to load a map pack (and a link to /update)
//   /maps      map pack upload (POST): the 6-digit code shown on the radio's Wi-Fi screen, or a paired app's token
//   /update    firmware upload and status (MSOta::registerRoutes)
//   /drives    drive exports: CSV, GPX, KML (MSWebDrives.cpp; the same code or app token)
//   /backup, /restore/...  settings backup and restore (MSBackup.cpp)
//   /api/app/v1/...  the phone app's local API with pairing and tokens (MSAppApi::registerRoutes), mDNS
//
// Threads: this file runs in the web task. Calls that need the UI loop's data go through MSAppApi's own handoff, which
// the UI loop runs in serviceUI().
#include "MSWifi.h"
#include "MSUplink.h"
#include "MSJOut.h"
#include "MSWebPage.h"
#include "MSOta.h"
#include "MSHandoff.h"
#include <WiFi.h>
#include <WebServer.h>
#include <esp_partition.h>
#include <esp_random.h>
#include <freertos/FreeRTOS.h>
#include "MSAppApi.h"   // local app API (/api/app/v1), MSAppApi.cpp
#include "MSMapDl.h"    // map packs downloaded over Wi-Fi write the same partition
#include "MSBackup.h"   // settings backup / restore (/backup, /restore/...)

namespace MSWebDrives { void registerRoutes(WebServer& s); }   // /drives: drive exports (MSWebDrives.cpp)

namespace MSWeb {

// sees whether a request is being handled (activity keeps the server open)
class MSServer : public WebServer {
public:
  explicit MSServer(int port) : WebServer(port) {}
  bool handling() const { return _currentStatus != HC_NONE; }
};
static MSServer* server = nullptr;
// On demand (off by default): open(minutes) from the phone (BLE WEB_OPEN) or the Wi-Fi screen's "Phone or computer"
// button. It closes after that many minutes with no request; mDNS runs only while it is open.
static volatile bool want_open = false;
static volatile uint32_t idle_ms = 600000, last_activity = 0;
static portMUX_TYPE open_mux = portMUX_INITIALIZER_UNLOCKED;
static TaskHandle_t task = nullptr;
static volatile bool srv_running = false;
static char session_code[7] = "";
static volatile bool is_busy = false;
static volatile int prog = 0;
static volatile bool pack_changed = false;
static char result[80] = "";

// upload state
static const esp_partition_t* part = nullptr;
static size_t written = 0, erased = 0, expected = 0;
static bool reject = false;

const char* code() { return session_code; }
// the maps partition is written by a browser upload (here) or by a download on the radio (MSMapDl): the map closes its
// pack while either runs and reopens it after either ends
bool busy() { return is_busy || MSMapDl::busy(); }
int progress() { return is_busy ? prog : MSMapDl::busy() ? MSMapDl::progress() : prog; }
bool takePackChanged() {
  bool dl = MSMapDl::takeChanged();
  if (pack_changed || dl) { pack_changed = false; return true; }
  return false;
}
const char* lastResult() { return result; }

static bool start_pending = false;
static void try_start();
void serviceUI() { MSAppApi::serviceUI(); MSBackup::serviceUI(); if (start_pending) try_start(); }   // app API calls and backup steps (own handoffs)

static void send_err(int status, const char* msg) {
  char b[160]; JOut o; o.init(b, sizeof(b)); o.raw("{"); o.kstr("error", msg); o.raw("}");
  server->sendHeader("Cache-Control", "no-store");
  server->send(status, "application/json", b);
}

static void handle_root() {
  server->sendHeader("Cache-Control", "no-store");
  server->sendHeader("Content-Encoding", "gzip");
  server->send_P(200, "text/html; charset=utf-8", (const char*) RADIO_PAGE_GZ, sizeof(RADIO_PAGE_GZ));
}

// ------------------------------------------------------------------ map pack upload
static void handle_maps_done() {
  if (reject && result[0] == 0) { server->send(403, "text/plain", "Not allowed. Enter the code shown on the radio's Wi-Fi screen."); return; }
  if (reject) { server->send(400, "text/plain", result); return; }
  server->send(written > 0 && result[0] == 'D' ? 200 : 400, "text/plain", result);
}

static void handle_maps_upload() {
  HTTPUpload& up = server->upload();
  if (up.status == UPLOAD_FILE_START) {
    String c = server->arg("code");
    bool ok = MSAppApi::authorized(*server);   // paired app
    result[0] = 0;
    if (!ok && c.length() == 6 && c == String(session_code)) ok = true;
    written = erased = 0;
    expected = server->arg("size").toInt();
    if (!ok) { reject = true; return; }
    reject = false;
    if (MSMapDl::working()) { snprintf(result, sizeof(result), "The radio is downloading a map. Try again when it is done."); reject = true; return; }
    if (MSHandoff::mapBusy()) { snprintf(result, sizeof(result), "A map pack is being loaded over Bluetooth."); reject = true; return; }
    part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, (esp_partition_subtype_t)0x40, "maps");
    if (!part) { snprintf(result, sizeof(result), "This firmware has no map partition."); reject = true; return; }
    if (expected > part->size) { snprintf(result, sizeof(result), "File is larger than the map space (%u KB).", (unsigned)(part->size / 1024)); reject = true; return; }
    is_busy = true; prog = 0;
  } else if (up.status == UPLOAD_FILE_WRITE) {
    if (reject || !part) return;
    if (written == 0 && (up.currentSize < 4 || memcmp(up.buf, "MSMP", 4) != 0)) {
      snprintf(result, sizeof(result), "Not a MeshSonar map pack."); reject = true; is_busy = false; return;
    }
    size_t end = written + up.currentSize;
    if (end > part->size) { snprintf(result, sizeof(result), "File is too large."); reject = true; is_busy = false; return; }
    while (erased < end) {   // erase 64 KB ahead of the write position
      size_t len = (part->size - erased) >= 65536 ? 65536 : (part->size - erased);
      esp_partition_erase_range(part, erased, len);
      erased += len;
    }
    esp_partition_write(part, written, up.buf, up.currentSize);
    written = end;
    if (expected) prog = (int)(written * 100 / expected);
  } else if (up.status == UPLOAD_FILE_END) {
    if (reject) return;
    is_busy = false; prog = 100;
    snprintf(result, sizeof(result), "Done: %u KB written. The radio is using the new map.", (unsigned)(written / 1024));
    pack_changed = true;
    Serial.printf("WEB map pack written %u bytes\n", (unsigned)written);
  } else if (up.status == UPLOAD_FILE_ABORTED) {
    is_busy = false;
    snprintf(result, sizeof(result), "Upload stopped. Upload the pack again.");
    pack_changed = true;   // the old pack is partly overwritten: the map closes it until a full pack is written
  }
}

bool authorized(WebServer& s) { return &s == server && MSAppApi::authorized(s); }   // paired app token

static void web_task(void*) {
  for (;;) {
    uint32_t now = millis();
    if (is_busy || (srv_running && server->handling())) last_activity = now;
    if (want_open && now - last_activity > idle_ms) { want_open = false; Serial.println("WEB idle: closing"); }
    if (!want_open) {
      if (srv_running) { server->stop(); srv_running = false; Serial.println("WEB server off"); }
      MSAppApi::webTick(false);   // closes the mDNS socket
      bool die = false;
      portENTER_CRITICAL(&open_mux);
      if (!want_open) { task = nullptr; die = true; }
      portEXIT_CRITICAL(&open_mux);
      if (die) vTaskDelete(nullptr);
    }
    bool want = MSWifi::connected();
    if (want && !srv_running) { server->begin(); srv_running = true; Serial.println("WEB server on"); }
    if (srv_running && want) server->handleClient();
    MSAppApi::webTick(srv_running);   // mDNS responder for the app API
    vTaskDelay(is_busy ? 1 : 5);
  }
}

void open(uint16_t minutes) {
  if (minutes == 0) { close(); return; }
  begin();
  idle_ms = (uint32_t)minutes * 60000UL; last_activity = millis();
  bool need = false;
  portENTER_CRITICAL(&open_mux);
  want_open = true; need = task == nullptr;
  portEXIT_CRITICAL(&open_mux);
  if (!need) return;
  start_pending = true;
  try_start();
}
// the task's stack is internal RAM: when the uplink is closing to make room, the start waits for it (serviceUI)
static void try_start() {
  if (!start_pending || !want_open || task) { start_pending = false; return; }
  if (!MSUplink::makeRoom(4096 + 1024) && MSUplink::roomComing()) return;
  start_pending = false;
  if (xTaskCreatePinnedToCore(web_task, "msweb", 4096, nullptr, 1, &task, 0) != pdPASS) { task = nullptr; want_open = false; Serial.println("WEB: no memory for the task"); }
  else Serial.printf("WEB open for %u min idle, code %s\n", (unsigned)(idle_ms / 60000), session_code);
}
void close() { want_open = false; }
bool isOpen() { return want_open; }
bool running() { return srv_running; }
uint16_t minutesLeft() {
  if (!want_open) return 0;
  uint32_t used = millis() - last_activity;
  return used >= idle_ms ? 0 : (uint16_t)((idle_ms - used + 59999) / 60000);
}

void begin() {
  if (server) return;
  snprintf(session_code, sizeof(session_code), "%06u", (unsigned)(esp_random() % 1000000));
  server = new MSServer(80);
  static const char* hdrs[] = { "X-MS", "Authorization" };   // app API: POST marker and token
  server->collectHeaders(hdrs, 2);
  server->on("/", HTTP_GET, handle_root);
  server->on("/maps", HTTP_POST, handle_maps_done, handle_maps_upload);
  MSOta::registerRoutes(*server);
  MSAppApi::registerRoutes(*server);
  MSWebDrives::registerRoutes(*server);
  MSBackup::registerRoutes(*server);
  server->onNotFound([]() { send_err(404, "Not found"); });
  Serial.printf("WEB routes ready (port 80 while open), code %s\n", session_code);
}

// ------------------------------------------------------------------ console
void consoleStatus() {
  String ip = MSWifi::ip();
  Serial.printf("WEB open=%d min_left=%u url=http://%s running=%d screen_code=%s maps_busy=%d stack_free=%u\n", (int)want_open, (unsigned)minutesLeft(), ip.length() ? ip.c_str() : "-", (int)srv_running,
                session_code[0] ? session_code : "-", (int)is_busy, task ? (unsigned)uxTaskGetStackHighWaterMark(task) : 0);
}

}  // namespace MSWeb

// OTA (MSOta.cpp) asks through this hook whether the request comes from a paired app
extern "C" bool ms_web_request_approved(WebServer* s) { return s && MSWeb::authorized(*s); }
