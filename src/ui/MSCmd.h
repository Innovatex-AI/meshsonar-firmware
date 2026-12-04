// Local companion client: the touch UI talks to MeshCore's companion code with the same command frames the phone app
// sends, through the listen-only interface in MSUplink (frames go in through checkRecvFrame, replies come back through
// writeFrame). So repeater login, status, telemetry, neighbours, path reset, contact and channel management, radio settings
// and stats all use MeshCore's own tested code, unchanged.
//
// Two kinds of command:
//  - plain commands (reset path, share, favourite, radio settings, stats...) are answered at once by this radio with
//    RESP_OK / RESP_ERR / a data frame. ackSeq()/ackCmd()/ackOk() report that answer.
//  - requests to another node (login, status, telemetry, neighbours, owner info) are answered over the mesh, seconds
//    later. MeshCore keeps only ONE such request pending (every new one calls clearPendingReqs), so they are queued here
//    and sent one at a time. Each kind has its own result slot (result(RQ_...)) with a state, a deadline and the reply.
//
// The tap sees every frame MeshCore writes, including the replies to the phone app's commands. A RESP_* frame is taken as
// ours only when it arrives right after MeshCore read one of our frames (the companion answers a command synchronously,
// inside the same handleCmdFrame call); pushes from the mesh are matched by key prefix or request tag.
#pragma once
#include <Arduino.h>
#include <helpers/ContactInfo.h>

namespace MSCmd {
  // replies, newest first matters only per kind
  enum Kind : uint8_t { RK_NONE, RK_SENT, RK_OK, RK_ERR, RK_LOGIN_OK, RK_LOGIN_FAIL, RK_STATUS, RK_TELEMETRY, RK_NEIGHBOURS, RK_STATS_RADIO, RK_STATS_PACKETS, RK_STATS_CORE, RK_OWNER, RK_REGIONS };

  // requests answered over the mesh: one result slot each
  enum Req : uint8_t { RQ_LOGIN, RQ_STATUS, RQ_TELEMETRY, RQ_NEIGHBOURS, RQ_OWNER, RQ_REGIONS, RQ_COUNT };
  // ST_SENDING: handed to MeshCore, waiting for RESP_SENT. ST_WAITING: on the air, waiting for the node's answer.
  // ST_REFUSED: the node answered no (login refused). ST_ERROR: this radio refused it (err). ST_TIMEOUT: no answer in time.
  enum State : uint8_t { ST_NONE, ST_QUEUED, ST_SENDING, ST_WAITING, ST_DONE, ST_REFUSED, ST_ERROR, ST_TIMEOUT };

  struct RepeaterStatus {
    uint16_t batt_mv, queue; int16_t noise_floor, last_rssi;
    uint32_t recv, sent, air_tx_s, up_s, sent_flood, sent_direct, recv_flood, recv_direct;
    uint16_t errors; int16_t last_snr4; uint16_t dup_direct, dup_flood; uint32_t air_rx_s, recv_errors;
    bool room; uint16_t n_posted, n_post_push;   // room server stats (52 bytes) end with these instead of RX airtime/errors
  };
  struct Neighbour { uint8_t prefix[4]; uint32_t heard_ago_s; int8_t snr4; };
  static const int MAX_NB = 64;
  struct Reply {
    Kind kind; uint8_t prefix[6]; uint32_t at_ms; uint32_t seq;
    // request bookkeeping (result slots)
    State state; uint32_t req_id; uint32_t sent_ms, deadline_ms, tag; bool tag_known;
    bool admin; uint8_t role; uint8_t fw_level; uint8_t err;
    uint32_t sent_timeout_ms; bool sent_flood;
    RepeaterStatus status;
    uint8_t lpp[160]; int lpp_len;
    Neighbour nb[MAX_NB]; int nb_count, nb_total; uint16_t nb_asked_offset;
    char owner[164];
    int16_t noise_floor; int8_t last_rssi, last_snr4; uint32_t air_tx_s, air_rx_s;
    uint32_t pk_recv, pk_sent, pk_sent_flood, pk_sent_direct, pk_recv_flood, pk_recv_direct, pk_recv_err;
    uint16_t core_batt_mv; uint32_t core_up_s; uint8_t core_queue;
  };

  // called by the tap interface
  void onFrame(const uint8_t* f, size_t len);
  size_t takeFrame(uint8_t* dest);
  void loop();   // UITask::loop: sends the next queued request, times out the one in flight

  // requests to another node (pub = full 32-byte key). Each returns a request id (0 = refused: queue full); the id is in
  // result(kind)->req_id while that slot belongs to it.
  uint32_t login(const uint8_t* pub, const char* password);
  uint32_t status(const uint8_t* pub);
  uint32_t telemetry(const uint8_t* pub);
  uint32_t neighbours(const uint8_t* pub, uint16_t offset = 0);   // offset > 0: next page, appended to the slot
  uint32_t ownerInfo(const uint8_t* pub);                         // REQ_TYPE_GET_OWNER_INFO (repeater firmware level >= 2)
  // CMD_SEND_ANON_REQ ANON_REQ_TYPE_REGIONS (MeshCore 1.19 repeaters): the public regions the repeater floods, answered
  // zero-hop. Raw answer (repeater clock 4 bytes, then "name,name,") in result(RQ_REGIONS)->lpp / lpp_len.
  uint32_t regions(const uint8_t* pub);
  const Reply* result(Req r);
  bool busy();                    // a request is queued or in flight
  bool pending(Req r, const uint8_t* prefix6);   // that kind is queued or in flight for that node
  int  secondsLeft(Req r);        // until the slot's deadline (0 when not waiting)

