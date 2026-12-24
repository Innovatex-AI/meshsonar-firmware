// MeshSonar Firmware (GPL-3.0). The radio's chat history for the MeshSonar app: pure logic, no Arduino (host tests:
// test/test_msgsync). Frames and rules: docs/message-history.md. One Session per app link; the Book is the message store.
#pragma once
#include <stdint.h>
#include <stddef.h>

namespace MSMsgSyncCore {

static const uint8_t CMD_GET = 0xF0, CMD_READ = 0xF1, PUSH_REC = 0xF8, PUSH_DONE = 0xF9, PUSH_CHANGED = 0xFA;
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

}  // namespace MSMsgSyncCore
