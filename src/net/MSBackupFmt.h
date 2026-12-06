// MeshSonar settings backup: file format, the list of what may be saved, and the JSON writer / reader. Pure code (no
// Arduino, no NVS), so test/test_backup runs it on the host. MSBackup.cpp is the radio side (NVS, MeshCore, web routes).
// The idea of a selective JSON backup with groups to pick on restore comes from MeshMesh; this is our own code.
//
// File (one JSON object, written in pieces as it streams):
//   {"format":"meshsonar-backup","version":1,"fw":"0.4.0","board":"...","name":"My radio","key6":"A1B2C3D4E5F6",
//    "created":1764000000,
//    "info":{"paired_apps":1,"trusted_wifi_apps":2,"wifi_networks":["Home","Shop"]},
//    "settings":{"display":{"msui.scrto":120000,...},"drive":{...},"sharing":{...},"region":{...}},
//    "channels":[{"i":0,"name":"Public","key":"8B3387E9C5CDEA6AC9E5EDBAA115CD72"},...],
//    "contacts":[{"key":"<64 hex>","name":"..","type":2,"flags":0,"path_len":255,"path":"","lat":0,"lon":0,
//                 "advert_ts":0,"lastmod":0,"advert":"<MeshCore export: the signed advert, hex>"},...]}
//
// NEVER in a backup: the radio's private key, Wi-Fi passwords (networks are listed by name only), app tokens, the
// lock-screen PIN, the drive upload key. Only the keys in KEYS[] below are written, and a restore writes only those keys
// (anything else in an uploaded file is ignored), so a crafted file cannot set a token or a PIN.
#pragma once
#include <stdint.h>
#include <stddef.h>

namespace MSBackupFmt {

static const int VERSION = 1;
static const char* const FORMAT = "meshsonar-backup";

enum Group : uint8_t { G_DISPLAY, G_DRIVE, G_SHARING, G_REGION, G_COUNT };
const char* groupName(int g);        // JSON name: "display", "drive", "sharing", "region"
const char* groupTitle(int g);       // for people: "Screen, sounds and map"
int groupByName(const char* n, size_t len);

enum Type : uint8_t { T_BOOL, T_U8, T_U16, T_U32, T_I32, T_STR, T_BLOB };
struct Key {
  uint8_t group; const char* ns; const char* key; uint8_t type;
  uint16_t max;   // T_STR: longest text; T_BLOB: most bytes; numbers: 0
};
extern const Key KEYS[];
extern const int NKEYS;
const Key* findKey(const char* ns, const char* key);
const Key* findKeyJson(const char* nskey, size_t len);   // "msui.scrto"

struct Val {
  int64_t num;          // bool / numbers
  char str[72];         // T_STR (NUL-terminated)
  uint8_t blob[256]; uint16_t blob_len;   // T_BLOB
};

// where the values come from / go (the radio: NVS through Preferences; tests: a table)
struct Store {
  virtual bool get(const Key& k, Val& v) = 0;   // false = not set on this radio (left out of the file)
  virtual bool put(const Key& k, const Val& v) = 0;
  virtual ~Store() {}
};

// small JSON writer into a fixed buffer (full = it ran out of room; the caller makes the piece smaller)
struct Out {
  char* p; size_t cap; size_t n; bool full;
  void init(char* buf, size_t c) { p = buf; cap = c; n = 0; full = false; if (cap) p[0] = 0; }
  void put(char c) { if (n + 1 < cap) { p[n++] = c; p[n] = 0; } else full = true; }
  void raw(const char* s) { while (*s) put(*s++); }
  void str(const char* s);
  void hex(const uint8_t* b, size_t len);
  void sep() { if (n && p[n - 1] != '{' && p[n - 1] != '[' && p[n - 1] != ':' && p[n - 1] != ',') put(','); }   // a comma unless one is due anyway
  void key(const char* k) { sep(); str(k); put(':'); }
  void kstr(const char* k, const char* v) { key(k); str(v); }
  void knum(const char* k, int64_t v);
  void khex(const char* k, const uint8_t* b, size_t len) { key(k); put('"'); hex(b, len); put('"'); }
};

// Working memory for the writer and reader (about 750 bytes): the radio puts it in PSRAM, so nothing big sits in
// internal RAM or on a task stack. Set it once before the first call; every call runs on one task (the UI loop).
struct Scratch { Val v; char tmp[420]; };
void setScratch(Scratch* s);

// the "settings" object for the groups in mask (bit g = group g). Returns how many values were written.
int writeSettings(Out& o, Store& s, uint32_t mask);
// one value as JSON (number, true/false, "text" or "hex")
void writeVal(Out& o, const Key& k, const Val& v);

struct Channel { int idx; char name[32]; uint8_t key[16]; };
void writeChannel(Out& o, const Channel& c);

static const int PATH_MAX_BYTES = 64;
struct Contact {
  uint8_t pub[32]; char name[32]; uint8_t type, flags; uint8_t path_len; uint8_t path[PATH_MAX_BYTES];
  int32_t lat, lon; uint32_t advert_ts, lastmod;
  uint8_t advert[200]; uint8_t advert_len;   // MeshCore export (CMD_EXPORT_CONTACT): the last signed advert, may be empty
};
void writeContact(Out& o, const Contact& c);

// ---- reading (MSJson walks the text in place)
// settings object {"display":{...},...}: every known key of a group in mask is checked and written to the store.
// Unknown keys, wrong types and values out of range are skipped (counted in *skipped).
int readSettings(const char* obj, const char* end, uint32_t mask, Store& s, int* skipped);
bool readVal(const Key& k, const char* v, const char* end, Val& out);
bool readChannel(const char* obj, const char* end, Channel& c);
bool readContact(const char* obj, const char* end, Contact& c);
// hex text to bytes: returns the byte count, or -1 when it is not hex or longer than cap bytes
int unhex(const char* s, size_t len, uint8_t* out, size_t cap);

}  // namespace MSBackupFmt