  // plain commands (answered by this radio at once)
  void resetPath(const uint8_t* pub);
  void removeContact(const uint8_t* pub);
  void shareContact(const uint8_t* pub);
  void setFavourite(const ContactInfo& c, bool fav);
  void setRoute(const ContactInfo& c, uint8_t path_len, const uint8_t* path);   // CMD_ADD_UPDATE_CONTACT, the contact's stored route
  void setChannel(int idx, const char* name, const uint8_t secret16[16]);
  bool putContact(const ContactInfo& c);   // CMD_ADD_UPDATE_CONTACT with every field as given (backup restore); false = queue full
  int  queueFree();                        // frames that fit in the queue to MeshCore now (restores pace themselves on it)
  void setRadio(float freq_mhz, float bw_khz, uint8_t sf, uint8_t cr, bool repeat);   // repeat: this radio also repeats (1.18, allowed bands only)
  void setAutoAdd(uint8_t config, uint8_t max_hops);   // CMD_SET_AUTOADD_CONFIG: AUTO_ADD_* bits
  // CMD_SET_DEFAULT_FLOOD_SCOPE: "#name" (MSScope::canonical; key = first 16 bytes of SHA-256 of "#name", as MeshCore's
  // repeaters work it out), "" = none. Returns false (nothing sent) for a name that is not a public scope name.
  bool setFloodScope(const char* name);
  void setTxPower(int8_t dbm);
  void setName(const char* name);
  void advert(bool flood);
  void stats(uint8_t type);   // 0 core, 1 radio, 2 packets
  void localCli(const char* cmd);       // this radio's own CLI (MeshCore 1.18 CMD_RUN_CLI_COMMAND); the reply is printed on Serial
  void clearLogins();                    // forget every saved repeater/room login (NVS too)
  void setBlePin(uint32_t pin);          // 0 = default, or 6 digits
  void setPathHashMode(uint8_t mode);    // outgoing path hash size: 0 = 1 byte, 1 = 2 bytes, 2 = 3 bytes (CMD_SET_PATH_HASH_MODE)
  // sharing and contact options (CMD_SET_OTHER_PARAMS): telemetry modes 0 deny, 1 contacts with permission, 2 everyone
  void setOther(uint8_t manual_add, uint8_t tm_base, uint8_t tm_loc, uint8_t tm_env, uint8_t loc_policy, uint8_t multi_acks);
  void reboot();
  // contact cards (chat extras)
  void exportContact(const uint8_t* pub);           // CMD_EXPORT_CONTACT: the contact's signed advert; pub = nullptr exports this radio
  void importContact(const uint8_t* advert, int len); // CMD_IMPORT_CONTACT: add a contact from a signed advert packet
  void addContactByKey(const uint8_t* pub, uint8_t type, const char* name);   // CMD_ADD_UPDATE_CONTACT, no path (flood)
  // newest export result: seq changes when a blob or an export error arrives; blob = nullptr / len 0 on error
  uint32_t exportSeq();
  const uint8_t* exportBlob(int* len);
  // answer to the newest plain command: seq changes with each answer; cmd = the command code it answers
  uint32_t ackSeq();
  uint8_t  ackCmd();
  bool     ackOk();
  uint8_t  ackErr();
  const char* errText(uint8_t err);   // "radio busy, try again" ...
  // frames refused because the queue to MeshCore was full (changes when one is dropped)
  uint32_t dropped();
  // command codes the UI waits on (ackCmd)
  enum : uint8_t { C_RESET_PATH = 13, C_REMOVE_CONTACT = 15, C_SHARE_CONTACT = 16, C_ADD_UPDATE_CONTACT = 9 };

  // newest status reply (kept apart from last(), so a later reply of another kind does not hide it)
  const Reply* lastStatus();
  const Reply& last();        // the newest reply of any kind (only frames this UI asked for)
  const Reply* lastRadio();   // newest radio stats, or null
  const Reply* lastPackets(); // newest packet counters, or null
  uint32_t seq();             // changes whenever a reply arrives or a request changes state

  // login sessions. A node forgets guests when it restarts and does not tell us, so a login is "stale" (unknown) after
  // a request to that node times out; loggedIn() is then false until a login succeeds again.
  bool loggedIn(const uint8_t* prefix6, bool* admin = nullptr);
  bool loginInfo(const uint8_t* prefix6, uint8_t* role, uint32_t* age_s, bool* stale, uint8_t* fw_level = nullptr);
  const char* roleName(uint8_t role);   // Guest / Read-only / Member / Admin
  const char* lastNote();     // short human text for the newest reply ("Logged in as admin", "Wrong password"...)
}
