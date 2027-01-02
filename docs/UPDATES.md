# Firmware updates

## On the radio
Settings > Device > Updates shows this firmware (MeshSonar `MS_FW_VERSION`, MeshCore `FIRMWARE_VERSION`, the running app slot),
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
  A paired app's token works in place of the code (`ms_web_request_approved` in `src/net/MSWeb.cpp`).
- **Rollback**: Arduino-ESP32 2.0.17's bootloader is built with `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`. MSOta
  overrides `verifyRollbackLater()` so the core does not mark a new image good at boot; MSOta marks it good after the UI
  has run for 60 s. Any reset before that (crash, watchdog, power) makes the bootloader start the previous firmware, and
  the Updates page says "The update to X did not start, so the radio went back to Y".
- Only the other app slot is written: nvs, otadata (pointer only), spiffs (identity, contacts, settings, messages) and
  maps are kept.

Console: `ota status`, `ota check`, `ota install [force]`, `ota channel stable|beta`, `ota auto on|off`,
`ota feed <url>|default` (test feed; `http://` allowed only for a test feed), `ota restart`, `ota valid` (mark good now).

## Releasing (one command keeps meshsonar.com/firmware current)
```
cd <clean worktree of main>          # e.g. git -C ~/MeshSonar/meshsonar-firmware worktree add ~/MeshSonar/wt/fw-release main
~/.venvs/inx/bin/python tools/release.py --channel stable --notes "What changed" \
    --site ~/MeshSonar/wt/site-firmware/public/firmware
```
Bump `MS_FW_VERSION` in `platformio.ini` first (the radio only offers a newer version). The script builds every board
in `BOARDS` (today `meshsonar_heltec_v4_touch` and `meshsonar_heltec_v4_r8_touch`), checks each app image (ESP32-S3
header, app descriptor, app-slot size from the built partition table, marker = version), and writes `dist/firmware/`:
the landing page `index.html` (pick a board, keep the data or erase), `ewt/` (ESP Web Tools, once), and per board
`<board>/index.html`, `<board>/{stable,beta}.json` feeds, `<board>/{stable,beta}-{update,install}.json` manifests and
`<board>/<version>/` (app, bootloader, partitions, boot_app0, SHA256SUMS, release.json). Offsets in the manifests come
from the built partition table. `tools/verify_site.py <site>` checks a deployed copy (pages, feeds, manifests, bins, SHA-256, headless Chromium). `--site` copies it into the website's `public/firmware/`: current files are replaced,
older version folders stay. A stable release also becomes a board's beta build when beta has nothing newer.
`--channel beta` publishes only the beta feeds and manifests. `--boards v4` or `--boards r8` limits the build.
Then commit in the website repo (meshcore-insights, see its `docs/firmware-hosting.md`), merge to main and deploy with
`meshsonar-infra/docs/deploy-runbook.md`.

The release is finished when the rows marked "firmware" in `meshsonar-infra/docs/keep-current.md` are right: guide, public pages,
What's new, firmware pages with their screen pictures, Discord and README. This goes for beta and test builds too.

