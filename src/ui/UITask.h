// MeshSonar touch UI host. Plugs into MeshCore's companion_radio example through AbstractUITask, the same interface the
// stock UI uses (the mesh code itself is untouched), and keeps everything a phone app would: a persistent message store,
// conversations with unread counts, DM delivery with retries, and repeater/room replies.
#pragma once

class UITask;   // MeshCore 1.19: target.h (reached through MyMesh.h below) declares `extern UITask ui_task;`

#include "MSPathCore.h"
#include <MeshCore.h>
#include <helpers/ui/DisplayDriver.h>
#include <helpers/SensorManager.h>
#include <helpers/MultiSerialInterface.h>
#include <Arduino.h>

#include <helpers/ui/AbstractUITask.h>   // MeshCore 1.19: moved from examples/companion_radio
#include <helpers/CompanionNodePrefs.h>  // MeshCore 1.19: NodePrefs moved here
// MeshCore 1.19: MyMesh.h uses the variant's `sensors` global. target.h includes this header before it declares
// `sensors`, so declare it here (same declaration as the Heltec V4 / V4-R8 target.h).
#include <helpers/sensors/EnvironmentSensorManager.h>
extern EnvironmentSensorManager sensors;
#include "MyMesh.h"                       // the_mesh, MyMesh (1.18 got these through AbstractUITask.h)

namespace MSMsgSyncCore { struct Rec; class Stage; }
struct AdvertPath;   // MyMesh.h (complete in UITask.cpp; MyMesh.h -> target.h -> this header comes first)

enum MsgKind : uint8_t { MK_DM_IN = 0, MK_DM_OUT = 1, MK_CH_IN = 2, MK_CH_OUT = 3, MK_ROOM_IN = 4, MK_CLI_IN = 5, MK_CLI_OUT = 6, MK_NOTE = 7 };   // MK_NOTE: a line written by this radio into a contact's thread (ping result)
enum MsgStatus : uint8_t { MS_SENDING = 0, MS_SENT_FLOOD = 1, MS_SENT_DIRECT = 2, MS_DELIVERED = 3, MS_FAILED = 4, MS_HEARD = 5 };

struct MSMessage {
  uint32_t id;            // increasing, survives reboots
  uint8_t  kind;          // MsgKind
  uint8_t  status;        // MsgStatus (outgoing)
  uint8_t  attempt;       // DM: MeshCore attempt number of the newest try (0, 1, 2 ...; goes on counting on Send again)
  uint8_t  flags;         // MSF_* below; outgoing DM of this radio: bits 1-6 are the MSRetry cycle
  int8_t   snr4;          // incoming: SNR x4
  uint8_t  hops;
  uint8_t  key[6];        // DM/room/CLI: contact key prefix; channel: key[0] = channel index, key[1..5] = channel tag (2.3+, 0 before)
  char     peer[32];      // contact or channel name
  char     sender[24];    // channel: who wrote it
  char     text[164];
  uint32_t ts;            // RTC (UTC) when sent/received; corrected when the clock turns out to have been wrong
  uint32_t sender_ts;     // the timestamp in the packet, ours or the sender's (0 unknown: stored before 2.4)
  uint32_t ack;           // outgoing DM: expected ACK
  uint32_t sent_ms;       // outgoing: millis() of the last attempt
  uint32_t timeout_ms;    // outgoing: firmware estimate +20 %; delivered: round trip
};

static const uint8_t MSF_DELETED = 1;        // hidden here for good
static const uint8_t MSF_CLOCK_UNSURE = 2;   // incoming only: the radio's clock was not trusted when it came
static const uint8_t MSF_VIA_APP = 0x80;     // outgoing: sent by a phone app through this radio. The app does the retries, never the radio
// the timestamp an outgoing message went on the air with
inline uint32_t msWireTs(const MSMessage* m) { return m->sender_ts ? m->sender_ts : m->ts; }
// the time to show: when it was sent. The sender's clock counts unless it is clearly wrong (the phone app's rule: more
// than 5 minutes ahead of, or 180 days behind, the time it arrived); then the time it arrived.
inline uint32_t msWhen(const MSMessage* m) {
  bool out = m->kind == MK_DM_OUT || m->kind == MK_CH_OUT || m->kind == MK_CLI_OUT || m->kind == MK_NOTE;
  if (out || m->sender_ts < 1700000000UL) return m->ts;
  uint32_t ahead = m->flags & MSF_CLOCK_UNSURE ? 180UL * 86400UL : 300;   // a clock not set yet runs behind
  if (m->sender_ts > m->ts + ahead || m->sender_ts + 180UL * 86400UL < m->ts) return m->ts;
  return m->sender_ts;
}

