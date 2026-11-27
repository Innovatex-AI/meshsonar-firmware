#pragma once
#include <Arduino.h>
#define ADV_TYPE_CHAT 1
#define ADV_TYPE_REPEATER 2
#define ADV_TYPE_ROOM 3
#define ADV_TYPE_SENSOR 4
#define OUT_PATH_UNKNOWN 0xFF
struct NodePrefs { char node_name[32] = "Test"; float freq = 910.525f, bw = 62.5f; int sf = 7, cr = 5, tx_power_dbm = 10; float airtime_factor = 1; bool gps_enabled = false; };
struct LocationProvider { bool isValid() { return false; } long getLatitude() { return 0; } long getLongitude() { return 0; } long getAltitude() { return 0; } long satellitesCount() { return 0; } };
struct Sensors { LocationProvider* getLocationProvider() { return 0; } };
struct Board { int getBattMilliVolts() { return 3900; } };
struct UITaskS { NodePrefs p; Board b; NodePrefs* prefs() { return &p; } Sensors* sensors() { return 0; } Board* board() { return &b; } };
struct Ident { uint8_t pub_key[32]; };
struct ContactInfo { Ident id; char name[32]; uint8_t type, flags, out_path_len; uint32_t lastmod; int32_t gps_lat, gps_lon; bool isFav() const { return false; } };
struct MeshS { Ident self_id; int getNumContacts() { return 50; } bool getContactByIdx(int i, ContactInfo& c) { memset(&c, 0, sizeof c); snprintf(c.name, 32, "Node%d", i); c.type = 1 + i % 3; c.lastmod = 1764000000 + i * 37 % 1000; c.out_path_len = i % 4; return true; } };
static MeshS the_mesh;
struct RtcS { uint32_t getCurrentTime() { return (uint32_t)time(0); } };
static RtcS rtc_clock;
namespace MSUI { static UITaskS TT; static UITaskS* T = &TT; static void hex6(const uint8_t* k, char* o) { for (int i = 0; i < 6; i++) snprintf(o + 2 * i, 3, "%02X", k[i]); }
  static bool my_position(double& a, double& b) { a = 40.1; b = -83; return true; } static void fmt_clock(char* o, size_t n, uint32_t t) { snprintf(o, n, "%02u:%02u", (t / 3600) % 24, (t / 60) % 60); } }
