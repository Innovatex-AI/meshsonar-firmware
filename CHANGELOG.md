# Changelog

## Unreleased
- Offline maps for every US MeshSonar region (211 packs, docs/map-packs.md): `tools/regionpacks.py` builds them from the
  MeshSonar region list (whole region at zoom 8-10, street level around the centre), `release.py` publishes them at
  `/firmware/maps/` with `index.json` / `index.txt`. More > Updates > Offline map downloads the pack for the radio's
  MeshSonar region or position over Wi-Fi (header written last, SHA-256 checked; console `mapdl`). The web flasher has
  an area picker ("Use my location") that writes the chosen pack during Install or Update. Update no longer rewrites
  the map; Install still writes Columbus when no area is picked.
- Removed:
  - Spectrum scan with waterfall (Tools > Spectrum) and Signal probe (Tools > Signal probe); console `scan` and `probe`.
  - Lua apps platform and the app catalog (Apps pages, app tiles on Home, console `app`, the `/apps` upload page).
    Coverage is rebuilt natively as "Coverage now" at the top of the Drive sheet: best SNR and RSSI of the last minute,
    a grade, and a 10-minute chart.
  - Web console (browser mirror and control: dashboard, messages, live screen, files, settings, approved browsers,
    access code; console `web on|off`, `webapprove`, `webrevoke`, `webcode`). The web server stays on whenever Wi-Fi is
    connected and keeps map pack upload, firmware upload (`/update`) and the app API; uploads take the screen code or a
    paired app's token. Console `web` prints the server status.
  - Terminal page (Tools > Terminal). Settings still uses MeshCore's CLI for receive gain; replies print on serial as
    `CLI <reply>`.
  - Uncommon sensor drivers: MLX90614, VL53L0X, BMP085, INA3221, INA219, INA226, INA260 and their libraries. Kept: GPS,
    AHTX0, BME280, BMP280, SHTC3, SHT4x, LPS22HB, BME680.
  - App API: `spectrum`, `spectrum/start`, `spectrum/stop`, `probes`, `probe/now`, `apps`, `apps/run`, `apps/stop`,
    `apps/remove`, `apps/catalog`, `apps/install`; `rf` and `apps` in `status`; `web_console` in `info`; `kind=probe` in
    `log/records` (kind 2 records from older firmware now read as `"other"`).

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
