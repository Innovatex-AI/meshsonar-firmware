// MeshSonar Firmware (GPL-3.0). The radio's inbox for phone apps (2.1.1): every message the radio receives waits here,
// saved to flash, until an app has confirmed it, for any MeshCore app (ours, the stock MeshCore app, others).
// Logic and the reasons: MSInboxCore.h. This file is the glue:
//  - the touch UI's link (MSTap) pulls each message out of MeshCore's RAM queue as soon as it is there
//    (CMD_SYNC_NEXT_MESSAGE on the tap; MeshCore answers it like any app's)
//  - each app link (Bluetooth MSHandoff decorator, Wi-Fi MSTcp) passes its commands through onCommand(): an app's
//    SYNC_NEXT_MESSAGE is answered from the inbox; every frame it is sent goes through onWrite()
//  - a link that drops gives its unconfirmed message back (loop() watches isConnected())
//  - the inbox is written to SPIFFS /inbox.bin a moment after each change and before every restart, and read at boot
#pragma once
#include <stdint.h>
#include <stddef.h>

class BaseSerialInterface;

namespace MSInbox {
  void begin();
  void loop();
  void addLink(BaseSerialInterface* link);

  // an app link handed over a command. Returns > 0: the inbox answered it, write these `reply` bytes to that link only
  // and do not pass the command to MeshCore. 0: pass it to MeshCore as usual.
  size_t onCommand(BaseSerialInterface* link, const uint8_t* cmd, size_t len, uint8_t* reply);
  // a frame was (or failed to be) queued to an app link: tracks MeshCore's own answers to a passed SYNC_NEXT_MESSAGE
  void onWrite(BaseSerialInterface* link, const uint8_t* f, size_t len, bool ok);
  // the inbox's answer could not be queued to the link: it goes back
  void writeFailed(BaseSerialInterface* link);

  // the tap (MSUplink MSTap)
  size_t tapTake(uint8_t* dest);                   // a pull command for MeshCore, or 0
  bool tapFrame(const uint8_t* f, size_t len);     // true: an answer to our pull (consumed)
  void wake();                                     // MeshCore queued something: pull soon

  int waiting();                                   // messages on the radio no app has confirmed yet
  void describe(char* out, size_t n);              // one line for the console ("inbox")
  // test hook (console "inbox test N"): N synthetic messages, as if received while no app was connected
  int injectTest(int n);
  void flush();                                    // write now (before a restart)
}
