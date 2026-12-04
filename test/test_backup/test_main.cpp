// Native tests: settings backup file writer and reader (src/net/MSBackupFmt.*).
#include <unity.h>
#include <string.h>
#include <stdio.h>
#include <string>
#include <map>
#include "MSBackupFmt.h"
#include "MSJson.h"

using namespace MSBackupFmt;

// a store in memory, keyed "ns.key"
struct MemStore : Store {
  std::map<std::string, Val> m;
  int puts = 0;
  static std::string id(const Key& k) { return std::string(k.ns) + "." + k.key; }
  bool get(const Key& k, Val& v) override { auto it = m.find(id(k)); if (it == m.end()) return false; v = it->second; return true; }
  bool put(const Key& k, const Val& v) override { m[id(k)] = v; puts++; return true; }
  void setNum(const char* ns, const char* key, int64_t n) { Val v; memset(&v, 0, sizeof(v)); v.num = n; m[std::string(ns) + "." + key] = v; }
  void setStr(const char* ns, const char* key, const char* s) { Val v; memset(&v, 0, sizeof(v)); strcpy(v.str, s); m[std::string(ns) + "." + key] = v; }
};

static Scratch SCR;
static char buf[16384];
void setUp() { setScratch(&SCR); }
void tearDown() {}

static void fill(MemStore& s) {
  s.setNum("msui", "scrto", 300000); s.setNum("msui", "theme", 1); s.setNum("msui", "fontl", 1);
  Val b; memset(&b, 0, sizeof(b)); b.blob[0] = 1; b.blob[1] = 2; b.blob[2] = 3; b.blob[3] = 0; b.blob_len = 4; s.m["msui.rmap"] = b;
  s.setNum("msdrive", "homela", -39123456); s.setNum("msdrive", "int", 45);
  s.setNum("msup", "smode", 2); s.setStr("msbrk", "s0", "letsmesh-us");
  s.setStr("msup", "ownname", "Andy's \"car\" radio\\");
  s.setStr("msmap", "region", "ohio-columbus");
  // secrets and things a backup must never carry (they are in NVS, but not in KEYS)
  s.setStr("msdrive", "key", "SECRET-DRIVE-KEY");
  s.setStr("msui", "lhash", "SECRETPIN");
  s.setStr("mswifi", "nets", "SECRETWIFI");
  s.setStr("msapp", "tok", "SECRETTOKEN");
}

static int settings_json(Store& s, uint32_t mask) {
  Out o; o.init(buf, sizeof(buf));
  o.put('{'); int n = writeSettings(o, s, mask); o.put('}');
  TEST_ASSERT_FALSE(o.full);
  return n;
}

void test_secrets_never_written() {
  MemStore s; fill(s);
  int n = settings_json(s, 0xF);
  TEST_ASSERT_EQUAL(10, n);
  TEST_ASSERT_NULL(strstr(buf, "SECRET"));
  TEST_ASSERT_NULL(strstr(buf, "lhash"));
  TEST_ASSERT_NULL(strstr(buf, "msdrive.key"));
  TEST_ASSERT_NOT_NULL(strstr(buf, "\"msui.scrto\":300000"));
  TEST_ASSERT_NOT_NULL(strstr(buf, "\"msui.rmap\":\"01020300\""));
  TEST_ASSERT_NOT_NULL(strstr(buf, "\"msdrive.homela\":-39123456"));
  TEST_ASSERT_NOT_NULL(strstr(buf, "\"msui.fontl\":true"));
  // no key list entry is for a namespace that holds secrets
  for (int i = 0; i < NKEYS; i++) {
    TEST_ASSERT_TRUE(strcmp(KEYS[i].ns, "mswifi") && strcmp(KEYS[i].ns, "msapp") && strcmp(KEYS[i].ns, "mstcp") && strcmp(KEYS[i].ns, "mscmd"));
    TEST_ASSERT_TRUE(strcmp(KEYS[i].key, "lhash") && strcmp(KEYS[i].key, "lset") && strcmp(KEYS[i].key, "key"));
  }
}

void test_round_trip_all_groups() {
  MemStore a; fill(a);
  settings_json(a, 0xF);
  const char* set = MSJson::get(buf, buf + strlen(buf), "settings");
  TEST_ASSERT_NOT_NULL(set);
  MemStore b; int skipped = -1;
  int n = readSettings(set, buf + strlen(buf), 0xF, b, &skipped);
  TEST_ASSERT_EQUAL(10, n); TEST_ASSERT_EQUAL(0, skipped);
  TEST_ASSERT_EQUAL(300000, b.m["msui.scrto"].num);
  TEST_ASSERT_EQUAL(-39123456, b.m["msdrive.homela"].num);
  TEST_ASSERT_EQUAL_STRING("Andy's \"car\" radio\\", b.m["msup.ownname"].str);
  TEST_ASSERT_EQUAL(4, b.m["msui.rmap"].blob_len); TEST_ASSERT_EQUAL(3, b.m["msui.rmap"].blob[2]);
  TEST_ASSERT_EQUAL(0, (int)b.m.count("msdrive.key"));
}

