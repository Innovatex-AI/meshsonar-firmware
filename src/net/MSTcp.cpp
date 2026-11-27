#include "MSTcp.h"
#include <Arduino.h>

#ifdef MS_TCP_COMPANION
#include "MSWifi.h"
#include <helpers/MultiSerialInterface.h>
#include <helpers/wifi/SerialWifiInterface.h>

#ifndef TCP_PORT
  #define TCP_PORT 5000
#endif

namespace MSTcp {
static SerialWifiInterface iface;
static bool started = false;
static MultiSerialInterface* M = nullptr;

void begin(MultiSerialInterface* mux) { M = mux; }

void loop() {
  if (!started && MSWifi::connected()) {   // lwIP must be up before the listening socket is made
    iface.begin(TCP_PORT);
    iface.enable();
    if (M) M->addInterface(InterfaceType::WiFi, &iface);   // only now, so the companion code never polls an unstarted server
    started = true;
    Serial.printf("TCP companion listening on %s:%d\n", MSWifi::ip().c_str(), TCP_PORT);
  }
}

bool built() { return true; }
bool listening() { return started && MSWifi::connected(); }
bool clientConnected() { return started && iface.isConnected(); }
uint16_t port() { return TCP_PORT; }
}  // namespace MSTcp

#else

namespace MSTcp {
void begin(MultiSerialInterface*) { }
void loop() { }
bool built() { return false; }
bool listening() { return false; }
bool clientConnected() { return false; }
uint16_t port() { return 0; }
}  // namespace MSTcp

#endif
