// MeshSonar Firmware (GPL-3.0). T-Deck: what the owner wrote about people (nickname, note, blocked) and every node heard.
// MeshCore's contact has no room for either, and an advert overwrites the name in it, so both are kept apart from the
// contacts. Pure C++ (test/test_people): the caller gives the memory and writes the files (MSUIPeople.cpp).
#pragma once
#include <stdint.h>
#include <stddef.h>

namespace MSPeople {
static const int NICK = 31, NOTE = 80;        // bytes of text
static const int MAX_RECS = 400, MAX_HEARD = 300;

struct Rec { uint8_t key[6]; uint8_t blocked; char nick[NICK + 1]; char note[NOTE + 1]; char real[32]; };   // real: the name it had last, to know its channel messages
struct Heard { uint8_t key[32]; char name[32]; uint8_t type, hops; uint8_t seen; uint8_t spare; uint32_t last; int32_t lat, lon; };   // 80 bytes; lat/lon 1e-6 degrees, 0 0 = none

// valid UTF-8 without control characters, cut at a whole character; returns the length
size_t clean(char* out, size_t cap, const char* in);

class Store {
public:
  void init(Rec* mem, int max) { r_ = mem; max_ = max; n_ = 0; blocked_ = 0; }
  int count() const { return n_; }
  const Rec& at(int i) const { return r_[i]; }
  const Rec* find(const uint8_t* key6) const;
  const Rec* byName(const char* real, size_t cut) const;   // the node's own name; cut: the name was shortened to so many bytes
  // nullptr = leave as it is, "" = clear; blocked -1 = leave. A record with nothing in it is dropped. False = full.
  bool set(const uint8_t* key6, const char* nick, const char* note, int blocked);
  bool realName(const uint8_t* key6, const char* name);    // true when it changed
  int blocked() const { return blocked_; }
  bool dirty = false;
  size_t encode(uint8_t* out, size_t cap) const;           // 0 = did not fit; out = nullptr gives the size
  bool decode(const uint8_t* in, size_t n);                // false: damaged (what was read until then stays)
private:
  Rec* r_ = nullptr; int n_ = 0, max_ = 0, blocked_ = 0;
  Rec* mut(const uint8_t* key6);
};

class HeardList {                                          // newest first
public:
  void init(Heard* mem, int max) { h_ = mem; max_ = max; n_ = 0; }
  int count() const { return n_; }
  const Heard& at(int i) const { return h_[i]; }
  const Heard* find(const uint8_t* key, int len = 6) const;
  void add(const Heard& x);                                // replaces the older entry of that key
  void seenAll();                                          // the list was looked at
  int unseen() const;
  bool dirty = false;
  size_t encode(uint8_t* out, size_t cap) const;
  bool decode(const uint8_t* in, size_t n);
private:
  Heard* h_ = nullptr; int n_ = 0, max_ = 0;
};
bool sameName(const char* a, const char* b);               // ASCII case does not matter
}
