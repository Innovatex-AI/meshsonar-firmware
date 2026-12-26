// Every path one message took. A flood packet collects the ID of each repeater that passes it on, so each copy of it that
// this radio hears carries the way it came. Copies with the same repeaters in the same order are ONE path ("heard 2 times");
// the same repeaters at another ID size are the same path. Paths are numbered in the order they arrived and keep their
// number. Pure (unit-tested natively in test/test_paths).
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace MSPathCore {
  static const int MAX_PATHS = 12;     // more than this many different paths of one message: counted, not kept
  static const int MAX_BYTES = 64;     // MeshCore's MAX_PATH_SIZE
  static const int HASH = 8;           // MeshCore's MAX_HASH_SIZE

  struct Path {
    uint8_t len;                       // MeshCore's path length byte: repeaters in the low 6 bits, ID size - 1 in the top 2
    uint8_t copies;
    int8_t snr4, rssi;                 // of the strongest copy
    uint16_t dt100;                    // tenths of a second after the first copy (a received message) or after sending
    uint8_t hop[MAX_BYTES];
    int hops() const { return len & 63; }
    int size() const { return (len >> 6) + 1; }
    const uint8_t* at(int i) const { return hop + i * size(); }
  };
  struct Rec {
    uint32_t id;                       // the message; 0 = a packet that has not become a message (yet)
    uint32_t t0;                       // millis() of the first copy or of sending
    uint8_t hash[HASH];                // MeshCore's packet hash: same type and content, whatever the path
    uint8_t n, more;                   // paths kept; copies that came by yet another path
    Path p[MAX_PATHS];
  };

  bool valid(uint8_t len);                                      // a path length MeshCore accepts
  bool same(const Path& a, uint8_t len, const uint8_t* hop);
  // one more copy; true when it is a new path
  bool add(Rec& r, uint8_t len, const uint8_t* hop, int8_t snr4, int8_t rssi, uint32_t now);
  int  copies(const Rec& r);

  // the saved form: only the bytes in use
  size_t packedSize(const Rec& r);
  size_t pack(const Rec& r, uint8_t* out, size_t room);         // bytes written, 0 = no room
  size_t unpack(Rec& r, const uint8_t* in, size_t len);         // bytes read, 0 = the end or not readable

  // KEEP messages with their paths, and WAIT packets that may still become one: a packet is heard before it is decoded
  static const int KEEP = 96, WAIT = 24;
  class Store {
  public:
    Rec* recs = nullptr;               // KEEP + WAIT of them, zeroed (the caller's memory)
    Rec* byId(uint32_t id);
    Rec* byHash(const uint8_t* hash);
    Rec* wait(const uint8_t* hash, uint32_t now);                         // the record of a packet not seen before
    Rec* claim(const uint8_t* hash, uint32_t id);                         // that packet is message id; nullptr = not heard
    Rec* make(uint32_t id, const uint8_t* hash, uint32_t t0);             // a message sent from here
    size_t save(uint8_t* out, size_t room) const;                         // newest first, as many as fit
    int  load(const uint8_t* in, size_t len);
  private:
    Rec* slot();
    int _head = 0, _whead = 0;
  };
}
