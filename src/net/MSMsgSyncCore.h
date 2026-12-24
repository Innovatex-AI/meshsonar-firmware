// MeshSonar Firmware (GPL-3.0). The radio's chat history for the MeshSonar app: pure logic, no Arduino (host tests:
// test/test_msgsync). Frames and rules: docs/message-history.md. One Session per app link; the Book is the message store.
#pragma once
#include <stdint.h>
#include <stddef.h>

namespace MSMsgSyncCore {

static const uint8_t CMD_GET = 0xF0, CMD_READ = 0xF1, PUSH_REC = 0xF8, PUSH_DONE = 0xF9, PUSH_CHANGED = 0xFA;
static const uint8_t CMD_PUT = 0xF2, CMD_PUT_CTL = 0xF3, PUSH_PUT_ACK = 0xFB;   // the phone's messages to the radio (2.4.3)
static const uint8_t PUT_BEGIN = 0, PUT_CHECK = 1, PUT_MERGE = 2;
static const size_t PUT_ACK_LEN = 17;
static const size_t REC_HDR = 27, PART_MAX = 143, OUT_MAX = REC_HDR + PART_MAX;
static const uint8_t DEFAULT_MAX = 16;
static const uint8_t RF_DELETED = 1, RF_VIA_APP = 2, RF_READ = 4, RF_CLOCK_UNSURE = 8;
static const uint32_t CHANGED_SETTLE_MS = 300;   // changes close together are one push

struct Rec {
  uint32_t id = 0, ts = 0, sender_ts = 0;
  uint8_t kind = 0, status = 0, flags = 0, hops = 0xFF;
  int8_t snr4 = 0;
  uint8_t key[6] = {};
  const char* sender = "";
  const char* text = "";
};

class Book {
public:
  virtual int count() = 0;                     // oldest first, ids increasing
  virtual uint32_t idAt(int i) = 0;
  virtual bool get(int i, Rec& r) = 0;         // false: not part of the history (command, note, drive ping)
  virtual uint32_t storeId() = 0;
};

int recParts(const Rec& r);
size_t recFrame(const Rec& r, int part, uint8_t* out);   // out: OUT_MAX bytes

class Session {
public:
  void reset() { *this = Session(); }
  bool asked() const { return _asked; }
  void get(uint32_t from, uint8_t max);
  void changed(uint32_t id, uint32_t now_ms);
  // the next frame for this link, 0 when none is due. Call it only when the link has room for the frame.
  size_t next(Book& b, uint8_t* out, uint32_t now_ms);

private:
  bool _asked = false, _page = false;
  uint32_t _from = 0, _last = 0;
  uint8_t _max = 0, _sent = 0, _part = 0;
  bool _low_set = false;
  uint32_t _low = 0, _low_ms = 0;
};

// ---------------------------------------------------------------- the phone's messages for the radio (2.4.3)
struct Staged {
  uint32_t ts, sender_ts;
  uint8_t kind, status, flags, hops;
  int8_t snr4;
  uint8_t key[6];
  char sender[24];     // cut as the radio cuts them
  char text[164];
};

typedef void* (*AllocFn)(size_t);
typedef void (*FreeFn)(void*);

// MSG_PUT frames put together to whole records, until the app asks for the merge. Holds no memory while empty.
class Stage {
public:
  static const int MAX = 300;
  Stage(AllocFn a, FreeFn f) : _alloc(a), _free(f) {}
  ~Stage() { clear(); }
  Stage(const Stage&) = delete;
  Stage& operator=(const Stage&) = delete;
  void clear();
  bool put(const uint8_t* f, size_t n);            // false: not a valid part, no memory, or MAX reached (the frame is dropped)
  int count() const { return _n; }
  bool noMemory() const { return _nomem; }
  Staged& at(int i) { return _block[i / BLOCK][i % BLOCK]; }

private:
  static const int BLOCK = 25;
  struct Partial { uint8_t hdr[REC_HDR]; uint8_t next; uint8_t buf[256]; };   // next: the part expected, 0 = none open
  bool add(const uint8_t* hdr, const uint8_t* p, size_t n);
  AllocFn _alloc; FreeFn _free;
  Partial* _p = nullptr;
  Staged* _block[MAX / BLOCK] = {};
  int _n = 0;
  bool _nomem = false;
};

// One message in a merge: a stored one (id != 0) or a staged one (id 0).
static const uint8_t MF_DELETED = 1;   // stored, deleted on the radio: a copy of it is not added again
static const uint8_t MF_READ = 2;      // staged: read on the phone
static const uint8_t MF_SKIP = 4;      // staged: not to be added. Stored: its channel is no longer on the radio
struct Item {
  uint32_t id, ts, sender_ts;
  uint16_t src;                        // index in the ring or in the staged records
  uint8_t kind, flags;
  uint8_t key[6];                      // channel: slot and tag. The caller gives a staged one the slot of this radio
  const char* text;
};

bool sameMessage(const Item& stored, const Item& staged);
// Puts the staged messages the radio does not have among the stored ones by time; the stored ones keep their order.
// `add` is reordered. out: room for n_have + n_add items; `keep` of them stay. As when a message comes in, a full radio
// lets the oldest channel or deleted messages go before a chat (contacts, rooms, command replies, notes), as long as
// there are fewer than CHAT_KEEP of those. Returns how many are in out, `added` of them new; added 0: nothing to do.
static const int CHAT_KEEP = 200;
int mergePlan(const Item* have, int n_have, Item* add, int n_add, int keep, Item* out, int& added);
// The read mark of one chat after a merge, as an index in `out` (-1: none). was: its mark before (an old id).
int mergeMark(const Item* out, int n, uint8_t conv, const uint8_t key[6], uint32_t was);
inline uint8_t convOf(uint8_t kind) { return kind == 2 || kind == 3 ? 1 : 0; }
inline bool incoming(uint8_t kind) { return kind == 0 || kind == 2 || kind == 4; }

struct PutAck { uint8_t op; bool ok; uint16_t staged, added, room; uint32_t store_id, newest_id; };
size_t putAckFrame(const PutAck& a, uint8_t* out);   // out: PUT_ACK_LEN bytes

}  // namespace MSMsgSyncCore
