// MeshSonar Firmware (GPL-3.0). See MSMqttWorker.h.
#include "MSMqttWorker.h"
#include <Arduino.h>
#include <string.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>

namespace MSMqttWorker {

enum : uint8_t { J_PUBLISH = 1, J_RETIRE = 2 };
struct Job {
  uint8_t type, qos; bool want;
  esp_mqtt_client_handle_t c;
  void (*done)(void*); void* arg;
  uint32_t tag; int len;
  char topic[104];
  char body[];   // len bytes (publish only)
};
struct Res { uint32_t tag; int mid; };

static QueueHandle_t q = nullptr, rq = nullptr;
static volatile int n_retiring = 0;
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;

static void worker(void*) {
  for (;;) {
    Job* j = nullptr;
    if (xQueueReceive(q, &j, portMAX_DELAY) != pdTRUE || !j) continue;
    if (j->type == J_PUBLISH) {
      int mid = esp_mqtt_client_publish(j->c, j->topic, j->body, j->len, j->qos, 0);
      if (j->want) { Res r = { j->tag, mid }; xQueueSend(rq, &r, 0); }   // full: the record just stays waiting (60 s)
    } else if (j->type == J_RETIRE) {
      esp_mqtt_client_stop(j->c);
      esp_mqtt_client_destroy(j->c);
      if (j->done) j->done(j->arg);
      portENTER_CRITICAL(&mux); n_retiring = n_retiring - 1; portEXIT_CRITICAL(&mux);
    }
    heap_caps_free(j);
  }
}

void begin() {
  if (q) return;
  q = xQueueCreate(24, sizeof(Job*));
  rq = xQueueCreate(32, sizeof(Res));
  // core 0 next to the MQTT tasks, priority 1 (above idle, below Wi-Fi/lwIP/MQTT); waits on sockets, never spins
  if (q && rq) xTaskCreatePinnedToCore(worker, "msmqttw",
#ifdef MS_TDECK_UI
                                      4096,
#else
                                      3072,
#endif
                                      nullptr, 1, nullptr, 0);
}

static Job* make(size_t body) {
  Job* j = (Job*) heap_caps_malloc(sizeof(Job) + body, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!j) j = (Job*) heap_caps_malloc(sizeof(Job) + body, MALLOC_CAP_8BIT);
  if (j) memset(j, 0, sizeof(Job));
  return j;
}

bool retire(esp_mqtt_client_handle_t c, void (*done)(void*), void* arg) {
  if (!c) return true;
  begin();
  Job* j = make(0);
  if (!j || !q) {   // no memory for 140 bytes: stop it here, as before (blocking, but the radio is out of RAM anyway)
    if (j) heap_caps_free(j);
    esp_mqtt_client_stop(c); esp_mqtt_client_destroy(c); if (done) done(arg);
    return false;
  }
  j->type = J_RETIRE; j->c = c; j->done = done; j->arg = arg;
  portENTER_CRITICAL(&mux); n_retiring = n_retiring + 1; portEXIT_CRITICAL(&mux);
  // a stop must never be lost: wait for room in the queue (publishes ahead of it finish or fail within their timeouts)
  while (xQueueSend(q, &j, pdMS_TO_TICKS(50)) != pdTRUE) {}
  return true;
}

int retiring() { return n_retiring; }
int queued() { return q ? (int)uxQueueMessagesWaiting(q) : 0; }

bool publish(esp_mqtt_client_handle_t c, const char* topic, const char* body, int len, int qos, uint32_t tag, bool want_result) {
  if (!c || !topic || len < 0) return false;
  begin();
  if (!q || uxQueueSpacesAvailable(q) < 2) return false;   // keep a place for a stop
  Job* j = make((size_t)len + 1);
  if (!j) return false;
  j->type = J_PUBLISH; j->c = c; j->qos = (uint8_t)qos; j->want = want_result; j->tag = tag; j->len = len;
  strncpy(j->topic, topic, sizeof(j->topic) - 1);
  if (len) memcpy(j->body, body, len);
  j->body[len] = 0;
  if (xQueueSend(q, &j, 0) != pdTRUE) { heap_caps_free(j); return false; }
  return true;
}

bool takeResult(uint32_t& tag, int& msg_id) {
  if (!rq) return false;
  Res r;
  if (xQueueReceive(rq, &r, 0) != pdTRUE) return false;
  tag = r.tag; msg_id = r.mid;
  return true;
}

}  // namespace MSMqttWorker

// ESP-MQTT creates its task tied to no core, and the SDK library leaves no setting for it. A TLS handshake is 1.5 to 3 s
// of maths at priority 5: whenever it landed on core 1 the main loop (priority 1: screen, touch, mesh) stood still for all
// of it. The linker sends every task creation through here (platformio.ini), and this one task goes to core 0, like all our
// other network tasks. Its watchdog risk there is covered by MSTlsWdt. A lower priority was tried instead: the sign-in then
// took 9 to 18 s in place of 7.
extern "C" BaseType_t __real_xTaskCreatePinnedToCore(TaskFunction_t fn, const char* name, const uint32_t stack, void* arg,
                                                     UBaseType_t prio, TaskHandle_t* out, const BaseType_t core);
extern "C" BaseType_t __wrap_xTaskCreatePinnedToCore(TaskFunction_t fn, const char* name, const uint32_t stack, void* arg,
                                                     UBaseType_t prio, TaskHandle_t* out, const BaseType_t core) {
  const bool mqtt = core == tskNO_AFFINITY && name && strcmp(name, "mqtt_task") == 0;
  return __real_xTaskCreatePinnedToCore(fn, name, stack, arg, prio, out, mqtt ? 0 : core);
}
