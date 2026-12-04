# Third-party notices: MeshSonar Firmware

Every component that is compiled into the firmware binary, with the version this repo builds and its licence.
"Linked" was checked in the built `firmware.elf` (symbols present), not only in the library list: PlatformIO downloads
some libraries (dependencies of dependencies) that never reach the binary; those are listed separately at the end.

Toolchain: PlatformIO platform `espressif32@6.11.0`, framework-arduinoespressif32 3.20017 (Arduino-ESP32 **2.0.17**)
on ESP-IDF **v4.4.7** (38eeba213a), toolchain xtensa-esp32s3 8.4.0.

Keep this file current: every new library, font or data set gets a row (name, version, licence, URL) in the same commit.
`scripts/check-licences.sh` checks that every licence named in our own source is GPL-3.0 compatible and that code
taken from other projects is credited in the table "Code and ideas from other firmwares" below.

## Our code and the mesh core

| Component | Version | Licence | URL | Notes |
|---|---|---|---|---|
| MeshSonar Firmware UI and drivers (`src/`, `include/`, `tools/`) | 0.4.0 | GPL-3.0 (0.3.1 and earlier: MIT) | https://github.com/Innovatex-AI/meshsonar-firmware | `LICENSE` |
| MeshCore | tag `companion-v1.19.0` (a2921870ce519bc05db29e1a8aa6d717ba19624c) | MIT | https://github.com/meshcore-dev/MeshCore | Git submodule `core/MeshCore`, never patched (`scripts/check-core-pin.sh`). Its companion_radio example, variants `heltec_v4` / `heltec_v4_r8` and helpers are compiled in |
| ed25519 (orlp, "Nightcracker's Ed25519") | as shipped in MeshCore `lib/ed25519` | zlib | https://github.com/orlp/ed25519 | Radio identity, broker token signature |

## Libraries (PlatformIO `lib_deps`)

| Component | Version | Licence | URL | Linked |
|---|---|---|---|---|
| LVGL | 9.2.2 | MIT | https://github.com/lvgl/lvgl | yes |
| LVGL `lv_qrcode` (bundles Nayuki QR Code generator) | with LVGL 9.2.2 | MIT | https://github.com/nayuki/QR-Code-generator | yes (MeshSonar account page) |
| LovyanGFX | 1.2.7 | FreeBSD (BSD-2-Clause); parts derived from Adafruit_ILI9341 (MIT) and Adafruit_GFX (BSD), see its `license.txt` | https://github.com/lovyan03/LovyanGFX | yes (display driver, its built-in `Font0` for the boot splash) |
| NimBLE-Arduino (h2zero) | 2.5.1 | Apache-2.0 | https://github.com/h2zero/NimBLE-Arduino | yes (Bluetooth companion link on the touch builds, `src/board/MSBleNimble.cpp`; replaces the framework's Bluedroid `BLE` library) |
| RadioLib | 7.7.1 (git 6d8934836678d8894e3d556550475b37dce3e2b6) | MIT | https://github.com/jgromes/RadioLib | yes |
| Crypto (rweather arduinolibs) | 0.4.0 | MIT | https://github.com/rweather/arduinolibs | yes (AES, SHA256, HMAC in MeshCore) |
| RTClib (Adafruit) | 2.1.4 | MIT | https://github.com/adafruit/RTClib | yes |
| Melopero RV3028 | 1.2.0 | MIT | https://github.com/melopero/Melopero_RV-3028_Arduino_Library | yes |
| CayenneLPP (Electronic Cats) | 1.6.1 | MIT | https://github.com/ElectronicCats/CayenneLPP | yes |
| base64 (densaugeo) | 1.4.0 | MIT | https://github.com/Densaugeo/base64_arduino | yes |
| MicroNMEA (Steve Marple) | 2.0.6 | **LGPL-2.1** | https://github.com/stevemarple/MicroNMEA | **yes** (GPS parsing in MeshCore's EnvironmentSensorManager) |
| Arduino_LPS22HB | 1.0.3 | **LGPL-2.1** | https://github.com/arduino-libraries/Arduino_LPS22HB | **yes** (MeshCore sensor_base, `ENV_INCLUDE_LPS22HB=1`) |
| Adafruit AHTX0 | 2.0.6 | BSD-3-Clause | https://github.com/adafruit/Adafruit_AHTX0 | yes |
| Adafruit BME280 Library | 2.3.0 | BSD-3-Clause | https://github.com/adafruit/Adafruit_BME280_Library | yes |
| Adafruit BMP280 Library | 2.6.8 | BSD-3-Clause | https://github.com/adafruit/Adafruit_BMP280_Library | yes |
| Adafruit BME680 Library | 2.0.6 | BSD-3-Clause (includes Bosch BME68x API, BSD-3-Clause) | https://github.com/adafruit/Adafruit_BME680 | yes |
| Adafruit SHTC3 Library | 1.0.2 | BSD | https://github.com/adafruit/Adafruit_SHTC3 | yes |
| Adafruit BusIO | 1.17.4 | MIT | https://github.com/adafruit/Adafruit_BusIO | yes (used by the Adafruit sensor drivers) |
| Adafruit Unified Sensor | 1.1.15 | Apache-2.0 | https://github.com/adafruit/Adafruit_Sensor | yes |
| Sensirion I2C SHT4x | 1.1.2 | BSD-3-Clause | https://github.com/Sensirion/arduino-i2c-sht4x | yes |
| Sensirion Core | 0.7.3 | BSD-3-Clause | https://github.com/Sensirion/arduino-core | yes |

