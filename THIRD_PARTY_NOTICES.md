# Third-party notices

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
