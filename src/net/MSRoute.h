// MeshSonar Firmware (GPL-3.0). Reply routing between the companion links (0.4).
// MeshCore's MultiSerialInterface writes every frame to every link. Pushes (codes 0x80 and up: new message, advert, ...)
// are meant for everyone, but a reply (codes under 0x80: OK, ERR, SENT, CONTACT, ...) answers one command. With the
// touch UI (MSTap), a Bluetooth app and a Wi-Fi app connected together, a reply reaching a link that did not ask can be
// paired with that app's own pending command. MeshCore answers a command at once, while handling it, so the link that
// sent the last command owns the replies; a contact sync (CMD_GET_CONTACTS) streams over many passes and stays with the
// link that asked until its END_OF_CONTACTS. Idea from Wadamesh's multi-transport companion (per-client reply routing).
// Each link calls onCommand() when it hands MeshCore a command and asks deliver() before writing a frame.
#pragma once
#include <stdint.h>

namespace MSRoute {
  struct St { const void* src = nullptr; const void* iter = nullptr; bool iter_end = false; };
  inline St& st() { static St s; return s; }
  static const uint8_t CMD_GET_CONTACTS = 4;
  static const uint8_t RESP_CONTACTS_START = 2, RESP_CONTACT = 3, RESP_END_OF_CONTACTS = 4;

  inline void onCommand(const void* who, uint8_t cmd) {
    St& s = st();
    if (s.iter_end) { s.iter = nullptr; s.iter_end = false; }
    s.src = who;
    if (cmd == CMD_GET_CONTACTS) { s.iter = who; s.iter_end = false; }
  }
  // true: write this frame to `who`
  inline bool deliver(const void* who, const uint8_t* f) {
    uint8_t code = f[0];
    if (code >= 0x80) return true;                       // push: every link
    St& s = st();
    if (code == RESP_CONTACTS_START || code == RESP_CONTACT || code == RESP_END_OF_CONTACTS) {
      const void* owner = s.iter ? s.iter : s.src;
      bool d = owner == nullptr || owner == who;
      if (d && code == RESP_END_OF_CONTACTS && owner == s.iter) s.iter_end = true;   // cleared at the next command
      return d;
    }
    return s.src == nullptr || s.src == who;
  }
}
