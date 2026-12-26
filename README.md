<div align="center">

# MeshSonar Firmware

**A full MeshCore radio in your hand. No phone, no internet, no app required.**

Touch firmware for the **Heltec WiFi LoRa 32 V4 + Expansion Kit (Touch)** and the **V4-R8 + Expansion Kit V2**,
built on **unmodified [MeshCore](https://github.com/meshcore-dev/MeshCore)** (v1.19.0, MIT).

[**Install from your browser**](https://meshsonar.com/firmware/) · [Changelog](CHANGELOG.md) · [Features](docs/FEATURES.md) · [MeshSonar](https://meshsonar.com) · [Phone app](https://github.com/Innovatex-AI/meshsonar)

<img src="docs/montage-0.3.1.png" width="100%" alt="MeshSonar firmware 0.3.1 screens: Home, Chats, a channel, the keyboard, Drive map, Coverage now, Nodes, Discover, Packets, Tools, MeshSonar uplink, Settings > MeshSonar region">

</div>

---

MeshSonar is free, open-source MeshCore firmware with a touchscreen for the Heltec V4, with an offline street map on the radio
and drives that map coverage without a phone. It turns the Heltec touch kit into an **offline MeshCore companion** and a **MeshSonar observer** at the
same time. Read and send messages, administer repeaters, watch the packets around you and map coverage, all from the
touch screen. The mesh side is stock MeshCore, so it talks to every other MeshCore node exactly as normal, and the
MeshCore phone apps still pair over Bluetooth whenever you want them.

Made for the community, free and open source (GPL-3.0; versions up to 0.3.1 were MIT).

### New in 2.4.0

- **The radio and the phone show the same chats** with the MeshSonar app: messages typed on the radio, sent from the
  phone or received while the phone was away, in order, with the time they were sent. Read on one is read on the other.
- Messages sent from any MeshCore app also show on the radio.
- Drive pings never push messages out, and carry no text besides the ping.

### New in 2.3.2
Fixes the radio restarting by itself every minute or so when the MeshSonar uplink could not connect while a
download wanted memory (it also made some 2.3.0 updates go back to 2.1.2). Details in CHANGELOG.md.

### New in 2.3.0

- **Messages like the MeshCore app**: 4 tries by the route, then 4 by flood, "try 2 of 8" on the message, drafts per
  chat, a byte counter, channel history that follows the channel, and DMs a busy channel can't push out.
- **Repeater check-up** on a repeater's or room's contact page: Healthy, Needs a look, Down or Not heard yet, and why.
- **Distances**: Automatic (km in Canada, else miles), miles and feet, or kilometres and metres, on every screen.
- Smart pinging discovers that a repeater answered upload as heard.

### New in 2.2.1

- **New map icons and names**, the same as meshsonar.com and the app: Beacon pins, Chart hexagons or Pulse discs, four
  icon sizes, names with the key hash on a pill, outlined or in capitals, in IBM Plex. Map > options > Icons and names.

### New in 0.4.0 (Heltec V4)

- **Cleaner layout**: Settings is a short menu of nine groups; Tools holds the nine field tools. Dark, **Amber night** and
  **High contrast** themes. Keys type on lift and snap to the nearest key. Hold to confirm before anything is deleted.
- **Both phone apps at once**: Bluetooth plus a Wi-Fi app link (port 5000), each reply to the app that asked.
- **Your real region**: packets are filed under the MeshSonar region you are in, never a default. Uploads carry the
  community observer fields, and the radio can also feed a community analyzer (LetsMesh, MeshMapper, CHIMesh, ...).
- **Better wardriving**: drives run with a phone connected, a two-way check per ping, home zone, fresh-fix and in-car
  repeater filters, optional skip of covered spots, CSV / GPX / KML export from the radio's web page.
- **Messages and radio**: DM auto-retry, flood scope per channel, radio changes kept only when you confirm them.
- **Tools**: Discover with a two-way verdict, channel scan, noise floor chart, trace bars, link budget.
- **Steady**: saving no longer freezes the screen, USB recovers by itself, a main-loop watchdog. Built on MeshCore 1.19.

Full list: [CHANGELOG.md](CHANGELOG.md).

## Install

1. Open **<https://meshsonar.com/firmware/>** in **Chrome or Edge** on a computer.
2. Plug the radio in with a USB-C **data** cable and press **Install and keep my data** (a radio running
   MeshCore or MeshSonar) or **Erase and install** (a new radio, or to start over).
3. Wait for "Installation complete" (about a minute) and press RST. The touch screen needs no calibration.

Every US MeshSonar region has an offline street map: pick your area on the flasher page and press **Write map** (installing writes it too),
or download it on the radio over Wi-Fi (Settings > Device > Updates > Offline map: the radio suggests your region, two taps). With no
area picked, **Erase and install** writes the **Columbus, OH** map. Firmware updates after that can come over Wi-Fi from the radio
itself (Settings > Device > Updates). See [docs/map-packs.md](docs/map-packs.md).

| Board | Status |
|---|---|
| Heltec WiFi LoRa 32 **V4** + Expansion Kit (Touch) | tested on hardware |
| Heltec WiFi LoRa 32 **V4-R8** + Expansion Kit V2 | tested on hardware |

## What it does

<table>
<tr>
<td width="50%" valign="top">

**Messaging, offline**
- DMs, channels and rooms from the touch screen, saved across power-off
- Unread counts, filters (Unread, Not replied, Direct, Channels), per-chat mute
- Join `#hashtag` channels by name, add private ones by key
- Delivery you can see: retries, flood fallback, "heard N repeats", tap to resend
- Full keyboard (or a CardKB), quick replies, `@[name]` replies, contact cards

**Nodes and repeater admin**
- Contacts, repeaters and rooms with search, filters and distance
- Log in, Status, Telemetry, Neighbours, Trace, Command line, Reset path
- Repeater ping: how well it hears you, battery, uptime, round trip

**Maps, offline**
- Map stored in the radio's own flash; markers, packet pulses
- MeshSonar coverage and repeater overlays, kept for offline use
- Online vector tiles drawn on the radio when on Wi-Fi

</td>
<td width="50%" valign="top">

**RF tools**
- **Packets**: every packet heard, decoded (type, route, hops, SNR, RSSI)
- Discover nearby, Trace, radio stats and airtime

**MeshSonar observer**
- Logs what it hears to flash, shares live to meshsonar.com over Wi-Fi
- **Wardrive** GPS track; **offline backlog** uploads when you're back online

**App API and more**
- Local **app API** with Bluetooth-signed pairing and mDNS
- Map pack and firmware upload from a browser on the same Wi-Fi
- Updates over Wi-Fi with rollback, sounds and quiet hours, PIN lock, large text

</td>
</tr>
</table>

<p align="center">
<img src="web/flasher/shots/chats.png" width="240" alt="Chats"> <img src="web/flasher/shots/map.png" width="240" alt="Offline map"> <img src="web/flasher/shots/tools.png" width="240" alt="Tools"><br>
<img src="web/flasher/shots/packets.png" width="240" alt="Packets"> <img src="web/flasher/shots/nodes.png" width="240" alt="Nodes"> <img src="web/flasher/shots/sonar.png" width="240" alt="MeshSonar uplink">
</p>

## How it is put together

- `core/MeshCore` is the official repo as a git submodule, pinned at tag `companion-v1.19.0`. **It is never edited.**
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
    (Tools tab, Packets, radio), `MSUIDrive` (Drive tab, Coverage now), `MSUISettings` / `MSUINotify`,
    `MSUIUpdate`, `MSUILink`.
  - `src/ui/MSCmd.*`: local companion client: the UI sends MeshCore's own command frames through a listen-only
    interface, so repeater login/status/telemetry, contacts, channels and radio settings use MeshCore's code.
  - `src/net/`: Wi-Fi + NTP (`MSWifi`), web server (map pack and firmware upload) + app API + mDNS (`MSWeb`,
    `MSAppApi`, `MSMdns`, JSON `MSJOut` / `MSJson`), MeshSonar
    MQTT uplink with offline log and backlog (`MSUplink`), updates (`MSOta`), map/network fetches (`MSMapNet`,
    `MSNetStats`), one-HTTPS-job gate (`MSNetGate`).
  - `src/ui/lv_psram_alloc.c`: LVGL's heap lives in PSRAM so Bluetooth keeps enough internal RAM.
  - `src/ui/MSConsole.*` + `tools/devconsole.py` + `tools/smoketest.py`: USB serial dev console (screenshots,
    injected taps, every-page smoke test).
  - `src/fonts/`: Montserrat Medium/SemiBold (SIL OFL) with Lucide symbols, and the tool icons (Lucide, ISC, on the
    codepoints of `src/ui/MSIcons.h`), generated by `tools/gen_fonts.sh` (lv_font_conv 1.5.3).
- Default radio settings are the US preset (910.525 MHz, BW 62.5, SF7, CR5), set by build flags. Stock MeshCore
  defaults to the EU frequency.

## Docs

| File | What |
|---|---|
| `CHANGELOG.md` | what changed in each version |
| `docs/FEATURES.md` | every feature, how it works, limits |
| `docs/UPDATES.md` | over-the-air updates, web flasher, release process, per-board feeds, base map |
| `docs/APP-INTEGRATION.md` | local app API (`/api/app/v1`), pairing, mDNS, for the MeshSonar app |
| `docs/IOS-BUILDER-PROMPT.md` | prompt that built the MeshSonar radio page in the MeshSonar app (Flutter: iPhone, iPad and Android; app build 78) |
| `docs/AGENT-BRIEF.md` | rules for agents working in this repo |
| `docs/DISCORD-ANNOUNCEMENT.md` | the 0.2.0 launch post (`tools/post_discord.py`) |
| `THIRD_PARTY_NOTICES.md` | every component in the binary and its licence |

## Release (maintainers; publishes to https://meshsonar.com/firmware/)

1. Bump `MS_FW_VERSION` in `platformio.ini`, update `CHANGELOG.md`, commit.
2. `~/.venvs/inx/bin/python tools/release.py --channel stable --notes "..." --site <meshcore-insights checkout>/public/firmware`
   (builds the V4; add `--boards v4,r8` once a build has run on an R8. Checks the image, writes feeds, manifests, the page, screenshots from `web/flasher/shots/`
   and the region map packs from `dist/maps`, built with `tools/regionpacks.py build --out dist/maps`, about 3 hours).
3. Commit in meshcore-insights, PR, merge.
4. Deploy the site: `meshsonar-infra/docs/deploy-runbook.md` (`scripts/deploy/release.sh`), then `scripts/release/smoke.sh`
   and `tools/verify_site.py https://meshsonar.com`. Never run two deploys at once.

## Build and flash

```
pio run                                   # build (default env)
pio run -t upload --upload-port /dev/cu.usbmodemXXXX
```

| Env | Hardware | Phone link |
|---|---|---|
| `meshsonar_heltec_v4_touch` (default) | Heltec V4 (2 MB PSRAM) + Expansion Kit (Touch) | Bluetooth and Wi-Fi TCP 5000 together |
| `meshsonar_heltec_v4_r8_touch` | Heltec V4-R8 (8 MB octal PSRAM) + Expansion Kit V2 (touch, microSD, GNSS) | Bluetooth and Wi-Fi TCP 5000 together |

Wi-Fi app link (0.4): with the radio on Wi-Fi, point the MeshCore or MeshSonar app at `<radio IP>:5000`. The first time,
the radio asks on its screen whether to allow that app (remembered; Wi-Fi page, hold the app card to forget). Private
key export/import, the device PIN and factory reset are refused over Wi-Fi.

V4-R8 + Kit V2: pins from MeshCore's `variants/heltec_v4_r8` and Heltec's backboard schematic (Expansion_board_V2.03.pdf).
The microSD card shares the display's SPI bus (CS GPIO 3) and is optional storage: a map pack copied to
`/maps/map.msmp` on the card is used when the flash `maps` partition is empty. Console `sd` shows the card.

Wi-Fi TCP build: join a network in Settings > Phone and Wi-Fi on the screen, then point the MeshCore app (TCP/IP connection) at
`<radio IP>:5000`. Console `tcp` shows the state.

## Tests and checks

```
pio test -e native                        # unit tests on the Mac/PC: token, uplink payloads, DM retries, map pack index
scripts/check-core-pin.sh                 # core/MeshCore must be an unmodified official tag
scripts/diff-companion.sh                 # MeshCore files we depend on vs the pinned tag (OLD NEW to compare releases)
scripts/check-licences.sh                 # GPL-3.0 compatible licences only, credits recorded, fonts licensed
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
MeshSonar Firmware: GPL-3.0 (`LICENSE`) from 0.4.0 (Andy Lamb, 2026-12-03); 0.3.1 and earlier were released under MIT.
MeshCore: MIT (`core/MeshCore/license.txt`). LVGL: MIT. LovyanGFX: FreeBSD. NimBLE-Arduino: Apache-2.0. Montserrat: SIL OFL 1.1. Lucide: ISC.
Code or ideas taken from other community firmwares (GPL-3.0, MIT or Apache-2.0) are credited in `THIRD_PARTY_NOTICES.md`.
Projects without a licence (for example CAIRN) are used for ideas only, never code.

## MeshSonar account link

Settings > MeshSonar account: choose your own radio (from contacts, or type its key) and this radio's broker login
token names it in the `owner` claim. MeshSonar shows the owner an offer on meshsonar.com/me/observers (ID step 5).
Console: `owner`, `owner <64 hex>`, `owner clear`, `token` (prints the claims of the next login).

## Credits

Built on [MeshCore](https://github.com/meshcore-dev/MeshCore) by Scott Powell and contributors. Uses
[LVGL](https://lvgl.io), [LovyanGFX](https://github.com/lovyan03/LovyanGFX),
[Lucide](https://lucide.dev) icons, the [Montserrat](https://github.com/JulietaUla/Montserrat) typeface, map data
© [OpenStreetMap](https://www.openstreetmap.org/copyright) contributors and place names from [GeoNames](https://www.geonames.org).
Full list: [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md). Not affiliated with Heltec or the MeshCore project.

Contributions welcome: see [CONTRIBUTING.md](CONTRIBUTING.md). Security reports: [SECURITY.md](SECURITY.md).
