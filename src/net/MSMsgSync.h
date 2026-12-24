// MeshSonar Firmware (GPL-3.0). Keeps the radio's chats and the phone's chats the same (2.4.0, docs/message-history.md):
//  - the MeshSonar app reads the radio's own message history and shares read marks (frames 0xF0, 0xF1, 0xF8 to 0xFA);
//  - it gives the radio the messages the radio does not have (2.4.3: 0xF2, 0xF3, 0xFB);
//  - a message any MeshCore app sends through this radio is also stored in the radio's own chats;
//  - a delivery confirmation that came while no app was connected is pushed again to the next app (the normal MeshCore
//    push, so every app gains).
// Both app links (MSHandoff for Bluetooth, MSTcp for Wi-Fi) call in here. MeshCore itself is untouched.
#pragma once
#include <stdint.h>
#include <stddef.h>

class UITask;
class BaseSerialInterface;

namespace MSMsgSync {
  void begin(UITask* t);
  void addLink(BaseSerialInterface* link, const char* name);               // for the console
  // a command from an app link. true: it was ours, do not pass it on
  bool onCommand(BaseSerialInterface* link, const uint8_t* cmd, size_t len);
  void onWrite(BaseSerialInterface* link, const uint8_t* f, size_t len);   // MeshCore's frames to that link
  size_t next(BaseSerialInterface* link, uint8_t* out);                    // our next frame for it (up to 170 bytes), or 0
  void linkLost(BaseSerialInterface* link);

  void changed(uint32_t id, const void* except = nullptr);   // a stored message was added or changed
  void lateAck(uint32_t ack, uint32_t trip_ms);              // delivered while no app was connected
  void print();                                              // console "msgsync": one line per app link, no message text
}
