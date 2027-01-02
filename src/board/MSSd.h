// Optional microSD card (Heltec WiFi LoRa 32 Expansion Kit V2). Built only with -D MS_HAS_SD (the V4-R8 target).
// The card shares the display's SPI bus (SPI3: SCK 16, MOSI 15, MISO 45) with its own chip select (GPIO 3), per the
// Kit V2 backboard schematic (Expansion_board_V2.03.pdf). Used as optional storage: a map pack at /maps/map.msmp is opened
// when the flash 'maps' partition has none.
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
  bool unreadable();         // a card answers, but holds no FAT file system (new, exFAT or damaged)
  bool format();             // only such a card: makes it FAT32. The loop stands still meanwhile, up to some minutes
  uint32_t speed();          // Hz in use
  void console(const char* arg);   // serial "sd": state; "sd hz N": another speed from now on (saved); "sd test [KB]": writes, reads back, compares
  void lock();               // hold the shared SPI bus while reading (waits for the display's transfers)
  void unlock();
}
