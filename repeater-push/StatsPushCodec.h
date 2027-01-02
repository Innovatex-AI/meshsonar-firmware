// Repeater stats push, wire format 1. Pure C++: no Arduino, no MeshCore, so it is tested on a computer.
//
// Carried in a MeshCore group datagram (PAYLOAD_TYPE_GRP_DATA) on the channel "#meshsonar-stats", data type 0xFF53.
// data = [ver<<4|kind][part<<4|parts][pubkey prefix 6][time u32][section]...[Ed25519 signature 64]
// section = [id][len][bytes]. A reader skips ids it does not know. All numbers little-endian.
// The signature covers data type (2 bytes LE) followed by everything before the signature.
#pragma once
#include <stdint.h>
#include <stddef.h>

namespace statspush {

static const uint16_t DATA_TYPE = 0xFF53;   // MeshCore's testing range FF00-FFFF
static const char CHANNEL_NAME[] = "#meshsonar-stats";
static const uint8_t VERSION = 1;
enum Kind : uint8_t { KIND_REPORT = 0, KIND_ALERT = 1 };

// MeshCore would carry 165, but a companion radio hands on only packets up to 173 bytes (MAX_FRAME_SIZE 176 less 3), so an observer built on
// one never uploads a longer one. 157 makes a full packet 165 bytes and leaves 8 for the path.
static const int MAX_DATA = 157;
static const int HEADER_LEN = 12;
static const int SIG_LEN = 64;
static const int MAX_BODY = MAX_DATA - HEADER_LEN - SIG_LEN;  // 81 bytes of sections per part
static const int MAX_PARTS = 3;

enum Section : uint8_t {
  SEC_BASIC = 1, SEC_LINK = 2, SEC_NEIGHBORS = 3, SEC_RADIO = 4, SEC_REGIONS = 5,
  SEC_SENSORS = 6, SEC_GPS = 7, SEC_MEMORY = 8, SEC_WIFI = 9, SEC_ALERT = 10
};
enum Alert : uint8_t { ALERT_BATTERY_LOW = 1, ALERT_NOISE_JUMP = 2, ALERT_RESTART = 3 };

// bit (id-1) of the owner's field mask
static inline uint16_t fieldBit(Section s) { return (uint16_t)(1u << (s - 1)); }

struct Basic {
  uint16_t batt_mv, batt_min_mv, batt_max_mv;  // 0 = no battery reading
  int8_t temp_c;                               // -128 = none
  uint16_t uptime_h;
  uint16_t restarts;
  uint8_t reset_reason;
  uint8_t fw_major, fw_minor, fw_patch, fw_build;
  int8_t noise_dbm;                            // 0 = none
  uint32_t tx_air_s, rx_air_s, recv, sent;     // running totals, sent as 24 bits
  uint16_t rx_errors;
  uint8_t queue;
  const char* board;                           // cut to 20 characters
};
struct Link {
  int8_t rssi, snr_x4;
  uint16_t sent_flood, sent_direct, recv_flood, recv_direct, direct_dups, flood_dups;
};
struct Neighbor { uint8_t prefix[4]; int8_t snr_x4; uint8_t age_10min; };
struct Radio {
  uint32_t freq_khz;
  uint16_t bw_100hz;
  uint8_t sf, cr;
  int8_t tx_dbm;
  uint8_t repeat, flood_max, flood_max_unscoped, flood_max_advert;
  uint8_t advert_min_half;   // MeshCore stores the local advert interval in 2-minute steps
  uint8_t flood_advert_h, path_hash_mode, airtime_x10;
};

// one part being filled
class Part {
 public:
  Part() : len_(0) {}
  void clear() { len_ = 0; }
  int size() const { return len_; }
  int room() const { return MAX_BODY - len_; }
  const uint8_t* body() const { return body_; }
  // false and nothing written when it does not fit
  bool add(Section id, const uint8_t* data, int n);
 private:
  uint8_t body_[MAX_BODY];
  int len_;
};

// A report is up to MAX_PARTS parts; a section goes in the first part with room, and never spans two.
class Report {
 public:
  Report() : parts_(0) {}
  int parts() const { return parts_; }
  const Part& part(int i) const { return p_[i]; }
  void clear();
  bool add(Section id, const uint8_t* data, int n);
  bool addBasic(const Basic& b);
  bool addLink(const Link& l);
  bool addRadio(const Radio& r);
  bool addRegions(const char* names);
  bool addGps(bool present, bool fix, uint8_t sats);
  bool addMemory(uint16_t heap_kb, uint16_t fs_free_kb);
  bool addWifi(int8_t rssi, bool connected);
  bool addAlert(Alert a, int16_t value);
  // neighbors, strongest first as given, starting at `offset`; fills the parts still free. Returns how many were written.
  int addNeighbors(const Neighbor* list, int count, int offset);
 private:
  Part p_[MAX_PARTS];
  int parts_;
};

// Writes header and body of part `i` (everything that is signed, without the data type). Returns the length.
int frame(uint8_t* out, Kind kind, const Report& r, int i, const uint8_t* pub_key, uint32_t time);

// out = data type LE + framed bytes: the message the repeater signs. Returns the length.
int signedMessage(uint8_t* out, const uint8_t* framed, int framed_len);

}  // namespace statspush
