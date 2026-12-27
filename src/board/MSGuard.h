// MeshSonar Firmware (GPL-3.0). Data guard for radios that come from another firmware (MS_DATA_GUARD: T-Deck, ThinkNode M9).
// MeshCore's start-up formats a storage it cannot read and makes a new key when it finds none; both would cost the owner
// their identity, contacts and channels. run() is called at the end of the board's radio_init(), just before that code:
//  - storage that cannot be read and is not empty: nothing is changed until the owner types ERASE
//  - no key: the copies other MeshCore firmwares keep are looked for; with none, and data here, the owner is asked
//  - lists that were kept on the memory card are copied in; more contacts than fit are kept in /contacts3.full
// Copies only, nothing is deleted. After run() SPIFFS is mounted, so MeshCore's own begin(true) changes nothing.
#pragma once
#include <stdint.h>

namespace MSGuard {
  void run();
  const char* report();        // one line per decision, for the hardware check and the log
}

// Each board: a key of its keyboard (letters, 0x0D, 0x08), or 0. Used only on the guard's own screens, before the UI runs.
uint8_t msGuardKey();
