// Firmware update over Wi-Fi (feed check, download, local upload). PLACEHOLDER: the updates branch fills it in.
#pragma once
#include <WebServer.h>
namespace MSOta {
  void registerRoutes(WebServer& server);   // called by MSWeb::begin()
  void loop();                              // called from the UI loop
}
