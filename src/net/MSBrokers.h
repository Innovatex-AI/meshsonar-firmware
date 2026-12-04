// MeshSonar Firmware (GPL-3.0). Extra observer brokers next to MeshSonar's own uplink (0.4).
// A MeshSonar radio can also feed community analyzers (LetsMesh, MeshMapper, regional CoreScope-style sites) the way the
// MeshCore observer firmware does (agessaman/MeshCore, MIT: preset names, URLs and JWT audiences are taken from its
// MQTTPresets.h). Only presets with TLS and the radio's own Ed25519 JWT login are offered: no plain MQTT, no shared
// passwords. Every slot is Off until the owner picks a broker (Settings: MeshSonar page > Also share with).
// Slots get live packets (QoS 0) and a status every 5 min, in the same topic and JSON as MeshSonar; the backlog stays
// MeshSonar's. They run only when MeshSonar sharing is on, Wi-Fi is up with the clock set and the region is known.
// Memory: one slot on 2 MB PSRAM boards, two on 8 MB; a slot's TLS handshake takes the one-HTTPS-job gate (MSNetGate).
#pragma once
#include <stdint.h>
#include <stddef.h>

namespace MSBrokers {
  struct Preset { const char* id; const char* label; const char* url; const char* aud; uint32_t lifetime_s; };
  int presetCount();
  const Preset& preset(int i);
  int findPreset(const char* id);          // -1 when none

  int slots();                             // 1 or 2 by board
  int slotPreset(int slot);                // preset index, -1 = Off
  void setSlotPreset(int slot, int preset_index);   // saved (NVS "msbrk")
  const char* slotState(int slot);         // "Off", "Connected", "Waiting for Wi-Fi", ...
  bool slotConnected(int slot);

  void begin(const char* key_hex);         // after MSUplink::begin
  void loop();                             // main loop
  // a packet heard while sharing is on (MSUplink, live only)
  void onPacket(uint32_t ts, uint16_t ms, int8_t snr4, int8_t rssi, const uint8_t* raw, int len);
  void setStatusBuilder(int (*build)(char* out, size_t n));   // MSUplink's status JSON
}