// Extra details for the newest messages (Details sheet): how it travelled, and for our channel posts each repeat heard.
// Kept apart from MSMessage so the saved message file keeps its format; saved to /msgx.bin.
struct MSRepeat { uint8_t hop[3]; uint8_t hsz; uint8_t hops; int8_t snr4; int8_t rssi; uint16_t dt100; };   // dt100: 0.1 s after sending
struct MSMsgX {
  uint32_t id;
  uint8_t route;          // 0 unknown, 1 flood, 2 direct
  uint8_t path_len;       // MeshCore encoding: bits 6-7 hash size - 1, bits 0-5 count; 0xFF unknown
  uint8_t path[24];       // incoming: the path it came by; outgoing direct: the stored route used
  int8_t rssi;            // incoming: dBm
  uint8_t nrep;           // repeats heard (all), rep[] keeps the first MSX_REPS
  uint8_t len;            // packet size in bytes (incoming)
  uint8_t pad;
  MSRepeat rep[10];
};
static const int MSX_REPS = 10;

struct MSConv {
  uint8_t kind;           // 0 = direct (contact), 1 = channel, 2 = room
  uint8_t key[6];
  char name[32];
  char last[80];
  uint32_t ts;
  uint32_t last_id;
  int unread;
  uint8_t last_status;    // of the last outgoing message (for the tick)
  bool last_mine;
  bool awaiting_reply;    // the newest chat message is incoming and unread (filter "Unread, not replied")
};

class UITask : public AbstractUITask {
public:
  // MeshCore 1.19: the variant's target.cpp builds the UI task as UITask(&board, &display); main.cpp then calls
  // begin() with the interface manager, the mesh, the BLE PIN and the firmware strings.
  UITask(mesh::MainBoard* board, DisplayDriver* display) : AbstractUITask(board, nullptr) { _display = display; }

  void begin(DisplayDriver* display, SensorManager* sensors, NodePrefs* node_prefs, MultiSerialInterface* serial,
             void* mesh, uint32_t ble_pin, const char* fw_version, const char* fw_build_date);
  // Channel history follows the channel, not the slot number: a channel message is shown in slot key[0] only while
  // that slot still holds the channel it was written in (tag in key[1..5]; untagged pre-2.3 messages stay with the slot).
  static bool chanCurrent(const MSMessage* m);
  static bool chanTag(int idx, uint8_t out[5]);

  // MeshCore 1.19 removed MyMesh::getRecentlyHeard() and MyMesh::advert(); the UI keeps the same table itself
  // (same eviction and order as 1.18's advert_paths) and builds the advert the way 1.18 did.
  int getRecentlyHeard(AdvertPath dest[], int max_num);
  bool sendAdvert();
#ifdef MS_TDECK_UI
  void appContactAdded(const uint8_t* pub);
  void touched() { _seq++; }   // names, blocks or pins changed: lists are drawn again
#endif

  // AbstractUITask
  void notify(UIEventType t = UIEventType::none) override;
  void loop() override;

  // MeshEventListener (MeshCore 1.19)
  void onMessageRecv(mesh::Packet* pkt, const ContactInfo& from, uint8_t txt_type, uint32_t sender_timestamp, const char* text) override;
  void onChannelMessageRecv(mesh::Packet* pkt, ChannelDetails& channel_details, const char* text) override;
  void onQueueSizeChanged(int msgcount) override;
  void onDiscoveredContact(ContactInfo& contact, bool is_new, uint8_t path_len, const uint8_t* path) override;
  void onACKRecv(uint32_t ack_crc) override;
  void onControlDataRecv(const mesh::Packet* pkt) override;
  void onTraceRecv(mesh::Packet* pkt, uint32_t tag, uint32_t auth_code, uint8_t flags, const uint8_t* path_snrs, const uint8_t* path_hashes, uint8_t path_len) override;

