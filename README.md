<div align="center">

# MeshSonar Firmware

**A full MeshCore radio in your hand. No phone, no internet, no app required.**

Touch firmware for the **Heltec WiFi LoRa 32 V4 + Expansion Kit (Touch)** and the **V4-R8 + Expansion Kit V2**,
built on **unmodified [MeshCore](https://github.com/meshcore-dev/MeshCore)** (v1.19.0, MIT).

[**Install from your browser**](https://meshsonar.com/firmware/) · [**User guide**](https://meshsonar.com/guide) · [Changelog](CHANGELOG.md) · [Features](docs/FEATURES.md) · [MeshSonar](https://meshsonar.com) · [Phone app](https://github.com/Innovatex-AI/meshsonar)

<img src="docs/screens.png" width="100%" alt="MeshSonar firmware screens: lock screen, chats, offline map, the paths of one message in color, repeaters, received packets, tools and the quick panel">

</div>

---

MeshSonar is free, open-source MeshCore firmware for the Heltec V4 with its touchscreen, with an offline street map on the radio
and drives that map coverage without a phone. It turns the Heltec touch kit into an **offline MeshCore companion** and a **MeshSonar observer** at the
same time. Read and send messages, administer repeaters, watch the packets around you and map coverage, all from the
touch screen. The mesh side is stock MeshCore, so it talks to every other MeshCore node exactly as normal, and the
MeshCore phone apps still pair over Bluetooth whenever you want them.

Made for the community, free and open source (GPL-3.0; versions up to 0.3.1 were MIT).

### New in 2.4

- **Lock screen that says something**: a big clock, your newest messages and channels, Drive with start and stop, repeaters
  nearby, position and radio. Touch an item to go there. Tiles or a list, and you choose what shows.
- **Every path of a message**: each one alone on the map or all together, each in its own color, with the repeaters by name.
- **Word suggestions and a T9 keypad**: the words that fit stand over the keyboard as you type.
- **Emoji, reactions and accented letters** in messages, names and channels.
- **The radio and the phone show the same chats** with the MeshSonar app: in order, with the time they were sent, and read
  on one is read on the other. Messages sent from any MeshCore app also show on the radio.
- **Repeater commands on the repeater's page**: every command MeshCore 1.19 takes over the air, offered as you type.
- **The app changes the radio's settings over Bluetooth**, and the radio remembers 8 phones, tablets or computers.
- **Steady**: no more pauses when Wi-Fi comes back, and settings that stay after a restart.

- **LilyGo T-Deck, T-Deck Plus and Elecrow ThinkNode M9**: first test builds. Testers are welcome.

Full list: [CHANGELOG.md](CHANGELOG.md).

<table>
<tr>
<td width="50%"><a href="docs/images/at-a-glance.jpg"><img src="docs/images/at-a-glance.jpg" alt="Lock screen, quick settings, tools, a new message, people and nodes"></a></td>
<td width="50%"><a href="docs/images/typing.jpg"><img src="docs/images/typing.jpg" alt="Word suggestions, the keyboard, the T9 keypad, emoji and repeater commands"></a></td>
</tr>
<tr>
<td width="50%"><a href="docs/images/map-and-drive.jpg"><img src="docs/images/map-and-drive.jpg" alt="Offline map, a drive with its numbers, map layers, repeaters heard and past drives"></a></td>
<td width="50%"><a href="docs/images/repeaters.jpg"><img src="docs/images/repeaters.jpg" alt="Repeater figures, its page, commands, and its path on the map"></a></td>
</tr>
</table>

<sub>People, messages, repeater names and coverage in the pictures are made up.</sub>

## Install

1. Open **<https://meshsonar.com/firmware/>** in **Chrome or Edge** on a computer.
2. Plug the radio in with a USB-C **data** cable and press **Install and keep my data** (a radio running
   MeshCore or MeshSonar) or **Erase and install** (a new radio, or to start over).
3. Wait for "Installation complete" (about a minute) and press RST. The touch screen needs no calibration.

New to it? The [user guide](https://meshsonar.com/guide) walks through the radio, the offline map and every setting, with pictures.

Every US MeshSonar region has an offline street map: pick your area on the flasher page and press **Write map** (installing writes it too),
or download it on the radio over Wi-Fi (Settings > Device > Updates > Offline map: the radio suggests your region, two taps). With no
area picked, **Erase and install** writes the **Columbus, OH** map. Firmware updates after that can come over Wi-Fi from the radio
itself (Settings > Device > Updates). See [docs/map-packs.md](docs/map-packs.md).

| Board | Status |
|---|---|
| Heltec WiFi LoRa 32 **V4** + Expansion Kit (Touch) | tested on hardware |
| Heltec WiFi LoRa 32 **V4-R8** + Expansion Kit V2 | tested on hardware |
| LilyGo **T-Deck** and **T-Deck Plus** | first version, test build |
| Elecrow **ThinkNode M9**, both hardware versions | first version, test build |

<a href="docs/images/v4-r8.jpg"><img src="docs/images/v4-r8.jpg" width="100%" alt="MeshSonar on the Heltec V4-R8: map and coverage, lock screen, word suggestions, a drive, message paths, Discover and settings"></a>

## What it does

<table>
<tr>
<td width="50%" valign="top">

**Messaging, offline**
- DMs, channels and rooms from the touch screen, saved across power-off
- Unread counts, filters (Unread, Not replied, Direct, Channels), per-chat mute
- Join `#hashtag` channels by name, add private ones by key
- Delivery you can see: retries, flood fallback, "heard N repeats", tap to resend
- Full keyboard with word suggestions, a T9 keypad (or a CardKB), quick replies, `@[name]` replies, contact cards

**Nodes and repeater admin**
- Contacts, repeaters and rooms with search, filters and distance
- "From MeshSonar": when a repeater was last heard, packets passed on, neighbors and battery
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
<img src="web/flasher/shots/heltec-v4-touch/chats.png" width="240" alt="Chats"> <img src="web/flasher/shots/heltec-v4-touch/map.png" width="240" alt="Offline map"> <img src="web/flasher/shots/heltec-v4-touch/drive.png" width="240" alt="Drive"><br>
<img src="web/flasher/shots/heltec-v4-touch/paths.png" width="240" alt="Every path of a message"> <img src="web/flasher/shots/heltec-v4-touch/discover.png" width="240" alt="Discover"> <img src="web/flasher/shots/heltec-v4-touch/words.png" width="240" alt="Word suggestions">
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
| [User guide](https://meshsonar.com/guide) | how to use the radio and the app, with pictures |
| `CHANGELOG.md` | what changed in each version |
| `docs/FEATURES.md` | every feature, how it works, limits |
| `docs/UPDATES.md` | over-the-air updates, web flasher, release process, per-board feeds, base map |
| `docs/APP-INTEGRATION.md` | local app API (`/api/app/v1`), pairing, mDNS, for the MeshSonar app |
| `docs/map-packs.md` | the offline street maps: format, style, how they are built |
| `docs/message-history.md` | how the radio and the app keep the same chats |
| `docs/bluetooth-link.md` | the Bluetooth link: speed, pairings |
| `THIRD_PARTY_NOTICES.md` | every component in the binary and its licence |

## Release (maintainers; publishes to https://meshsonar.com/firmware/)

1. Bump `MS_FW_VERSION` in `platformio.ini`, update `CHANGELOG.md`, commit.
2. `~/.venvs/inx/bin/python tools/release.py --channel stable --notes "..." --site <meshcore-insights checkout>/public/firmware`
   (builds the V4; add `--boards v4,r8` once a build has run on an R8. Checks the image, writes feeds, manifests, the page, the pictures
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
| `meshsonar_thinknode_m9` | Elecrow ThinkNode M9 (8 MB octal PSRAM, LR1110, keyboard, no touch) | Bluetooth and Wi-Fi TCP 5000 together |

Wi-Fi app link (0.4): with the radio on Wi-Fi, point the MeshCore or MeshSonar app at `<radio IP>:5000`. The first time,
the radio asks on its screen whether to allow that app (remembered; Wi-Fi page, hold the app card to forget). Private
key export/import, the device PIN and factory reset are refused over Wi-Fi.

V4-R8 + Kit V2: pins from MeshCore's `variants/heltec_v4_r8` and Heltec's backboard schematic (Expansion_board_V2.03.pdf).
The microSD card shares the display's SPI bus (CS GPIO 3) and is optional storage: a map pack copied to
`/maps/map.msmp` on the card is used when the flash `maps` partition is empty. Console `sd` shows the card.

LilyGo T-Deck and T-Deck Plus: touch, keyboard and trackball, one image: [docs/lilygo-tdeck.md](docs/lilygo-tdeck.md).

ThinkNode M9: everything is used with the keyboard (arrows, OK, Back, menu key): [docs/thinknode-m9.md](docs/thinknode-m9.md).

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

Tested on real radios by Battlehippo (Heltec V4-R8) and 511 (ThinkNode M9). Thank you.

Contributions welcome: see [CONTRIBUTING.md](CONTRIBUTING.md). Security reports: [SECURITY.md](SECURITY.md).