Published (https://meshsonar.com/firmware/):

| Board | Env | Page | Feeds |
|---|---|---|---|
| Heltec V4 + Expansion Kit (Touch) | `meshsonar_heltec_v4_touch` | `/firmware/heltec-v4-touch/` | `/firmware/heltec-v4-touch/{stable,beta}.json` |
| Heltec V4-R8 + Expansion Kit V2 | `meshsonar_heltec_v4_r8_touch` | `/firmware/heltec-v4-r8-touch/` | `/firmware/heltec-v4-r8-touch/{stable,beta}.json` |

FIXED IN 0.2.0 (see "Per-board feed and marker" below). In 0.1.0: `src/net/MSOta.cpp` hard-codes the V4 feed
(`FEED_BASE = .../heltec-v4-touch/`) and the marker `MSFW-ID:heltec_v4_touch:` for every env, so an R8 radio checks
the V4 feed and would accept a V4 image over Wi-Fi. 0.2.0 takes the feed folder and marker board id from the env
(`-D MS_FW_BOARD='"heltec_v4_r8_touch"'`) and `BOARDS[...]["marker"]` in `tools/release.py` follows. An R8 radio still
on 0.1.0 must be updated from the web page, not from Settings > Device > Updates; the landing page says so.

## Web flasher (USB)
`web/flasher/index.html` is one template: release.py fills in the board list and writes it as the landing page
`https://meshsonar.com/firmware/` and as each board page. ESP Web Tools 10.4.0 is served from `/firmware/ewt/` (no CDN).
Both choices write the bootloader (0x0), partitions (0x8000), boot_app0 at otadata (0xe000: boot from app0) and the app
(0x10000):
- **Install and keep my data** (`-update.json`, `"keep_data": true`) never erases. It is for a radio running MeshSonar or
  stock MeshCore: both keep nvs at 0x9000 and SPIFFS at 0xc90000, with the same files, so identity, contacts, channels
  and radio settings carry over in both directions. `tools/check_store.py` checks that against the MeshCore submodule:
  run it after every MeshCore bump and before a release. Bluetooth pairings may have to be made again.
- **Erase and install** (`-install.json`) erases the flash first, then also writes the default map.

`keep_data` is our own change to ESP Web Tools, see `web/flasher/ewt/README.md`.


## Test builds (T-Deck, ThinkNode M9)
A board with `"test": True` in `BOARDS` (`tools/release.py`) is a test build. It gets `web/flasher/board.html` as its page.
The landing page names it under "Test builds: testers wanted", with a link to that page and no install button. Both pages show `"ran"`, the
sentence that says which real radio it has run on (keep it true), and link to Discord and /support for feedback. `tools/verify_site.py` checks all of that.

The page (`web/flasher/safe/flash.js`, on `esptool/esptool.js`) goes in fixed steps, and each opens the next:
1. The owner exports contacts, channels and key from their own app.
2. Connect: the USB chip must be this board's, the chip an ESP32-S3 with 16 MB and 8 MB of memory (a Heltec V4 has 2). A V4-R8 has the
   same parts; the page refuses it after the copy, by the board name in the program that starts (`MSFW-ID:`, or MeshCore's own name). The partition table at 0x8000 says whether storage sits where ours does. A radio that
   starts several programs from a menu is refused.
3. Copy all 16 MB, in blocks of 16 KB sent as packets of 256 bytes, each confirmed (Chrome on a Mac loses bytes with the library's 4 KB
   packets). The chip sends an MD5 with every block; one that differs is asked for again, up to 8 times, and after a pulled cable the copy
   goes on where it was. A block whose MD5 says it is empty is not read. The
   file is saved on the owner's computer, read back and compared. It holds the private key and is never uploaded.
4. Install the keep-data parts (`stable-update.json`), each compared by MD5. Storage that holds no MeshCore data needs a second yes. If the
   power goes in the middle, the same radio can be connected again and goes on here with the copy made before.
"Put my old firmware back" writes such a file over the whole flash. The file name ends in the last four digits of the radio's address; on
another radio the page stops and asks for one more tick.

A board can have its own release notes, on its page and on the radio: `docs/release-notes/<version>-<slug>.txt`.

Test: `python3 tools/release.py --channel stable --boards tdeck --no-build --map-dir '' --dist /tmp/dist`, then
`node tools/test_safe_page.js /tmp/dist` (needs Playwright). It runs the page against a made-up ESP32-S3 that speaks the real protocol.
For a board with a serial chip (ThinkNode M9): `node tools/test_safe_page.js /tmp/dist /tmp/pictures thinknode-m9`.
Once a board is proven on a real radio, remove `"test"` and release again: it then gets the same page and install buttons as the Heltecs.

## Per-board feed and marker (Nov 28 2026, main 290ce91)
Each board build checks its own feed and only accepts images with its own board id: `MS_FW_BOARD` (marker
`MSFW-ID:<board>:<version>;`) and `MS_FW_SLUG` (feed folder `https://meshsonar.com/firmware/<slug>/`), defaults
`heltec_v4_touch` / `heltec-v4-touch`, set for the V4-R8 in platformio.ini `[board_v4_r8]`
(`heltec_v4_r8_touch` / `heltec-v4-r8-touch`). `tools/release.py` BOARDS carries the same markers.

## Base map in the web installs (Nov 28 2026; region packs Nov 29 2026)
Region packs for every US MeshSonar region are published in the shared `/firmware/maps/` folder (`release.py --map-dir`,
default `dist/maps` from `tools/regionpacks.py`), with `index.json` (web flasher) and `index.txt` (the radio). The
erase manifests (`-install.json`) write the default pack (`--default-region cmh`, or `--map-pack` when there is no `--map-dir`) from
`../maps/` at the `maps` partition offset (0x590000 from 2.0.0; 0x610000 before); the keep-my-data manifests (`-update.json`) write no map, so the
radio's map stays. The flasher page's area picker rewrites either manifest in the browser to write the chosen region's pack, or none.
`<board>/partitions.json` gives the page the partition offset and size. More in `docs/map-packs.md`.
