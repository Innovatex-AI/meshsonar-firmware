// MeshSonar Firmware (GPL-3.0). The radio's inbox for phone apps: pure logic, no Arduino (host tests: test/test_inbox).
//
// Why (Andy, 2026-12-06: messages missing in our app and in the stock MeshCore app). MeshCore's companion keeps the
// messages for the phone in a RAM queue (MyMesh::offline_queue) and DELETES each one the moment an app's
// CMD_SYNC_NEXT_MESSAGE takes it, before anyone knows the phone got it. A Bluetooth drop, a full send buffer, an app the
// phone suspends or kills in between, or any restart of the radio lost messages for every app.
//
// The inbox sits between MeshCore and the app links, without patching MeshCore:
//  - MSInbox (glue) pulls every message out of MeshCore's RAM queue into this box at once, and saves the box to flash.
//  - An app's SYNC_NEXT_MESSAGE is answered from the box. The answered message is "in flight" for that link and stays
//    in the box; it is deleted only when the same link asks for the NEXT message, which every MeshCore app does after
//    it has handled one (it syncs until NO_MORE_MESSAGES). If the link drops first, the message goes back to the front
//    of the box and the next app to connect gets it again. Worst case is a duplicate (the apps drop repeats by sender,
//    timestamp and text), never a loss.
//  - Frames are kept in the V3 form (SNR byte + 2 reserved) and handed to each link in the version that link asked
//    for with CMD_DEVICE_QUERY, as MeshCore would.
//  - Full: the oldest drive ping makes room first, then the oldest channel message (as MeshCore), then the oldest direct
//    message. A drive ping never pushes out a message: with no older ping in the box, the new one is not kept.
#pragma once
#include <stdint.h>
#include <stddef.h>

namespace MSInboxCore {

static const int FRAME_CAP = 176;   // MeshCore MAX_FRAME_SIZE is 172
static const int MAX_LINKS = 4;

// companion protocol codes (examples/companion_radio/MyMesh.cpp)
static const uint8_t CMD_SYNC_NEXT_MESSAGE = 10, CMD_DEVICE_QUERY = 22;
static const uint8_t RESP_CONTACT_MSG = 7, RESP_CHANNEL_MSG = 8, RESP_NO_MORE = 10, RESP_CONTACT_MSG_V3 = 16,
                     RESP_CHANNEL_MSG_V3 = 17, RESP_CHANNEL_DATA = 27, PUSH_MSG_WAITING = 0x83;

inline bool isMessage(uint8_t code) {
  return code == RESP_CONTACT_MSG || code == RESP_CHANNEL_MSG || code == RESP_CONTACT_MSG_V3 || code == RESP_CHANNEL_MSG_V3 ||
         code == RESP_CHANNEL_DATA;
}
inline bool isChannel(uint8_t code) { return code == RESP_CHANNEL_MSG || code == RESP_CHANNEL_MSG_V3 || code == RESP_CHANNEL_DATA; }

// A message frame in the form a link of protocol version `ver` expects (ver >= 3: codes 16/17 with SNR and 2 reserved
// bytes; below: codes 7/8 without them; CHANNEL_DATA_RECV is the same for all). Returns the new length, 0 if it does not
// fit or is not a message.
int convert(const uint8_t* in, int n, uint8_t* out, int cap, uint8_t ver);

// A wardriving ping: two capital letters, a colon, then 6 to 24 letters, digits, '_' or '-' and nothing else
// ("MS:" + 10 [0-9a-z] from MeshSonar, other apps' pings have the same shape). text: without the sender's name.
bool pingShape(const char* text, size_t n);

struct Frame { uint8_t len; uint8_t buf[FRAME_CAP]; };

class Box {
public:
  // storage: cap frames (PSRAM on the radio)
  void begin(Frame* storage, int cap);
  // true for a channel slot that holds #wardriving: only there is a ping-shaped text a drive ping
  bool (*pingSlot)(uint8_t slot) = nullptr;

  // a message taken out of MeshCore (any version): appended. False when it is not a message.
  bool push(const uint8_t* f, int n);

  // a link sent SYNC_NEXT_MESSAGE. Its previous message is confirmed (deleted). Returns the length of the next message
  // written to out in the link's version, or 0: the box is empty, pass the command to MeshCore.
  int onSync(const void* link, uint8_t ver, uint8_t* out);
  // MeshCore itself answered a passed SYNC_NEXT_MESSAGE of this link with a message (it arrived between two pulls): it
  // is in flight for that link like one from the box.
  void onPassReply(const void* link, const uint8_t* f, int n);
  // the link dropped (or its write failed): its message in flight goes back to the front.
  void linkLost(const void* link);

  int queued() const { return n; }              // waiting, not handed out
  int inFlight() const;                         // handed out, not confirmed
  int total() const { return n + inFlight(); }
  bool dirty() const { return _dirty; }
  void clean() { _dirty = false; }

  // flash image: in-flight messages first (they are older), then the queue. load() puts everything in the queue.
  size_t serialize(uint8_t* out, size_t cap) const;
  static constexpr size_t maxImage(int cap) { return 8 + (size_t)cap * (1 + FRAME_CAP); }
  bool load(const uint8_t* in, size_t len);

  uint32_t pushed = 0, served = 0, confirmed = 0, requeued = 0, dropped = 0, dropped_pings = 0;

private:
  Frame* q = nullptr;
  int cap = 0, head = 0, n = 0;
  struct Slot { const void* link; bool used; Frame f; };
  Slot infl[MAX_LINKS] = {};
  bool _dirty = false;

  Frame& at(int i) { return q[(head + i) % cap]; }
  const Frame& at(int i) const { return q[(head + i) % cap]; }
  void removeAt(int i);
  bool makeRoom(bool for_ping);
  bool isPing(const Frame& f) const;
  bool pushFront(const Frame& f);
  bool pushBack(const uint8_t* f, int n);
  Slot* slot(const void* link, bool create);
};

}  // namespace MSInboxCore
