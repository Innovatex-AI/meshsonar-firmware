// Optional microSD card (Heltec WiFi LoRa 32 Expansion Kit V2). Built only with -D MS_HAS_SD (the V4-R8 target).
// The card shares the display's SPI bus (SPI3: SCK 16, MOSI 15, MISO 45) with its own chip select (GPIO 3), per the
// Kit V2 backboard schematic (Expansion_board_V2.03.pdf). Used as optional storage: a map pack at /maps/map.msmp is opened
// when the flash 'maps' partition has none, and other features may keep app files under /apps.
#pragma once
#include <stdint.h>

namespace fs { class FS; }

namespace MSSd {
  bool begin();              // mounts the card if there is one (call after the display is up); false without MS_HAS_SD
  bool present();            // built with SD support
  bool mounted();
  fs::FS* fs();              // nullptr when not mounted
  uint64_t totalBytes();
  uint64_t usedBytes();
  const char* stateText();   // "No card slot", "No card", "Card: 7.4 GB, 120 MB used"...
  void lock();               // hold the shared SPI bus while reading (waits for the display's transfers)
  void unlock();
}
