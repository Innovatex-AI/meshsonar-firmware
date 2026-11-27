# Firmware updates

## On the radio
More > Updates shows this firmware (MeshSonar `MS_FW_VERSION`, MeshCore `FIRMWARE_VERSION`, the running app slot),
the channel (Stable / Beta, saved in NVS `msota`), **Check now**, the newest build's notes with **Install**, a progress
bar, the last result, a daily check switch, and how to update from a computer.

- **Feed** (one flat JSON object per channel):
  `https://meshsonar.com/firmware/heltec-v4-touch/stable.json` and `.../beta.json`
  `{channel, version, build, board, url, size, sha256, notes, min_version, released, flasher}`.
- **Install over Wi-Fi**: HTTPS download (`esp_http_client` + `esp_crt_bundle_attach`, TLS buffers in PSRAM) straight
  into the inactive app slot with `esp_ota_*` (sequential erase, no 3 MB erase up front). Checked before the slot is
  selected: Content-Length = feed size, ESP32-S3 image header and app descriptor, the MeshSonar marker
  `MSFW-ID:heltec_v4_touch:<version>;` (so other firmware cannot be installed by mistake), SHA-256 = feed, and the IDF
  image check in `esp_ota_end`. Then the radio asks "Restart now?"; "Later" installs it at the next restart.
  The download runs in a task created only for the job (5 or 6 KB internal stack, freed after).
- **min_version**: a build can require a minimum running version; older radios are told to use the USB web flasher.
- **Daily check**: once a day on Wi-Fi (not in the first 3 minutes, at most one try an hour on failure); a newer build
  shows a banner. It never installs by itself.
- **From a computer**: `http://<radio>/update` (page) or `POST /update?code=<6 digits>&size=<bytes>[&sha256=<hex>]`
  with the .bin as a multipart file. Same code as the map upload (shown on the Wi-Fi and Updates pages); 5 wrong codes
  lock the upload for a minute. `force=1` skips the MeshSonar marker check (other ESP32-S3 firmware). The radio shows
  the Updates page with progress and restarts 3 s after a good file. `GET /update/status` answers JSON.
  A module that approves browsers can define `extern "C" bool ms_web_request_approved(WebServer*)` (weak hook).
- **Rollback**: Arduino-ESP32 2.0.17's bootloader is built with `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`. MSOta
  overrides `verifyRollbackLater()` so the core does not mark a new image good at boot; MSOta marks it good after the UI
  has run for 60 s. Any reset before that (crash, watchdog, power) makes the bootloader start the previous firmware, and
  the Updates page says "The update to X did not start, so the radio went back to Y".
- Only the other app slot is written: nvs, otadata (pointer only), spiffs (identity, contacts, settings, messages) and
  maps are kept.

Console: `ota status`, `ota check`, `ota install [force]`, `ota channel stable|beta`, `ota auto on|off`,
`ota feed <url>|default` (test feed; `http://` allowed only for a test feed), `ota restart`, `ota valid` (mark good now).

## Releasing
```
~/.venvs/inx/bin/python tools/release.py --channel beta --notes "What changed" \
    --site ~/MeshSonar/wt/site-firmware/public/firmware/heltec-v4-touch
```
Bump `MS_FW_VERSION` in `platformio.ini` first (the radio only offers a newer version). The script builds, checks the
marker, writes `dist/heltec-v4-touch/` (bins, SHA256SUMS, release.json, feed, ESP Web Tools manifests, flasher) and
copies it into the website's `public/firmware/heltec-v4-touch/`. A stable release also becomes beta's build when beta
has nothing newer. Then commit in the website repo and deploy it with its normal flow
(`meshsonar-infra/docs/deploy-runbook.md`).

## Web flasher (USB)
`web/flasher/index.html`, served at `https://meshsonar.com/firmware/heltec-v4-touch/`, with ESP Web Tools 10.4.0 served
from the same folder (no CDN). "Update (keeps settings)" writes `boot_app0.bin` at 0xe000 (points the boot to app0)
and the app at 0x10000; the installer's "Erase device" box must stay unticked. "Fresh install" writes bootloader
(0x0), partitions (0x8000), boot_app0 (0xe000) and app (0x10000) and always erases the flash first.
