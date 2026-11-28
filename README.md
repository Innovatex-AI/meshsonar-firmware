# MeshSonar Firmware

Touch firmware for the Heltec WiFi LoRa 32 V4 + Expansion Kit (Touch), branded MeshSonar, built on the
official MeshCore firmware. Plan: `InnoKnowledge/Claude outputs/INX-AI-01/2026-11-27_INX-AI-01_meshsonar-firmware-plan.md`.

## How it is put together

- `core/MeshCore` is the official repo as a git submodule, pinned at tag `companion-v1.18.0`. **It is never edited.**
  MeshCore's own `build_as_lib.py` hook compiles its `companion_radio` example and the `heltec_v4` variant
  (`-D BUILD_EXAMPLE=companion_radio`, `-D MC_VARIANT=heltec_v4`), so the mesh code, BLE companion protocol and
  storage are stock. Phones see a normal MeshCore companion radio.
- This repo adds only the UI, through MeshCore's `AbstractUITask` interface (the same one the stock UI uses):
  - `src/board/MSDisplay.*`: ST7789 panel through LovyanGFX on SPI3 (the LoRa radio has SPI2). It is also the
    `DISPLAY_CLASS` MeshCore's main.cpp uses for its boot splash (force-included header).
  - `src/board/MSTouch.*`: CHSC6x touch on its own I2C bus (SDA 47, SCL 48, INT 45, RST 44, address 0x2E).
  - `src/ui/UITask.*`: receives messages, ACKs and contacts from MeshCore; sends DMs and channel messages.
  - `src/ui/MSUI.cpp`: LVGL 9 core: status bar, bottom bar (Home | Chats | Map | Tools | More), shared tiles,
    keyboard, rotation, calibration, lock, banners, IO button, screenshot. Screens live in their own modules:
    `MSUIHome` (launcher grid + status), `MSUIChat` / `MSUIChatExtras` (chats, threads, contact cards, ping),
    `MSUINodes` (nodes, contact, repeater admin), `MSUIMap` (offline + online map, overlays), `MSUITools`
    (Tools tab, Packets, radio), `MSUIRf` (spectrum + waterfall, signal probe), `MSUISettings` / `MSUINotify`,
    `MSUIApps` (Lua apps), `MSUIUpdate`, `MSUIWebCon`, `MSUILink`.
  - `src/ui/MSCmd.*`: local companion client: the UI sends MeshCore's own command frames through a listen-only
    interface, so repeater login/status/telemetry, contacts, channels and radio settings use MeshCore's code.
  - `src/net/`: Wi-Fi + NTP (`MSWifi`), web console + app API + mDNS (`MSWeb`, `MSAppApi`, `MSMdns`), MeshSonar
    MQTT uplink with offline log and backlog (`MSUplink`), updates (`MSOta`), map/network fetches (`MSMapNet`,
    `MSNetStats`), one-HTTPS-job gate (`MSNetGate`).
  - `src/lua/` + `lib/lua54/`: sandboxed Lua 5.4 app host; built-in apps in `apps/`, catalog in `catalog/`.
  - `src/ui/lv_psram_alloc.c`: LVGL's heap lives in PSRAM so Bluetooth keeps enough internal RAM.
  - `src/ui/MSConsole.*` + `tools/devconsole.py` + `tools/smoketest.py`: USB serial dev console (screenshots,
    injected taps, every-page smoke test).
  - `src/fonts/`: Barlow (SIL OFL) and the tool icons (Tabler Icons, MIT, `src/ui/MSIcons.h`), converted with lv_font_conv 1.5.3.
- Default radio settings are the US preset (910.525 MHz, BW 62.5, SF7, CR5), set by build flags. Stock MeshCore
  defaults to the EU frequency.

## Docs

| File | What |
|---|---|
| `CHANGELOG.md` | what changed in each version |
| `docs/FEATURES.md` | every feature, how it works, limits |
| `docs/UPDATES.md` | over-the-air updates, web flasher, release process, per-board feeds, base map |
| `docs/LUA-APPS.md` | Lua app API and sandbox |
| `docs/APP-INTEGRATION.md` | local app API (`/api/app/v1`), pairing, mDNS, for the MeshSonar app |
| `docs/IOS-BUILDER-PROMPT.md` | prompt for the iOS/Flutter app builder |
| `docs/AGENT-BRIEF.md` | rules for agents working in this repo |
| `docs/DISCORD-ANNOUNCEMENT.md` | the 0.2.0 launch post (`tools/post_discord.py`) |
| `THIRD_PARTY_NOTICES.md` | every component in the binary and its licence |