## Arduino-ESP32 core and ESP-IDF components

| Component | Version | Licence | URL | Used for |
|---|---|---|---|---|
| Arduino-ESP32 core (`cores/esp32`) | 2.0.17 | **LGPL-2.1** | https://github.com/espressif/arduino-esp32 | the whole firmware runs on it |
| Arduino-ESP32 libraries: WiFi, WebServer, SPIFFS, FS, Preferences, SPI, Wire, BLE, SD | 2.0.17 | LGPL-2.1 (core repo); the ESP-specific libraries carry Espressif's Apache-2.0 headers (BLE: Neil Kolban, Apache-2.0) | https://github.com/espressif/arduino-esp32/tree/2.0.17/libraries | Wi-Fi, web page, storage, NVS, buses, Bluetooth companion, microSD (V4-R8) |
| ESP-IDF | v4.4.7 | Apache-2.0 | https://github.com/espressif/esp-idf | FreeRTOS, drivers, NVS, partitions, crt bundle |
| FreeRTOS kernel (ESP-IDF port) | 10.4.3 (IDF v4.4) | MIT | https://github.com/espressif/esp-idf/tree/v4.4.7/components/freertos | tasks |
| lwIP | ESP-IDF v4.4.7 fork (2.1.x) | BSD-3-Clause | https://github.com/espressif/esp-lwip | TCP/IP |
| Mbed TLS | 2.28.7 | Apache-2.0 | https://github.com/Mbed-TLS/mbedtls | TLS to the MeshSonar broker (WSS) |
| ESP-MQTT (esp-mqtt) | ESP-IDF v4.4.7 component | Apache-2.0 | https://github.com/espressif/esp-mqtt | MQTT uplink |
| ESP x509 certificate bundle | ESP-IDF v4.4.7 (Mozilla CA list) | Apache-2.0 (code), MPL-2.0 (CA list data) | https://github.com/espressif/esp-idf/tree/v4.4.7/components/mbedtls/esp_crt_bundle | broker certificate check |
| Bluedroid Bluetooth host | ESP-IDF v4.4.7 | Apache-2.0 | https://github.com/espressif/esp-idf/tree/v4.4.7/components/bt | BLE companion link |
| Wi-Fi, BLE controller and PHY libraries (binary) | ESP-IDF v4.4.7 | Espressif binary licence (free to use with Espressif chips), wpa_supplicant parts BSD | https://github.com/espressif/esp32-wifi-lib | radio stacks |
| SPIFFS | ESP-IDF v4.4.7 | MIT | https://github.com/pellepl/spiffs | message store, uplink log |
| FatFs | R0.14 (ESP-IDF v4.4.7) | FatFs licence (BSD-1-Clause style) | http://elm-chan.org/fsw/ff/ | microSD (V4-R8 only) |
| miniz `tinfl` in the ESP32-S3 ROM | ROM | MIT (public domain/Unlicense origin) | https://github.com/richgel999/miniz | map tile inflate (called from ROM) |
| newlib (libc) | toolchain 8.4.0 | BSD-style newlib licences | https://sourceware.org/newlib/ | C library |
| libstdc++ / libgcc | GCC 8.4.0 | GPL-3.0 **with GCC Runtime Library Exception** | https://gcc.gnu.org/onlinedocs/libstdc++/manual/license.html | the exception allows linking into a proprietary binary |

