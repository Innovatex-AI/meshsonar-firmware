// MeshSonar uplink and on-device log ("offline analyzer").
//
// Capture: a listen-only interface added to MeshCore's MultiSerialInterface receives the companion code's
// LOG_RX_DATA frames (every packet heard: raw bytes, SNR, RSSI). It reports "connected" only while capture is on,
// and MeshCore only sends push frames on that flag, so with capture off the radio behaves exactly like stock.
//
// Log: every heard packet is appended to /mslog.bin on the radio's flash with time and GPS position (wardrive),
// so the data is kept with no network. Upload: over Wi-Fi, records less than 1 hour old go live to MeshSonar's
// broker (MQTT over WSS, Ed25519 token signed with the radio's own key). Older records wait for a backlog route.
#pragma once
#include <Arduino.h>
#include "MSHandRec.h"

class MultiSerialInterface;

namespace MSUplink {
  struct Stats {
    uint32_t heard_total, heard_hour, sent_total, sent_hour, dropped, logged, log_bytes, pending_old;
    uint32_t gps_points;
    uint32_t lost;               // records lost with a count: RAM buffer full, or the journal reused a sector before upload
    uint32_t expired;            // pending records older than the server takes (7 days less 10 min), dropped
    uint32_t resent;             // records heard with no position that no GPS fix placed in time (held, they expire)
    int8_t best_snr4;
    bool mqtt_connected;
  };

  struct RfPkt { uint32_t ts, ms; int8_t snr4, rssi; uint8_t len; uint8_t raw[184]; };   // whole packet (Packets popup decodes it)
  int  recentPackets(RfPkt* out, int max);   // newest first (needs "Log what this radio hears" on)
  uint32_t packetsSeen();
  // the newest packet in the ring (true when there is one): its own SNR and RSSI, unlike the companion's radio stats,
  // whose "last" pair can come from different reads (seen: -125 dBm with SNR +26 on the V4-R8)
  bool lastHeard(int8_t& rssi, int8_t& snr4, uint32_t& age_ms);
  void setTapDebug(bool on);
  void setRawHook(void (*hook)(const uint8_t* raw, size_t len, int8_t snr4));   // every packet heard (raw bytes), for the UI
  // more listeners (up to 6): Nodes (heard types), Packets, map pulses, the drive engine, Drive's "Coverage now"
  bool addRawListener(void (*hook)(const uint8_t* raw, size_t len, int8_t snr4));
  int8_t lastRawRssi();         // RSSI (dBm) of the packet the raw hooks are being called with
  // Raw packets reach the hooks only while the capture tap reports "connected" (capture on). A drive needs them even
  // with "Log what this radio hears" off: forced on, the tap is connected but nothing is logged or shared. Each user
  // forces it under its own bit (who: 0 the drive engine, 1 Drive's "Coverage now"); the tap stays forced while any is set.
  void setTapForced(bool on, uint8_t who = 0);
  bool tapOn();
  uint32_t handoffDropOrphans();   // after a full log pass found none of the listed records
  // Other network jobs (update check and download, map tiles, drive upload, region stats) each need a task stack of
  // ~6-8 KB in one piece of internal RAM. With Bluetooth, Wi-Fi and the live connection up, the V4 (2 MB PSRAM) has
  // ~12 KB left in small pieces (2026-11-29). makeRoom: true when the largest internal block is at least need; if it
  // is not, the live connection steps aside (its task and socket are freed) until the job ends. Packets wait in the
  // backlog meanwhile, nothing is lost. jobStart before creating the job's task, jobEnd when it finishes.
  bool makeRoom(size_t need);
  bool roomComing();   // a session handed back by makeRoom is still closing: ask makeRoom again shortly
  void jobStart();
  void jobEnd();                 // raw packets are reaching the hooks (capture on, or forced)

  void begin(MultiSerialInterface* mux);
  void loop();