  // used by the UI
  SensorManager* sensors() const { return _sensors; }
  NodePrefs* prefs() const { return _prefs; }
  mesh::MainBoard* board() const { return _board; }
  // Battery reading for the UI, at most one real read per 20 s. The V4 read waits 10 ms for the divider and takes 8 ADC
  // samples, and the status bar, Home, Settings and the app API all asked for it every second or two (2026-12-05).
  uint16_t battMv();
  bool bleOn() const { return isBluetoothEnabled(); }
  bool appConnected() const;
  void setBle(bool on);   // the choice in Settings or the quick panel; kept across restarts

  int  messageCount() const { return _msg_count; }
  const MSMessage* message(int i) const;    // 0 = oldest
  uint32_t changeSeq() const { return _seq; }
  uint32_t lastRxMillis() const { return _last_rx_ms; }

  // conversations (newest first); unread counts from saved read markers
  int  conversations(MSConv* out, int max, bool include_empty_channels);
  int  unread() const;                                   // all conversations
  int  unreadFor(uint8_t conv_kind, const uint8_t* key) const;
  uint32_t readMark(uint8_t kind, const uint8_t* key) const;
  static uint8_t convKindOf(uint8_t msg_kind);
  static bool convMatch(const MSMessage* m, uint8_t conv_kind, const uint8_t* key);
  void markRead(uint8_t conv_kind, const uint8_t* key);
  void markReadUpTo(uint8_t conv_kind, const uint8_t* key, uint32_t up_to_id, const void* link);   // read on the phone
  void markAllRead();
  void deleteConversation(uint8_t conv_kind, const uint8_t* key);
  bool deleteMessage(uint32_t msg_id);   // one message (2.2.0, as the app's Delete): hidden here for good; a DM still
                                         // being retried stops trying; a resend of it by the sender is not shown again

  bool sendDM(const uint8_t* key_prefix, const char* text);
  bool sendChannel(int channel_idx, const char* text);
  bool sendPing(int channel_idx, const char* text, uint32_t* epoch, const char* region_scope = "");   // a drive ping: sent, not kept as a message
  // a phone app sent this through the radio (MSMsgSync): stored like our own sends; the app's retries update the same message
  void appSentDM(const uint8_t* key_prefix, uint32_t ts, uint8_t attempt, const char* text, bool flood, uint32_t ack, uint32_t est_ms);
  void appSentChannel(int channel_idx, uint32_t ts, const char* text);
  bool historyRec(const MSMessage* m, MSMsgSyncCore::Rec& r) const;
  uint32_t storeId() const { return _store_id; }
  // Puts messages the phone has and this radio lacks among the stored ones, by time (docs/message-history.md). When any
  // were added, every message has a new id and the history a new store id. False: not possible now, nothing changed.
  bool mergeStaged(MSMsgSyncCore::Stage& st, int& added, const void* link);
  static int messageRoom();                  // how many messages the radio keeps
  const MSPathCore::Rec* paths(uint32_t id) const { return const_cast<UITask*>(this)->_p.byId(id); }   // the ways a message came; nullptr = not kept
  uint32_t idNow(uint32_t id) const;         // an id taken before the last merge, as it is now
  void clockMoved(int32_t by_s, bool was_trusted);   // the clock was corrected: so are the times taken from it since start
  bool sendCLI(const uint8_t* key_prefix, const char* cmd);   // repeater/room admin command (reply arrives as MK_CLI_IN)
  bool resend(uint32_t msg_id);
  // "Auto-retry DMs" (Settings, default On): MSRetry policy for DMs sent from now on
  void setAutoRetry(bool on) { _auto_retry = on; }
  bool autoRetry() const { return _auto_retry; }
  void addNote(const uint8_t* key_prefix, const char* peer, const char* text);   // local line in a contact's thread (MK_NOTE)

