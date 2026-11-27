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
  - `src/ui/MSUI.*`: LVGL 9 screens (Home, Chats, Thread + keyboard, Nodes, Map, More, Device info).
  - `src/ui/lv_psram_alloc.c`: LVGL's heap lives in PSRAM so Bluetooth keeps enough internal RAM.
  - `src/ui/MSConsole.*` + `tools/devconsole.py`: USB serial dev console (screenshots, injected taps).
  - `src/fonts/`: Barlow (SIL OFL, `assets/fonts/Barlow-OFL.txt`), converted with lv_font_conv 1.5.3.
- Default radio settings are the US preset (910.525 MHz, BW 62.5, SF7, CR5), set by build flags. Stock MeshCore
  defaults to the EU frequency.

## Build and flash

```
pio run                                   # build
pio run -t upload --upload-port /dev/cu.usbmodemXXXX
```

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

MeshCore: MIT (`core/MeshCore/license.txt`). LVGL: MIT. LovyanGFX: FreeBSD. Barlow: SIL OFL 1.1. Lua 5.4.9: MIT (`lib/lua54/LICENSE`).
More detail per library: `THIRD_PARTY_NOTICES.md`.
No GPL code. No wadamesh code: wadamesh was used only as a feature checklist.
