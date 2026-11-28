# Changelog

## 0.2.0 (2026-11-28)
- Home is a launcher grid with every tool; bottom bar Home | Chats | Map | Tools | More; tool icons that match each tool.
- "RF monitor" renamed Packets; the Lua app is Packet stats.
- Spectrum scan reads real levels (RSSI settle fix) and has an SDR-style waterfall relative to the noise floor.
- Room posts show their author; failed DMs say "Not delivered"; emoji no longer drawn as boxes; list rows stay one line.
- Memory: allocations of 128 B and up go to PSRAM, one background HTTPS job at a time, network tasks at idle priority.
- Web console, local app API with signed pairing, mDNS, MeshSonar id over Bluetooth (`v1.18.0-ms<version>`).
- Map (markers, pulses, MeshSonar overlays, online tiles), sounds and quiet hours, CardKB, large text, screensaver,
  spectrum scan and signal probe, home sensor chart and network stats, contact cards, repeater ping, updates with
  rollback and web flasher, Lua apps, V4-R8 + Kit V2 and Wi-Fi TCP builds, MeshSonar account link.
- Per-board update feed and image id; web installs include the Columbus OH base map.

## 0.1.0 (2026-11-27)
- First touch firmware on unmodified MeshCore companion v1.18.0: chats, channels, nodes, repeater admin, discovery,
  trace, offline map pack, Wi-Fi, MeshSonar uplink with offline log and backlog, settings, lock, terminal, GPS, sensors.