  bool captureOn();             // logging what the radio hears
  void setCapture(bool on);
  // share mode (Settings > MeshSonar, NVS): Hand off (default: log; upload through the phone over BLE and in Wi-Fi batches),
  // Live (persistent MQTT on Wi-Fi), Off. shareOn() = mode is not Off. setShare(true) picks Hand off when it was Off.
  enum : uint8_t { SHARE_OFF = 0, SHARE_HANDOFF = 1, SHARE_LIVE = 2 };
  uint8_t shareMode();
  void setShareMode(uint8_t m);
  const char* shareModeName(uint8_t m);
  bool connecting();            // the MQTT client exists but is not connected yet (other TLS jobs wait for it)
  bool shareOn();               // sharing (any mode but Off)
  bool mqttConnected();         // uplink session up (cheap, any task)
  void setShare(bool on);
  bool wardriveOn();            // also log a GPS point every 15 s while moving
  void setWardrive(bool on);
  const char* iata();
  void setIata(const char* code);          // app API: file packets under this code (overrides the region pick)
  // MSNetStats: the MeshSonar region picked by position or by hand (trusted), with its box. Until one is known (or set),
  // nothing is uploaded; packets logged outside the box are held.
  void setRegion(const char* code, const float bbox[4], bool trusted, bool manual);
  bool regionKnown();

  const char* stateText();
  int statusJson(char* out, size_t n);        // the status message as published (console "upstatus")
  void setLiveWindow(uint32_t seconds);   // test: shorter live window to exercise the backlog path
  uint32_t backlogSent();
  void setBacklogMax(uint32_t seconds);   // oldest backlog the MeshSonar server accepts (default 7 days less 10 min)
  uint32_t backlogMax();
  void getStats(Stats& s);
  // packets per hour for the last 24 hours, oldest first (from the log)
  void hourly(uint16_t out[24]);

  // MeshSonar account link (ID step 5): the login token names an owner radio; MeshSonar shows the person who proved that
  // radio an offer on My observers. Saved in NVS ("msup": owner, ownname). Changing it logs in again with a new token.
  const char* selfKey();                      // this radio's key, 64 upper-case hex
  const char* ownerKey();                     // "" when not linked
  const char* ownerName();
  bool linked();
  int  setOwner(const char* key_hex, const char* name);   // 0 ok, -1 not 64 hex, -2 this radio's own key
  void clearOwner();
  int  tokenText(char* out, size_t n);        // the token claims (JSON) the next login sends
  int  uniqueLastHops(int window_s);

  // BLE hand-off (MSHandoff, docs/handoff-protocol.md): read pending (shared, unsent) records from the flash log by seq,
  // and clear the ranges the phone uploaded. Arduino loop task only (same as loop()).
  typedef MSHandRec::Rec HandRec;
  // v3 apps read the region from each record, so they get the records of every region; v1/v2 apps only those of the
  // current one. Set by each BK_INFO, cleared on disconnect.
  void setHandoffAllRegions(bool on);
  uint32_t pendingCount();                 // records waiting for MeshSonar (any region)
  uint32_t phonePending();                 // of those, the ones the connected app can take (setHandoffAllRegions)
  // while a MeshSonar app on BLE has done BK_INFO in Hand off mode it publishes live packets itself: records heard then are
  // logged with shared = 0 (not backlog). Cleared on disconnect.
  void setPhoneLive(bool on);
  bool phoneLive();
  // Hand off v2: a record heard in Hand off mode with a seq above `seq`, from a 16-record RAM ring (it is also in the
  // backlog until acked). newestSeq: the last seq given out.
  bool liveAfter(uint32_t seq, HandRec& out);
  uint32_t newestSeq();
  uint32_t pendingFirst();                 // 0 when none
  uint32_t pendingLast();
  uint32_t pendingAfter(uint32_t seq);     // pending with a seq above this
  void flushNow();                         // write buffered records to the log now
  void handoffBegin(uint32_t from_seq);
  int  handoffNext(HandRec& r, int budget);   // 1: r filled; 0: budget used, call again; -1: no more
  uint32_t handoffAck(uint32_t first_seq, uint32_t last_seq);   // inclusive; returns how many were cleared   // distinct last-hop repeaters (1-byte hash) heard in the window

}
