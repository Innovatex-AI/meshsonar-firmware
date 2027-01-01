// Drive: a coverage drive run from the radio itself (start / stop, pings while moving, heard or not heard, trail).
// The engine lives in MSDrive.cpp; the Drive tab (MSUIDrive.cpp) and the Map trail layer read this interface only.
//
// Behaviour matches the MeshSonar phone app's wardrive engine (meshsonar lib/radio/wardrive_engine.dart): a ping is the
// channel text "MS:" + 10 random characters on the hashtag channel #wardriving; a repeat of it heard back with a
// non-empty path is an echo, the repeater is the first path hop. Drives are kept on SPIFFS (/drv/) and uploaded over
// Wi-Fi to MeshSonar (Drive Format v1.3, POST https://meshsonar.com/api/cmh/drive-upload). docs/FEATURES.md "Drive".
//
// Everything here is called from the UI task (UITask::loop), the same task as the mesh: no locking needed.
#pragma once
#include <stdint.h>

class UITask;
namespace MSDriveExport { struct Ping; struct DriveMeta; }

namespace MSDrive {

struct Point {             // one ping (or a position-only trail point when ping == 0)
  int32_t lat_e6, lon_e6;  // position when the ping went out
  uint32_t ts;             // UTC seconds
  uint8_t ping;            // 1 = a ping was sent here, 0 = trail point only
  uint8_t heard;           // 0 not heard, 1 heard (repeated back by at least one repeater), 2 pending (waiting)
  uint8_t repeaters;       // how many distinct repeaters were heard repeating it
  int8_t best_snr4;        // best SNR x4 of what came back (only when heard)
  uint8_t brk;             // 1: a pause (or the start) lies between the point before and this one: no distance driven
#ifdef MS_TDECK_UI
  uint8_t mark;            // 1..255: a mark the driver dropped here (ping == 0)
#endif
};

enum State { IDLE = 0, RUNNING = 1, PAUSED = 2 };   // PAUSED: a phone app connected mid-drive (no pings until it leaves)

State state();
bool ending();   // stop was asked for while a ping still listens: the drive ends with it
uint32_t startedAt();      // UTC seconds of the current or last drive, 0 = none
int pointCount();          // points of the current or last drive, oldest first
bool point(int i, Point& out);
uint32_t version();        // changes whenever points change (for redraws)

// ---- hooks (UITask)
void begin(UITask* t);
void loop(uint32_t now_ms);
void console(const char* arg);   // serial console "drive ..." (MSConsole)

// ---- control
bool start(const char* label = nullptr);   // false: refused, statusText() says why (phone app connected, no slot, ...)
void stop();                               // a ping on the air finishes its listen window first
bool paused();                             // paused by the user (0.4): no pings, distance or trail; time left out of the duration
bool setPaused(bool on);                   // false when not driving
#ifdef MS_TDECK_UI
int mark();                                // drops a mark where the radio is now: its number, 0 = no fresh GPS fix or not driving
int markCount();
#endif
bool pingNow();                            // manual ping while driving; false: skipped or not possible (statusText says why)

// ---- settings (NVS "msdrive"), clamped to the ranges below; changes apply at once, also mid-drive
struct Settings {
  uint16_t interval_s;       // 10..120, default 30: time between pings
  uint16_t min_distance_m;   // 15..500, default 15: distance moved between pings
  uint8_t listen_s;          // 4..20, default 10: listen window after a ping (extended while repeats keep arriving)
  bool upload_live;          // default on: upload during the drive (over Wi-Fi only)
  uint8_t upload_every_min;  // 1..60, default 5
  bool two_way;              // default on: after each ping's listen window, a zero-hop discover records the best
                             // repeater's SNR both ways (Drive Format "neighbor"), when 4 s are left before the next ping
  uint16_t home_radius_m;    // 0 = off; no pings within this distance of the home point, and none uploaded from there
  int32_t home_lat_e6, home_lon_e6;
  bool smart;                // default on (2.2.0, as the app): Smart pinging, MeshMapper's Hybrid mode. Where MeshSonar's
                             // coverage overlay (MSMapNet) shows the spot as covered, or this drive already had two pings
                             // heard by 2+ repeaters within 250 m, an automatic ping is a zero-hop discover instead of a
                             // #wardriving flood: only repeaters in direct range answer and nothing is re-sent across the
                             // mesh. No answer = a gap after all, so the flood goes out at once. At most one discover per
                             // 30 s (repeaters answer 4 per 2 minutes). Manual pings always flood.
};
Settings settings();
void setSettings(const Settings& s);
  bool setHomeHere(uint16_t radius_m);   // home zone centred on the GPS position now; 0 = off; false without a fix

// ---- live status
struct Live {
  const char* text;          // "Waiting for GPS (12 s)", "Move 12 m more", "Listening 6 s", "Heard by 3", "Next ping in 8 s"...
  bool listening;            // a ping is on the air / its listen window is open
  int heard_so_far;          // repeaters heard for the ping being listened to
  int next_in_s;             // seconds to the next due ping (-1 = unknown / not driving)
  int metres_to_go;          // metres still to move before the next ping (0 = met, -1 = unknown)
  bool gps_fix;
  bool in_home;              // the radio is inside the home zone (no pings here)
  bool fix_old;              // there is a position, but no fresh GPS fix in the last 5 s (pings wait)
  // two-way check of the last ping: 0 = none yet / off, 1 = a repeater answered, 2 = asked, nobody answered
  uint8_t tw_state;
  char tw_hex[17];           // key prefix of the repeater that answered (8 bytes as hex)
  int8_t tw_in4, tw_out4;    // our SNR of it / its SNR of us (x4)
  uint32_t tw_age_s;         // seconds since that check
};
const char* statusText();
void live(Live& out);
void totals(uint32_t& pings, uint32_t& heard);   // running counts only (cheap: for the status bar)

// ---- current (or last) drive
struct Stats {
  uint32_t pings, heard;     // tx pings sent / heard by at least one repeater
  uint8_t heard_pct;         // 0..100
  uint32_t distance_m, duration_s;
  bool has_snr;              // best / median valid (at least one echo)
  int8_t best_snr4, median_snr4;   // over every echo heard (SNR x4)
  int repeaters;             // distinct repeaters heard
  uint32_t skipped;          // floods saved in covered spots (2.2.0 Smart pinging discovers; 2.1 skips)
  uint32_t tw_asked, tw_answered;   // two-way checks run / answered by a repeater
  bool tw_asked_known;       // false for a drive read back from storage (the file keeps the answers only)
};
struct Repeater {
  char hex[7];               // first path hop: 1-3 bytes as lower-case hex
  uint16_t count;            // pings it repeated
  int8_t best_snr4;
  int8_t worst_snr4;         // 0.4: the weakest of its repeats
  int8_t avg_snr4;           // 0.4: mean of its repeats
  uint8_t id;                // 0.4: stable slot (echoAt().rep), unlike i, which follows the ping count order
};
void stats(Stats& out);
int repeaterCount();                     // most pings first
bool repeaterAt(int i, Repeater& out);
bool repeaterById(int id, Repeater& out);
// 0.4: every echo of the drive (capped at 8000), oldest first: which ping point it answered and which repeater (id)
struct EchoEntry { int point; uint8_t rep; int8_t snr4; };   // point -1 = the point list was full
int echoCount();
bool echoAt(int i, EchoEntry& out);
// 0.4: every answered two-way check of the drive (capped at 1024): our SNR of the repeater (in) and its SNR of us (out)
struct TwoWay { int8_t in4, out4; };
int twoWayCount();
bool twoWayAt(int i, TwoWay& out);
// the ping on the air or the last one sent this session: its echoes so far (-1 = none sent yet); read-only
struct LastEcho { char hex[7]; int8_t snr4; };
int lastPing(LastEcho* out, int max, bool* listening_now = nullptr);
uint8_t radioSf();                       // spreading factor of the radio now (0 = unknown), for "weak" SNR
uint32_t driveId();                      // id of the current or last drive (0 = none)

// ---- upload
enum KeyState { KEY_NONE = 0, KEY_REQUESTING, KEY_OK, KEY_BAD };   // BAD: the server refused it (401 / 403)
struct UploadStatus {
  uint32_t pending, synced;  // tx pings waiting / confirmed (HTTP 200), all drives
  const char* last;          // last result in plain words ("Uploaded 42 pings", "Waiting for Wi-Fi", ...)
  KeyState key;
  const char* key_prefix;    // first 6 characters of the driver key ("" when none)
  bool busy;                 // an upload or key request is running
};
void uploadStatus(UploadStatus& out);
void uploadNow();                        // as soon as Wi-Fi allows, every drive with something to send (also the running one)
void newKey();                           // forget the driver key and ask MeshSonar for a new one (next time Wi-Fi is up)

// ---- past drives (newest first, the current one included)
struct DriveInfo {
  uint32_t id;               // file /drv/<id as 8 hex>.bin
  uint32_t start, end;       // UTC seconds (end 0 = running)
  uint32_t pings;
  uint8_t heard_pct;
  bool synced;               // every ping and the end time are on MeshSonar
  bool running;
  char label[24];
  uint32_t skipped;          // floods saved in covered spots (2.2.0 Smart pinging discovers; 2.1 skips)
  uint32_t dist_m;           // distance driven (index)
  uint32_t waiting;          // pings not yet confirmed by MeshSonar
};
int driveCount();
bool driveAt(int i, DriveInfo& out);

// ---- export (MSWeb's /drives page: CSV, GPX, KML). These run in the web task: they read a copy of the drive list and
// the home zone that loop() refreshes every second (under a lock), and the drive file on SPIFFS; never the working set.
struct ExportDrive { uint32_t id, start, end, pings; uint8_t heard_pct; bool running; char label[24]; uint32_t bytes; };
int exportList(ExportDrive* out, int max);   // newest first
// opens a drive for reading (nullptr = no such drive / no memory); the cursor lives in PSRAM
void* exportOpen(uint32_t id, MSDriveExport::DriveMeta* meta);
bool exportNext(void* cur, MSDriveExport::Ping& out);   // the next ping outside the home zone; false = end of file
uint32_t exportSkippedHome(void* cur);                  // pings left out so far because they were in the home zone
void exportClose(void* cur);

}  // namespace MSDrive
