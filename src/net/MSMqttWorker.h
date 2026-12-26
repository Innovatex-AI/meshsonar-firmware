// MQTT calls off the main loop (2026-12-13, Andy's V4 restarting every minute).
// esp_mqtt_client_stop() waits for the client's task to end: while that task is connecting (DNS, TCP, TLS handshake,
// up to 15 s) or waiting to reconnect (up to 7.5 s) the caller is blocked, and esp_mqtt_client_publish() /
// esp_mqtt_client_enqueue() take the client's lock, which the task holds while it connects. Called from the main loop
// they froze it for over 20 s and the loop watchdog restarted the radio (crash dump: loopTask in
// esp_mqtt_client_stop <- MSUplink::makeRoom <- MSDrive::launch_task). That also made the 2.3.0 update roll back,
// because the radio restarted before the update was confirmed.
// Every stop, destroy and publish now runs on one small worker task, in the order the loop asked for them, so the loop
// never waits on a socket or an MQTT lock. A client handed to retire() is never used by the caller again.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <mqtt_client.h>

namespace MSMqttWorker {
  void begin();
  // stop and destroy c on the worker; done(arg) runs on the worker afterwards (may be null)
  bool retire(esp_mqtt_client_handle_t c, void (*done)(void*), void* arg);
  int retiring();   // clients handed to retire() and not yet destroyed (their RAM is not back yet)
  // publish on the worker (the topic and body are copied). want_result: the message id comes back through takeResult
  // with tag (QoS 1 delivery tracking). false: the queue is full or out of memory (try again later).
  bool publish(esp_mqtt_client_handle_t c, const char* topic, const char* body, int len, int qos, uint32_t tag, bool want_result);
  bool takeResult(uint32_t& tag, int& msg_id);
  int queued();
  // Call first from every client's event handler (it runs in the client's own task). ESP-MQTT starts that task at priority 5
  // and tied to no core. A TLS handshake is 1.5 to 3 s of maths, and whenever it landed on core 1 the main loop (priority 1)
  // stood still for all of it: screen, touch and mesh. While it connects the task has the loop's own priority, so they take
  // turns. Below the loop (0) the sign-in took over 15 s: it then shares core 0 with the idle task and the downloads.
  void taskPriority(int32_t event_id);
}
