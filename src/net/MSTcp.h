// MeshSonar Firmware (GPL-3.0). Wi-Fi TCP companion link on port 5000, running next to Bluetooth (0.4+).
// The phone or computer app connects to <radio IP>:5000 with MeshCore's framed companion protocol, exactly like the
// stock MeshCore "companion_radio_wifi" builds, while the Bluetooth link stays up: MeshCore's MultiSerialInterface sends
// every reply to every connected link (the method Faro and Wadamesh use on stock MeshCore).
// Differences from MeshCore's SerialWifiInterface (helpers/wifi, MIT), which this is adapted from:
//   - trust: a new client's address is shown on the screen (Allow / Not now); allowed addresses are remembered (NVS
//     "mstcp"); until allowed, nothing it sends reaches the mesh and nothing is sent to it
//   - private key export/import, device PIN and factory reset are refused over Wi-Fi (Bluetooth or the screen only)
//   - 16-frame send queue in PSRAM drained every pass (stock: 4 frames, one per pass, drops during a contact sync)
//   - an oversized or foreign frame is skipped without waiting in a loop for bytes that have not arrived
//   - the server restarts after Wi-Fi drops and comes back
#pragma once
#include <stdint.h>

class MultiSerialInterface;

namespace MSTcp {
  void begin(MultiSerialInterface* mux);   // registers the link; the server starts once Wi-Fi is connected
  void loop();
  bool built();
  bool listening();
  bool clientConnected();                  // a trusted client is connected
  uint16_t port();
  const char* clientAddress();             // "192.168.1.20" or "" (also while it waits for approval)
  bool awaitingApproval();

  // trust prompt: the UI registers a callback; MSTcp calls it once per new untrusted client, the UI answers with decide()
  void setAskHook(void (*ask)(const char* address));
  void decide(bool allow, bool remember);
  int trustedCount();
  void forgetTrusted();
  bool refusedOverWifi(uint8_t cmd);       // command codes kept to Bluetooth and the screen
}