void test_only_ticked_groups_are_restored() {
  MemStore a; fill(a);
  settings_json(a, 0xF);
  const char* e = buf + strlen(buf);
  const char* set = MSJson::get(buf, e, "settings");
  MemStore b;
  int n = readSettings(set, e, 1u << G_DRIVE, b, nullptr);
  TEST_ASSERT_EQUAL(2, n);
  TEST_ASSERT_EQUAL(1, (int)b.m.count("msdrive.int"));
  TEST_ASSERT_EQUAL(0, (int)b.m.count("msui.scrto"));
  // and a group is only written from the file's matching section
  settings_json(a, 1u << G_DISPLAY);
  TEST_ASSERT_NULL(strstr(buf, "\"drive\""));
}

void test_crafted_file_cannot_write_secrets_or_bad_values() {
  const char* f = "{\"display\":{\"msui.lhash\":\"00\",\"msui.lset\":false,\"msui.scrto\":\"oops\",\"msui.tz\":300,"
                  "\"msui.theme\":2,\"msapp.tok\":\"x\",\"msdrive.int\":30},"
                  "\"sharing\":{\"msbrk.s0\":\"0123456789012345678901234567890123\",\"msup.smode\":1.5,\"msup.cap\":true},"
                  "\"bogus\":{\"a\":1}}";
  MemStore b; int skipped = 0;
  int n = readSettings(f, f + strlen(f), 0xF, b, &skipped);
  TEST_ASSERT_EQUAL(2, n);   // msui.theme and msup.cap
  TEST_ASSERT_EQUAL(8, skipped);   // lhash, lset, scrto (text), tz (>255), msapp.tok, msdrive.int (wrong group), s0 too long, smode 1.5
  TEST_ASSERT_EQUAL(2, b.m["msui.theme"].num);
  TEST_ASSERT_EQUAL(1, b.m["msup.cap"].num);
  TEST_ASSERT_EQUAL(0, (int)b.m.count("msui.lhash"));
}

void test_channel_round_trip() {
  Channel c; memset(&c, 0, sizeof(c)); c.idx = 3; strcpy(c.name, "#ohio \"mesh\"");
  for (int i = 0; i < 16; i++) c.key[i] = (uint8_t)(i * 17);
  Out o; o.init(buf, sizeof(buf)); o.put('['); writeChannel(o, c); writeChannel(o, c); o.put(']');
  const char* e = buf + strlen(buf);
  const char* x = MSJson::first(buf, e);
  Channel r;
  TEST_ASSERT_TRUE(readChannel(x, e, r));
  TEST_ASSERT_EQUAL(3, r.idx); TEST_ASSERT_EQUAL_STRING("#ohio \"mesh\"", r.name);
  TEST_ASSERT_EQUAL_MEMORY(c.key, r.key, 16);
  TEST_ASSERT_NOT_NULL(MSJson::next(x, e));   // the comma between items is there
  const char* bad = "{\"i\":1,\"name\":\"x\",\"key\":\"ABC\"}";
  TEST_ASSERT_FALSE(readChannel(bad, bad + strlen(bad), r));
}

