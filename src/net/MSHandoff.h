// MeshSonar "store and hand off" over Bluetooth (docs/handoff-protocol.md).
//
// A decorator around the Bluetooth BaseSerialInterface registered in MeshCore's MultiSerialInterface: frames 0xE0-0xE3 from
// the phone app are taken here (backlog info, get, ack; open the local web server), everything else passes through unchanged.
// Backlog records go only to the Bluetooth link, one per free send slot, so MeshCore's own replies are never starved.
// Generic over the wrapped interface (Bluedroid SerialBLEInterface or the NimBLE one): only BaseSerialInterface is used.
#pragma once
#include <Arduino.h>

class MultiSerialInterface;
class BaseSerialInterface;

namespace MSHandoff {
  // swaps the decorator in for ble (removeInterface / addInterface as InterfaceType::Bluetooth); call after it was added
  void begin(MultiSerialInterface* mux, BaseSerialInterface* ble);

  // File transfer over Bluetooth (FX_*, docs/handoff-protocol.md "File transfer"): map pack, firmware, packet log.
  bool mapBusy();                            // a map pack is being written: the map must keep the pack closed
  bool takePackChanged();                    // true once after a map pack transfer ended (reopen the pack)
  bool active();                             // a transfer is running (keep the screen on, show progress)
  int  progress();                           // 0..100
  bool progressText(char* out, size_t n);    // "Receiving map pack 43%"; false when none runs
  bool takeResult(char* out, size_t n);      // true once with the outcome line when a transfer ended
}