## Fonts and data

| Component | Version | Licence | URL | Notes |
|---|---|---|---|---|
| Barlow, Barlow Semi Condensed (Jeremy Tribby) | Google Fonts release | SIL OFL 1.1 (`assets/fonts/Barlow-OFL.txt`) | https://github.com/jpt/barlow | converted to `src/fonts/ms_font_*.c` with lv_font_conv 1.5.3 |
| Montserrat 12/14/16 (LVGL built-in fonts) | with LVGL 9.2.2 | SIL OFL 1.1 | https://github.com/JulietaUla/Montserrat | LVGL default font, linked |
| Font Awesome Free symbols (merged into LVGL's built-in fonts, `LV_SYMBOL_*`) | 4.x glyph subset | SIL OFL 1.1 (fonts) | https://fontawesome.com/license/free | arrows, ticks |
| Map tiles drawn by `tools/mappack.py` (packs flashed to the radio) | Protomaps basemap build `na-20261108` | © OpenStreetMap contributors, ODbL 1.0 | https://www.openstreetmap.org/copyright | attribution must be shown with the map |

## Native unit tests only (not in the firmware)

| Component | Version | Licence | URL |
|---|---|---|---|
| Unity test framework | 2.6.1 | MIT | https://github.com/ThrowTheSwitch/Unity |
| zlib (host system library) | system | zlib | https://zlib.net |

## Downloaded by the build but NOT linked into the binary

Adafruit NeoPixel 1.15.5 (LGPL-3.0), Adafruit GFX Library 2.0.0 (BSD), Adafruit ST7735 and ST7789 Library 1.12.0 (MIT),
Adafruit SSD1306 2.5.17 (BSD), Adafruit SH110X 2.1.15 (BSD), Adafruit seesaw Library 1.7.10 (BSD), ArduinoJson 7.4.3 (MIT),
RadioLib 7.8.1 from the registry (MIT; the pinned git copy is the one linked). Checked: no symbols of these in `firmware.elf`.

## Licence notes (copyleft)

Three components in the binary are under the **GNU LGPL 2.1**: the Arduino-ESP32 core (and its bundled libraries),
MicroNMEA and Arduino_LPS22HB. The last two come from MeshCore's own sensor set (`sensor_base`), not from MeshSonar code.
Nothing in the binary is under the GPL itself (libgcc/libstdc++ are GPL-3.0 with the GCC Runtime Library Exception, which
permits this use).

What LGPL 2.1 means for a firmware that is statically linked and distributed as a binary (section 6 of the LGPL):

1. Ship the licence text and a notice that these libraries are used (this file plus the LGPL 2.1 text with the firmware).
2. Offer the source of the LGPL libraries as used (unmodified here, so a pointer to the exact upstream versions above with
   a written offer is enough).
3. Let the user **relink**: because the link is static, the recipient must be able to rebuild the firmware against a
   modified version of the LGPL library. For a closed-source application that means providing the application's object
   files (or a static library of them) plus the link command/linker scripts, so the image can be relinked; or making the
   application source available. Dynamic linking is not available on the ESP32 Arduino build.
4. Do not restrict reverse engineering for debugging such modifications in the firmware's terms of use.

The brief for this repo says "MIT/BSD/Apache/zlib only, never GPL/LGPL" for libraries **we** add; that rule is kept (the
QR code, fonts and all MeshSonar code are MIT/OFL/own). The LGPL parts above are inherited from the platform (Arduino-ESP32)
and from unmodified MeshCore, and cannot be removed without changing the framework or patching MeshCore. Decision needed
from the owner before public binary releases: publish a relink kit (object files of `src/` + link map) with each release,
or open the UI source. Until then, binaries should only go to testers under the LGPL notice.

# Third-party notices

## Fonts and data (feat/device)
- Barlow, Barlow Semi Condensed (The Barlow Project Authors), SIL Open Font License 1.1, https://github.com/jpt/barlow . Licence
  text: `assets/fonts/Barlow-OFL.txt`. The Large text set `src/fonts/ms_font_11_l.c`, `ms_font_13_l.c`,
  `ms_font_15b_l.c` are bitmap conversions of Barlow SemiBold / Bold (same as the existing ms_font_* files).
- lv_font_conv 1.5.3 (LVGL), MIT, https://github.com/lvgl/lv_font_conv : build-time tool used to make the font files;
  not part of the firmware image.
- No new firmware libraries. Hardware facts (buzzer pin GPIO6, Sensor socket pins) come from Heltec's published
  schematic and wiki; no code was taken from other firmware.

## Data sets

### GeoNames cities15000 (Home page "near <city>, <state>")
- What: US places with 15,000 or more people (name, state, position), embedded in `src/ui/MSPlacesData.h`.
- Generated by `tools/places_gen.py` from `cities15000.zip`, downloaded 2026-11-27 (3,412 US places kept).
- Source: GeoNames, https://www.geonames.org/ (file: https://download.geonames.org/export/dump/cities15000.zip)
- Licence: Creative Commons Attribution 4.0 (CC BY 4.0), https://creativecommons.org/licenses/by/4.0/
- Attribution: "Place names and positions: GeoNames (geonames.org), CC BY 4.0." The list was reduced to US rows,
  positions rounded to 0.01 degree and names taken from the ASCII name column; no other changes.

Libraries and data sets used by MeshSonar Firmware and its tools, besides the PlatformIO libraries listed in
`platformio.ini` and the MeshCore core (`core/MeshCore`, MIT).

## Firmware updates (web flasher)

| Name | Version | Licence | URL | Where |
|---|---|---|---|---|
| ESP Web Tools | 10.4.0 | Apache-2.0 | https://github.com/esphome/esp-web-tools | `web/flasher/ewt/` (unmodified `dist/web` build from npm `esp-web-tools@10.4.0`; licence text in `web/flasher/ewt/LICENSE`) |
| esptool-js (bundled in ESP Web Tools) | as bundled | Apache-2.0 | https://github.com/espressif/esptool-js | inside `web/flasher/ewt/*.js` |
| Lit (bundled in ESP Web Tools) | as bundled | BSD-3-Clause | https://github.com/lit/lit | inside `web/flasher/ewt/*.js` |
| Material Web (bundled in ESP Web Tools) | as bundled | Apache-2.0 | https://github.com/material-components/material-web | inside `web/flasher/ewt/*.js` |
| pako (bundled in esptool-js) | as bundled | MIT and Zlib | https://github.com/nodeca/pako | inside `web/flasher/ewt/*.js` |

The over-the-air update code on the radio (`src/net/MSOta.cpp`) uses only ESP-IDF components that ship with
Arduino-ESP32 2.0.17 (`app_update`, `esp_http_client`, `esp-tls` with the ESP x509 certificate bundle, mbedTLS SHA-256),
all Apache-2.0.

## Map

| Item | Version | Licence | Where | Used for |
|---|---|---|---|---|
| OpenStreetMap data, via the MeshSonar basemap (Protomaps basemap layers) | archive `na-20261108` | ODbL 1.0 (data), attribution "© OpenStreetMap" shown on the map | https://www.openstreetmap.org/copyright, https://api.meshsonar.com/basemap/t/na-20261108.json | Offline pack tiles (tools/mappack.py) and online tiles rendered on the device (src/ui/MSMvt.cpp) |
| Mapbox Vector Tile specification | 2.1 | CC BY 3.0 (specification text; no code used) | https://github.com/mapbox/vector-tile-spec | Format of the basemap tiles; the decoder in src/ui/MSMvt.cpp is our own |
| miniz `tinfl` (in the ESP32-S3 ROM) | ROM | Public domain (Unlicense) for the miniz 1.x the ROM carries; later miniz versions are MIT | https://github.com/richgel999/miniz | Inflating gzip answers from the MeshSonar API (no code copied, ROM functions called) |
| ESP-IDF `esp_http_client` and certificate bundle | from arduino-esp32 2.0.17 (IDF 4.4) | Apache-2.0 | https://github.com/espressif/esp-idf | HTTPS requests for tiles and MeshSonar overlays |
| MeshSonar coverage and repeater data | live | MeshSonar's own data, public read API | https://meshsonar.com/docs/api | Coverage and repeater overlays |

# Third-party notices

Libraries and data compiled into MeshSonar Firmware, with version, licence and source. Each feature adds its own
section. MeshCore (MIT), LVGL (MIT), LovyanGFX (FreeBSD) and the Barlow fonts (SIL OFL 1.1) are listed in README.md.

## Tool icons
| Name | Version | Licence | URL | Where |
|---|---|---|---|---|
| Tabler Icons (webfont) | 3.53.0 | MIT (`assets/icons/tabler-icons-LICENSE.txt`) | https://tabler.io/icons | 27 glyphs converted to `src/fonts/ms_icons_22.c` (map in `src/ui/MSIcons.h`) |

## Noto Emoji (assets/fonts/NotoEmoji-wght.ttf, src/fonts/ms_emoji_*.c)
Copyright 2021 Google Inc. SIL Open Font License 1.1 (assets/fonts/NotoEmoji-OFL.txt). About 55 monochrome emoji are
converted with lv_font_conv 1.5.3 at 13, 16 and 18 px (2 bpp) as fallbacks of the text fonts.

## Code and ideas from other firmwares

Research: meshsonar-infra `docs/planning/research-2026-12-03-firmware/`. Every reuse gets a row here in the same commit.

| Project | URL | Licence | What we took | Files |
|---|---|---|---|---|
| Saitama (868meshbot) | https://github.com/868meshbot/Saitama | GPL-3.0 | Ideas only, no code: spectrum view, CAD channel scan | `src/ui/MSRfTools.cpp`, `src/ui/MSUIRfTools.cpp` |
| Faro | (research doc 04) | idea only, no code | Link budget calculator | `src/ui/MSRfMath.cpp`, `src/ui/MSUIRfTools.cpp` |
| Meck (pelgraine) | https://github.com/pelgraine/Meck | MIT | Idea only, no code: visual trace bars | `src/ui/MSUIRfTools.cpp` |
| CAIRN | (research doc 02) | no licence: ideas only, no code | Band scan with a loud paused state and auto-stop; passive noise-floor trend | `src/ui/MSRfTools.cpp` |
| MeshMapper (Flutter app, wiki) | https://github.com/MeshMapper/MeshMapper_Flutter_App | MIT | Idea only, no code: Smart Pinging (skip a ping where coverage is already known), here as Drive "Skip covered spots" | `src/drive/MSDrive.cpp`, `src/drive/MSDriveExport.cpp` |
| agessaman/MeshCore (MQTT observer firmware) | https://github.com/agessaman/MeshCore | MIT | MQTT broker presets (JWT + TLS settings) from `src/helpers/MQTTPresets.h`; labels are ours | `src/net/MSBrokers.cpp` |
| Wadamesh | https://github.com/ALLFATHER-BV/wadamesh | GPL-3.0-or-later | Idea only, no code: per-client reply routing between companion links | `src/net/MSRoute.h` |
| meshcore_cardputer (Bruce's MeshCore) | https://github.com/zbruceli/meshcore_cardputer | MIT | Idea only, no code: the MeshMapper-importable CSV column layout (`Time,Latitude,Longitude,Status,Repeater,Name,SNR,RSSI,RemoteSNR,Packet,Accuracy,RptLat,RptLon`, status 5/6/0) and KML dots coloured by SNR band | `src/drive/MSDriveExport.cpp` |
| MeshMesh | https://github.com/IKrasnodymov/meshmesh | MIT | Idea only, no code: selective JSON settings backup and restore by group | `src/net/MSBackupFmt.*`, `src/net/MSBackup.*` |
| MCLite | https://github.com/laserir/MCLite | MIT | Idea only, no code: night-vision (amber) and high-contrast themes | `src/ui/MSThemePal.h` |
| CAIRN | https://github.com/cvhviz/CAIRN | none published (ideas only) | Idea only, no code: key decided on lift, snap to the nearest key, hold-to-confirm, dialog input lockout | `src/ui/MSKeySnap.h`, `src/ui/MSUI.cpp` |
| CAIRN | (no public licence) | none: idea only, no code | DM auto-retry schedule (3 tries on the stored route, reset, 2 floods, growing jittered waits) | `src/ui/MSRetry.h` (our code) |
| Faro (sixi-tdeck-plus) | https://github.com/radeksixi/sixi-tdeck-plus (`app/core/RadioRegions.h`) | Apache-2.0 | idea only: check the whole channel (centre +/- half the bandwidth) against the region band | `src/ui/MSBand.h` (our code) |
| MeshMesh | https://github.com/IKrasnodymov/meshmesh | MIT | idea only: radio try / keep / revert | `src/ui/MSUITools.cpp` (our code) |
| wadamesh | https://github.com/ALLFATHER-BV/wadamesh | GPL-3.0 | idea only: region discovery (zero-hop discover, then ANON_REQ_TYPE_REGIONS to each repeater) and per-channel scope | `src/ui/MSScopes.cpp`, `src/ui/MSScope.h` (our code) |
