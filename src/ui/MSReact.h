// Emoji reactions other MeshCore apps send as ordinary text messages. Here they are only read, never sent (the same rule as
// the phone app): a reaction shows under the message it names, or reads "Reacted 👍" where that message is not here.
// Two forms are in use:
//   short   r:{hash}:{index}                                  hash = shortHash(), index = place in the list of 184 emoji
//   long    @[{name}]{emoji}\n{hash}, {emoji}@[{name}]\n{hash}, and in a direct message {emoji}\n{hash}    hash = longHash()
// Pure (unit-tested natively in test/test_react).
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace MSReact {
  struct Reaction {
    char emoji[32];
    char hash[9];      // 4 characters in the short form, 8 in the long one
    char target[40];   // long form in a channel: who wrote the message; "" = not said
    bool isShort;
  };
  typedef void (*Sha256)(uint8_t* out, size_t out_len, const uint8_t* a, int a_len, const uint8_t* b, int b_len);   // mesh::Utils::sha256

  bool parse(const char* text, Reaction& r);                      // false = ordinary text
  const char* shown(const char* text, char* buf, size_t n);       // "Reacted 👍" for a reaction, otherwise text itself
  // sender: nullptr in a direct message. ts: the time in the packet.
  void shortHash(const char* text, uint32_t ts, const char* sender, char out[5]);
  void longHash(const char* text, uint32_t ts, bool room, Sha256 sha, char out[9]);
  // does r name this message? sender: who wrote it, nullptr in a direct message
  bool names(const Reaction& r, const char* text, uint32_t ts, const char* sender, bool room, Sha256 sha);
}