void test_contact_round_trip() {
  Contact c; memset(&c, 0, sizeof(c));
  for (int i = 0; i < 32; i++) c.pub[i] = (uint8_t)(0xA0 + i);
  strcpy(c.name, "Hilltop RPT");
  c.type = 2; c.flags = 1; c.path_len = (1 << 6) | 3; for (int i = 0; i < 6; i++) c.path[i] = (uint8_t)(i + 1);   // 3 hops, 2-byte hashes
  c.lat = 39961234; c.lon = -82998765; c.advert_ts = 1764000000; c.lastmod = 1764000100;
  for (int i = 0; i < 140; i++) c.advert[i] = (uint8_t)i; c.advert_len = 140;
  Out o; o.init(buf, sizeof(buf)); writeContact(o, c);
  TEST_ASSERT_FALSE(o.full);
  Contact r;
  TEST_ASSERT_TRUE(readContact(buf, buf + strlen(buf), r));
  TEST_ASSERT_EQUAL_MEMORY(c.pub, r.pub, 32);
  TEST_ASSERT_EQUAL_STRING("Hilltop RPT", r.name);
  TEST_ASSERT_EQUAL(2, r.type); TEST_ASSERT_EQUAL(1, r.flags); TEST_ASSERT_EQUAL(c.path_len, r.path_len);
  TEST_ASSERT_EQUAL_MEMORY(c.path, r.path, 6);
  TEST_ASSERT_EQUAL(39961234, r.lat); TEST_ASSERT_EQUAL(-82998765, r.lon);
  TEST_ASSERT_EQUAL_UINT32(1764000000, r.advert_ts); TEST_ASSERT_EQUAL_UINT32(1764000100, r.lastmod);
  TEST_ASSERT_EQUAL(140, r.advert_len); TEST_ASSERT_EQUAL_MEMORY(c.advert, r.advert, 140);
  // no route: path_len 0xFF and an empty path
  c.path_len = 0xFF; c.advert_len = 0;
  o.init(buf, sizeof(buf)); writeContact(o, c);
  TEST_ASSERT_NOT_NULL(strstr(buf, "\"path\":\"\""));
  TEST_ASSERT_NULL(strstr(buf, "advert\":"));
  TEST_ASSERT_TRUE(readContact(buf, buf + strlen(buf), r));
  TEST_ASSERT_EQUAL(0xFF, r.path_len); TEST_ASSERT_EQUAL(0, r.advert_len);
  // a path that does not match its length is dropped (the contact floods) rather than restored wrong
  const char* f = "{\"key\":\"A0A1A2A3A4A5A6A7A8A9AAABACADAEAFB0B1B2B3B4B5B6B7B8B9BABBBCBDBEBF\",\"name\":\"n\",\"type\":1,\"path_len\":3,\"path\":\"0102\"}";
  TEST_ASSERT_TRUE(readContact(f, f + strlen(f), r));
  TEST_ASSERT_EQUAL(0xFF, r.path_len);
  const char* nokey = "{\"name\":\"n\",\"type\":1}";
  TEST_ASSERT_FALSE(readContact(nokey, nokey + strlen(nokey), r));
}

// pieces of a backup glued together the way the radio streams them make one valid JSON file
void test_streamed_file_is_valid_json() {
  MemStore s; fill(s);
  std::string file;
  Out o; o.init(buf, sizeof(buf));
  o.put('{'); o.kstr("format", FORMAT); o.knum("version", VERSION); writeSettings(o, s, 0xF);
  file += buf;
  file += ",\"channels\":[";
  Channel c; memset(&c, 0, sizeof(c)); strcpy(c.name, "Public");
  for (int piece = 0; piece < 3; piece++) {   // three pieces, two channels each; later pieces start with a comma
    o.init(buf, sizeof(buf));
    for (int k = 0; k < 2; k++) { if (piece || k) o.put(','); c.idx = piece * 2 + k; writeChannel(o, c); }
    file += buf;
  }
  file += "],\"contacts\":[]}";
  const char* b = file.c_str(); const char* e = b + file.size();
  TEST_ASSERT_EQUAL_PTR(e, MSJson::skip(b, e));
  const char* arr = MSJson::get(b, e, "channels");
  int n = 0; for (const char* x = MSJson::first(arr, e); x; x = MSJson::next(x, e)) n++;
  TEST_ASSERT_EQUAL(6, n);
  char f[32]; TEST_ASSERT_TRUE(MSJson::getStr(b, e, "format", f, sizeof(f))); TEST_ASSERT_EQUAL_STRING("meshsonar-backup", f);
}

void test_out_reports_full() {
  char small[16]; Out o; o.init(small, sizeof(small));
  o.kstr("name", "a long value that does not fit");
  TEST_ASSERT_TRUE(o.full);
  TEST_ASSERT_TRUE(strlen(small) < sizeof(small));
}

void test_unhex() {
  uint8_t b[4];
  TEST_ASSERT_EQUAL(2, unhex("aBff", 4, b, 4)); TEST_ASSERT_EQUAL_HEX8(0xAB, b[0]); TEST_ASSERT_EQUAL_HEX8(0xFF, b[1]);
  TEST_ASSERT_EQUAL(-1, unhex("abc", 3, b, 4));
  TEST_ASSERT_EQUAL(-1, unhex("zz", 2, b, 4));
  TEST_ASSERT_EQUAL(-1, unhex("0102030405", 10, b, 4));
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_secrets_never_written);
  RUN_TEST(test_round_trip_all_groups);
  RUN_TEST(test_only_ticked_groups_are_restored);
  RUN_TEST(test_crafted_file_cannot_write_secrets_or_bad_values);
  RUN_TEST(test_channel_round_trip);
  RUN_TEST(test_contact_round_trip);
  RUN_TEST(test_streamed_file_is_valid_json);
  RUN_TEST(test_out_reports_full);
  RUN_TEST(test_unhex);
  return UNITY_END();
}
