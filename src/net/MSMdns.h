// Minimal mDNS / DNS-SD responder for the app API (RFC 6762 / 6763), so the MeshSonar app finds the radio on the local Wi-Fi:
//   host     meshsonar-<first 4 key bytes, lower-case hex>.local          A record (IPv4)
//   service  _meshsonar._tcp.local  ->  <host label>._meshsonar._tcp.local   PTR, SRV (port 80), TXT
//   TXT      v=1 api=/api/app/v1 fw=<MeshSonar version> core=<MeshCore version> board=<board id> pk=<first 4 key bytes hex>
// Why not ESP-IDF's mdns component: it starts its own task with a 4 KB stack in internal RAM, and only about 10 KB of internal
// RAM is free with Wi-Fi, TLS and Bluetooth running. This responder is one UDP socket polled from the web server task, with
// its packet buffer in PSRAM; it answers queries and announces itself when Wi-Fi comes up. No probing / conflict resolution:
// the host name holds 32 bits of the radio's key, so two radios on one network do not share a name in practice.
#pragma once
#include <Arduino.h>

namespace MSMdns {
  // label: "meshsonar-a1b2c3d4"; txt: up to 8 "key=value" strings (copied). Call once before tick().
  void configure(const char* label, uint16_t port, const char* const* txt, int ntxt);
  void tick(bool wifi_up, uint32_t ip);   // web task: opens / closes the socket, answers queries (non-blocking)
  bool running();
  const char* hostName();                 // "meshsonar-a1b2c3d4.local"
  uint32_t answered();                    // responses sent (queries answered + announcements)
  void setEnabled(bool on);               // console "appapi mdns on|off" (not saved; on at boot)
  bool enabled();
}