## Release (publishes to https://meshsonar.com/firmware/)

1. Bump `MS_FW_VERSION` in `platformio.ini`, update `CHANGELOG.md`, commit.
2. `~/.venvs/inx/bin/python tools/release.py --channel stable --notes "..." --site <meshcore-insights checkout>/public/firmware`
   (builds both boards, checks every image, writes feeds, manifests, the page, screenshots from `web/flasher/shots/`
   and the Columbus base map).
3. Copy `catalog/` to `<site>/public/firmware/apps/` if apps changed; commit in meshcore-insights, PR, merge.
4. Deploy the site: `meshsonar-infra/docs/deploy-runbook.md` (`scripts/deploy/release.sh`), then `scripts/release/smoke.sh`
   and `tools/verify_site.py https://meshsonar.com`. Never run two deploys at once.

## Build and flash

```
pio run                                   # build (default env)
pio run -t upload --upload-port /dev/cu.usbmodemXXXX
```

| Env | Hardware | Phone link |
|---|---|---|
| `meshsonar_heltec_v4_touch` (default) | Heltec V4 (2 MB PSRAM) + Expansion Kit (Touch) | Bluetooth |
| `meshsonar_heltec_v4_r8_touch` | Heltec V4-R8 (8 MB octal PSRAM) + Expansion Kit V2 (touch, microSD, GNSS) | Bluetooth |
| `meshsonar_heltec_v4_touch_wifi` | Heltec V4 + Expansion Kit (Touch) | Wi-Fi TCP, port 5000 (no Bluetooth) |

V4-R8 + Kit V2: pins from MeshCore's `variants/heltec_v4_r8` and Heltec's backboard schematic (Expansion_board_V2.03.pdf).
The microSD card shares the display's SPI bus (CS GPIO 3) and is optional storage: a map pack copied to
`/maps/map.msmp` on the card is used when the flash `maps` partition is empty. Console `sd` shows the card.

Wi-Fi TCP build: join a network in More > Wi-Fi on the screen, then point the MeshCore app (TCP/IP connection) at
`<radio IP>:5000`. Console `tcp` shows the state.

## Tests and checks

```
pio test -e native                        # unit tests on the Mac/PC: token, uplink payloads, DM retries, map pack index
scripts/check-core-pin.sh                 # core/MeshCore must be an unmodified official tag
scripts/diff-companion.sh                 # MeshCore files we depend on vs the pinned tag (OLD NEW to compare releases)
scripts/check-licences.sh                 # no GPL/LGPL text, no wadamesh strings in our code
python test/fixtures/make_msmp_fixture.py # rebuild the map-pack test fixture with tools/mappack.py (--check to verify)
```

CI: `.github/workflows/build.yml` runs the checks, the native tests and a build of every env.

Flashing with `upload` writes bootloader, partitions, boot_app0 and firmware separately, so the radio's identity,
contacts and settings (SPIFFS) are kept.

## Dev console (USB serial, 115200)

```
python tools/devconsole.py PORT shot out.png     # screenshot
python tools/devconsole.py PORT tap 96 222       # tap the Chats tab
python tools/devconsole.py PORT cmd "page nodes"
python tools/devconsole.py PORT cmd stats
```

## Licences

Every component in the binary, with versions: `THIRD_PARTY_NOTICES.md` (including the LGPL-2.1 notes for the
Arduino-ESP32 core, MicroNMEA and Arduino_LPS22HB, which come with the platform and MeshCore).
MeshCore: MIT (`core/MeshCore/license.txt`). LVGL: MIT. LovyanGFX: FreeBSD. Barlow: SIL OFL 1.1. Lua 5.4.9: MIT (`lib/lua54/LICENSE`).
No GPL code. No wadamesh code: wadamesh was used only as a feature checklist.

## MeshSonar account link

Settings > MeshSonar account: choose your own radio (from contacts, or type its key) and this radio's broker login
token names it in the `owner` claim. MeshSonar shows the owner an offer on meshsonar.com/me/observers (ID step 5).
Console: `owner`, `owner <64 hex>`, `owner clear`, `token` (prints the claims of the next login).
