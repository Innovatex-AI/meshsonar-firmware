// Wi-Fi TCP companion link (build option -D MS_TCP_COMPANION, env meshsonar_heltec_v4_touch_wifi).
// The same thing MeshCore's stock "companion_radio_wifi" envs do (helpers/wifi/SerialWifiInterface on TCP port 5000,
// framed companion protocol), except that Wi-Fi itself is joined by MeshSonar's own Wi-Fi settings (MSWifi), so the
// network is chosen on the touch screen. Like the stock Wi-Fi envs this build has no Bluetooth: the app connects over TCP.
#pragma once
#include <stdint.h>

class MultiSerialInterface;

namespace MSTcp {
  void begin(MultiSerialInterface* mux);   // registers the interface; the TCP server starts once Wi-Fi is connected
  void loop();
  bool built();                            // true in the Wi-Fi companion build
  bool listening();
  bool clientConnected();
  uint16_t port();
}
