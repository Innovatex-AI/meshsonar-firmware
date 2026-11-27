// Local companion client: the touch UI talks to MeshCore's companion code with the same command frames the phone app
// sends, through the listen-only interface in MSUplink (frames go in through checkRecvFrame, replies come back through
// writeFrame). So repeater login, status, telemetry, neighbours, path reset, contact and channel management, radio settings
// and stats all use MeshCore's own tested code, unchanged.
#pragma once
#include <Arduino.h>
#include <helpers/ContactInfo.h>

namespace MSCmd {
  // replies, newest first matters only per kind
  enum Kind : uint8_t { RK_NONE, RK_SENT, RK_OK, RK_ERR, RK_LOGIN_OK, RK_LOGIN_FAIL, RK_STATUS, RK_TELEMETRY, RK_NEIGHBOURS, RK_STATS_RADIO, RK_STATS_PACKETS, RK_STATS_CORE };

  struct RepeaterStatus {
    uint16_t batt_mv, queue; int16_t noise_floor, last_rssi;
    uint32_t recv, sent, air_tx_s, up_s, sent_flood, sent_direct, recv_flood, recv_direct;
    uint16_t errors; int16_t last_snr4; uint16_t dup_direct, dup_flood; uint32_t air_rx_s, recv_errors;
  };
  struct Neighbour { uint8_t prefix[4]; uint32_t heard_ago_s; int8_t snr4; };
  struct Reply {
    Kind kind; uint8_t prefix[6]; uint32_t at_ms; uint32_t seq;
    bool admin; uint8_t err;
    uint32_t sent_timeout_ms; bool sent_flood;
    RepeaterStatus status;
    uint8_t lpp[120]; int lpp_len;
    Neighbour nb[24]; int nb_count, nb_total;
    int16_t noise_floor; int8_t last_rssi, last_snr4; uint32_t air_tx_s, air_rx_s;
    uint32_t pk_recv, pk_sent, pk_sent_flood, pk_sent_direct, pk_recv_flood, pk_recv_direct, pk_recv_err;
    uint16_t core_batt_mv; uint32_t core_up_s; uint8_t core_queue;
  };

  // called by the tap interface
  void onFrame(const uint8_t* f, size_t len);
  size_t takeFrame(uint8_t* dest);

  // commands (pub = full 32-byte key)
  void login(const uint8_t* pub, const char* password);
  void status(const uint8_t* pub);
  void telemetry(const uint8_t* pub);
  void neighbours(const uint8_t* pub);
  void resetPath(const uint8_t* pub);
  void removeContact(const uint8_t* pub);
  void shareContact(const uint8_t* pub);
  void setFavourite(const ContactInfo& c, bool fav);
  void setChannel(int idx, const char* name, const uint8_t secret16[16]);
  void setRadio(float freq_mhz, float bw_khz, uint8_t sf, uint8_t cr);
  void setTxPower(int8_t dbm);
  void setName(const char* name);
  void advert(bool flood);
  void stats(uint8_t type);   // 0 core, 1 radio, 2 packets
  void localCli(const char* cmd);       // this radio's own CLI (MeshCore 1.18 CMD_RUN_CLI_COMMAND); reply goes to the terminal log
  int  cliLines();                       // terminal log, oldest first: "> command" lines and replies
  const char* cliLine(int i);
  void setBlePin(uint32_t pin);          // 0 = default, or 6 digits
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
  // newest status reply (kept apart from last(), so a later reply of another kind does not hide it)
  const Reply* lastStatus();

  const Reply& last();        // the newest reply of any kind
  const Reply* lastRadio();   // newest radio stats, or null
  const Reply* lastPackets(); // newest packet counters, or null
  uint32_t seq();             // changes whenever a reply arrives
  bool loggedIn(const uint8_t* prefix6, bool* admin = nullptr);
  const char* lastNote();     // short human text for the newest reply ("Logged in as admin", "Wrong password"...)
}