  // last trace / discovery results for the tools screens
  // A trace path holds 1-byte hashes; MeshCore appends one SNR per hop to the packet path (at most 63), so a trace can
  // be up to 63 entries: 31 hops out, the far end and 31 back.
  static const int TRACE_MAX = 63;
  struct TraceResult {
    uint32_t tag; uint8_t len; uint8_t hashes[TRACE_MAX + 1]; int8_t snrs[TRACE_MAX + 2]; uint32_t at_ms;   // answer
    uint8_t key[6];          // the contact (or discovered node) it was started for
    uint8_t sent_len;        // entries in the path sent
    uint32_t started_ms, timeout_ms;   // started_ms 0 = never started
  };
  struct Discovered { uint8_t prefix[8]; uint8_t type; int8_t snr_out4; int8_t snr_in4; uint32_t at_ms; };
  const TraceResult& lastTrace() const { return _trace; }
  bool traceWaiting() const;   // started, no answer yet, not timed out
  int  discovered(Discovered* out, int max) const;
  bool startDiscovery();
  uint32_t discoveryStartedMs() const { return _disc_started_ms; }   // 0 = none yet
  bool startTrace(const uint8_t* path, uint8_t len, const uint8_t* key6 = nullptr);
  void onRawRx(const uint8_t* raw, size_t len, int8_t snr4);   // marks our own channel messages "heard" when repeated
  const MSMsgX* msgX(uint32_t id) const;   // nullptr when no details were kept

private:
  MSMsgX* xFor(uint32_t id);   // finds or makes the record
  void xLoad(); void xSaveIfDue();
  // every path of the last 96 messages (MSPathCore), in PSRAM and in /msgp.bin
  MSPathCore::Store _p; uint32_t _p_dirty_ms = 0;
  void pLoad(); void pSaveIfDue(bool now = false);
  void pathHeard(const mesh::Packet& pk, int8_t snr4);
  void pathOwn(const MSMessage* m, const mesh::Packet& pk, int8_t snr4);
  void pathClaim(uint32_t id, mesh::Packet* pk);
  bool _auto_retry = true;
  MSMsgX* _x = nullptr; int _x_head = 0; uint32_t _x_dirty_ms = 0, _ch_listen_until = 0;
  DisplayDriver* _display = nullptr;
  static const int RECENT_N = 16;
  AdvertPath* _recent = nullptr;   // RECENT_N entries, allocated in begin()
  SensorManager* _sensors = nullptr;
  NodePrefs* _prefs = nullptr;
  MSMessage* _msgs = nullptr;
  int _msg_head = 0, _msg_count = 0;
  uint32_t _next_id = 1;
  uint32_t _seq = 1;
  uint32_t _last_rx_ms = 0;

  struct ReadMark { uint8_t kind; uint8_t key[6]; uint32_t last_read_id; };
  ReadMark* _reads = nullptr; int _nreads = 0; uint32_t _reads_dirty_ms = 0;   // 64, PSRAM

  TraceResult _trace = {};
  Discovered* _disc = nullptr; int _ndisc = 0; uint32_t _disc_tag = 0;   // 24, PSRAM
  uint32_t _disc_started_ms = 0;

  MSMessage* pushMessage();
  MSMessage* ringTake();
  MSMessage* findById(uint32_t id);
  void persistAdd(const MSMessage& m);
  void persistUpdate(const MSMessage& m);
  void rewriteStore();
  void setReadMark(uint8_t kind, const uint8_t* key, uint32_t id);
  void storeCheck();                       // finishes a rewrite that failed, and the store id after a merge
  bool sinceBoot(uint32_t id) const;
  uint32_t _rewrite_due_ms = 0, _store_id_due_ms = 0, _file_first = 0; uint8_t _store_tries = 0;
  struct Moved { uint32_t was, now; };
  Moved* _moved = nullptr; int _nmoved = 0; uint32_t _moved_top = 0;   // the last merge, by old id; new ids are above _moved_top
  uint32_t* _boot_ids = nullptr; int _nboot = 0;   // messages since start that got a new id in a merge (clockMoved)
  void readTo(uint8_t kind, const uint8_t* key, uint32_t top, const void* link);
  MSMessage* findAppSent(uint8_t kind, const uint8_t* key, uint32_t ts, const char* text);
  uint32_t _store_id = 0, _boot_id = 1;
  void loadStore();
  void saveReads();
  void loadReads();
  void checkTimeouts();
  bool sendAttempt(MSMessage* m);
};
