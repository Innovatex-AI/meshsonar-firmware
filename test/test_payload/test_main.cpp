// Native tests: uplink topics and bodies (src/net/MSPayload.*) against the broker rules in meshsonar-infra
// stack/broker/README.md (B1 size, B3 subtopics / topic shape / JSON object with origin_id == key) and the ingest's fields.
#include <unity.h>
#include <string>
#include <cstring>
#include <cctype>
#include "MSPayload.h"
#include "MSToken.h"
#include "../support/json_lite.h"

static const char* KEY = "7A3F00112233445566778899AABBCCDDEEFF00112233445566778899AABBCCDD";
static const char* ALLOWED[] = { "packets", "status", "raw", "neighbors", "serial/responses" };

void setUp() {}
void tearDown() {}

// the broker's topic rule for a publisher: meshcore/<IATA>/<KEY>/<allowed subtopic>, no whitespace, KEY = the login key
static bool broker_accepts_topic(const char* t, const char* key) {
  for (const char* c = t; *c; c++) if (isspace((unsigned char)*c)) return false;
  if (strncmp(t, "meshcore/", 9) != 0) return false;
  const char* iata = t + 9;
  const char* s1 = strchr(iata, '/'); if (!s1 || s1 - iata != 3) return false;
  for (const char* c = iata; c < s1; c++) if (!isupper((unsigned char)*c)) return false;
  const char* k = s1 + 1;
  const char* s2 = strchr(k, '/'); if (!s2 || s2 - k != 64 || strncmp(k, key, 64) != 0) return false;
  const char* sub = s2 + 1;
  for (const char* a : ALLOWED) if (strcmp(sub, a) == 0) return true;
  return false;
}

static void check_body_common(const char* body, int n, const char* key) {
  TEST_ASSERT_EQUAL((int)strlen(body), n);
  TEST_ASSERT_TRUE(n < 12 * 1024);   // MQTT_MAX_PACKET_BYTES
  JsonLite j;
  TEST_ASSERT_TRUE_MESSAGE(j.parseObject(body, n), body);
  const JField* o = j.get("origin_id");
  TEST_ASSERT_NOT_NULL(o); TEST_ASSERT_EQUAL_CHAR('s', o->type);
  TEST_ASSERT_EQUAL_STRING(key, o->str.c_str());
  const JField* ts = j.get("timestamp"); TEST_ASSERT_NOT_NULL(ts);
  TEST_ASSERT_EQUAL(32, (int)ts->str.size());   // 2026-11-27T12:34:56.789000+00:00
}

void test_topics() {
  char t[100];
  TEST_ASSERT_GREATER_THAN(0, MSPayload::topic(t, sizeof(t), "CMH", KEY, "packets"));
  TEST_ASSERT_TRUE(broker_accepts_topic(t, KEY));
  TEST_ASSERT_GREATER_THAN(0, MSPayload::topic(t, sizeof(t), "CMH", KEY, "status"));
  TEST_ASSERT_TRUE(broker_accepts_topic(t, KEY));
  TEST_ASSERT_EQUAL_STRING("meshcore/CMH/7A3F00112233445566778899AABBCCDDEEFF00112233445566778899AABBCCDD/status", t);
  char small[20];
  TEST_ASSERT_EQUAL(-1, MSPayload::topic(small, sizeof(small), "CMH", KEY, "packets"));
  // the checker itself refuses what the broker refuses
  TEST_ASSERT_FALSE(broker_accepts_topic("meshcore/CMH/7A3F00112233445566778899AABBCCDDEEFF00112233445566778899AABBCCDD/internal", KEY));
  TEST_ASSERT_FALSE(broker_accepts_topic("meshcore/CM/7A3F00112233445566778899AABBCCDDEEFF00112233445566778899AABBCCDD/packets", KEY));
}

void test_packet_body() {
  uint8_t raw[184];
  for (int i = 0; i < 184; i++) raw[i] = (uint8_t)(i * 37 + 1);
  char ts[40]; MSPayload::isoTime(1795800000, 7, ts, sizeof(ts));
  TEST_ASSERT_EQUAL_STRING("2026-11-27T17:20:00.007000+00:00", ts);
  char name[70]; MSPayload::jsonName("Andy's \"V4\" \\ radio\x01", name, sizeof(name));
  TEST_ASSERT_EQUAL_STRING("Andy's \\\"V4\\\" \\\\ radio", name);
  static char body[1280];
  for (int backlog = 0; backlog < 2; backlog++) {
    int n = MSPayload::packetBody(body, sizeof(body), name, KEY, ts, -27, -112, raw, 184, backlog);   // the largest record
    TEST_ASSERT_GREATER_THAN(0, n);
    check_body_common(body, n, KEY);
    JsonLite j; j.parseObject(body, n);
    TEST_ASSERT_EQUAL_STRING("PACKET", j.get("type")->str.c_str());
    TEST_ASSERT_EQUAL_STRING("rx", j.get("direction")->str.c_str());
    TEST_ASSERT_EQUAL_STRING("Andy's \"V4\" \\ radio", j.get("origin")->str.c_str());
    TEST_ASSERT_EQUAL_CHAR('n', j.get("SNR")->type);
    TEST_ASSERT_EQUAL_STRING("-6.75", j.get("SNR")->raw.c_str());
    TEST_ASSERT_EQUAL_STRING("-112", j.get("RSSI")->raw.c_str());
    std::string hex = j.get("raw")->str;
    TEST_ASSERT_EQUAL(368, (int)hex.size());
    char want[3]; snprintf(want, 3, "%02X", raw[183]);
    TEST_ASSERT_EQUAL_STRING(want, hex.substr(366).c_str());
    const JField* b = j.get("backlog");
    if (backlog) { TEST_ASSERT_NOT_NULL(b); TEST_ASSERT_EQUAL_STRING("true", b->raw.c_str()); }
    else TEST_ASSERT_NULL(b);
  }
  char tiny[100];
  TEST_ASSERT_EQUAL(-1, MSPayload::packetBody(tiny, sizeof(tiny), name, KEY, ts, 0, 0, raw, 184, false));
}

void test_status_body() {
  char ts[40]; MSPayload::isoTime(0, 0, ts, sizeof(ts));
  TEST_ASSERT_EQUAL_STRING("1970-01-01T00:00:00.000000+00:00", ts);
  char name[70]; MSPayload::jsonName("A name that is long enough to fill the thirty-two", name, sizeof(name));
  MSPayload::Status s = { name, KEY, ts, "0.1.0", "Heltec V4-R8 + Expansion Kit V2 (MeshSonar)", 910.525f, 62.5f, 7, 5, 123456, 4012, 98765 };
  char body[600];
  int n = MSPayload::statusBody(body, sizeof(body), s);
  TEST_ASSERT_GREATER_THAN(0, n);
  check_body_common(body, n, KEY);
  JsonLite j; j.parseObject(body, n);
  TEST_ASSERT_EQUAL_STRING("online", j.get("status")->str.c_str());
  TEST_ASSERT_EQUAL_STRING("910.525,62.5,7,5", j.get("radio")->str.c_str());
  TEST_ASSERT_EQUAL_CHAR('o', j.get("stats")->type);
  TEST_ASSERT_NOT_NULL(strstr(j.get("stats")->raw.c_str(), "\"packets_received\":98765"));
  TEST_ASSERT_EQUAL_STRING("meshsonar-fw 0.1.0 (MeshCore companion-v1.19.0)", j.get("firmware_version")->str.c_str());
  char small[80];
  TEST_ASSERT_EQUAL(-1, MSPayload::statusBody(small, sizeof(small), s));
}

void test_status_meshsonar_extra() {
  char ts[40]; MSPayload::isoTime(0, 0, ts, sizeof(ts));
  char extra[200];
  int x = MSPayload::statusExtra(extra, sizeof(extra), "0.1.0", "v1.18.0", "heltec_v4_touch", true, false, true, true, 1);
  TEST_ASSERT_GREATER_THAN(0, x);
  TEST_ASSERT_EQUAL_STRING("{\"fw\":\"0.1.0\",\"core\":\"v1.18.0\",\"board\":\"heltec_v4_touch\",\"capture\":true,\"share\":false,"
                           "\"wardrive\":true,\"linked\":true,\"app_api\":1}", extra);
  MSPayload::Status s = { "Name", KEY, ts, "0.1.0", "Heltec V4 + Expansion Kit (MeshSonar)", 910.525f, 62.5f, 7, 5, 1, 4000, 2, extra };
  char body[800];
  int n = MSPayload::statusBody(body, sizeof(body), s);
  TEST_ASSERT_GREATER_THAN(0, n);
  TEST_ASSERT_EQUAL((int)strlen(body), n);
  check_body_common(body, n, KEY);
  JsonLite j; j.parseObject(body, n);
  TEST_ASSERT_EQUAL_CHAR('o', j.get("meshsonar")->type);
  TEST_ASSERT_EQUAL_STRING(extra, j.get("meshsonar")->raw.c_str());
  TEST_ASSERT_EQUAL_STRING("online", j.get("status")->str.c_str());
  TEST_ASSERT_EQUAL_CHAR('o', j.get("stats")->type);
  // too small for the extra object: refused, never cut
  char mid[400];
  int plain = MSPayload::statusBody(mid, sizeof(mid), MSPayload::Status{ "Name", KEY, ts, "0.1.0", "M", 910.525f, 62.5f, 7, 5, 1, 4000, 2, nullptr });
  TEST_ASSERT_GREATER_THAN(0, plain);
  char tight[300];
  TEST_ASSERT_EQUAL(-1, MSPayload::statusBody(tight, (size_t)plain + 20 < sizeof(tight) ? (size_t)plain + 20 : sizeof(tight), s));
}

// Observer fields: four packets whose hashes were computed by a Python reference and by the MeshSonar ingest's own
// decoder (meshsonar-infra stack/ingest/src/packet.ts decodeRaw + packetHash), all equal. The ingest rejects a packet
// whose hash or packet_type disagrees with its decode, so these must match exactly.
struct Vec { const char* name; const char* raw; const char* route; const char* type; const char* hash; int len; const char* path; };
static const Vec VECS[] = {
  { "flood2", "1542509F1BCE0102030405060708090A0B0C0D0E0F101112131415161718191A1B1C1D", "F", "5", "F26623A603724A63", 35, nullptr },
  { "direct1", "0A03AA0BC768656C6C6F20646972656374", "D", "2", "155709AEA4EEEFFB", 17, "aa,0b,c7" },
  { "trace", "25015E010203047472616365", "F", "9", "EAD94F565B4B5FA6", 12, nullptr },
  { "tdirect", "131122334441BEEF6164766572742D697368207061796C6F6164", "D", "4", "5E7286E970A0C7A5", 26, "beef" },
};
static int unhex(const char* h, uint8_t* out) { int n = 0; for (; h[0] && h[1]; h += 2) { unsigned v; sscanf(h, "%2x", &v); out[n++] = (uint8_t)v; } return n; }

void test_observer_fields() {
  char ts[40]; MSPayload::isoTime(1795800000, 7, ts, sizeof(ts));
  static char body[1280];
  for (const Vec& v : VECS) {
    uint8_t raw[200]; int n = unhex(v.raw, raw);
    TEST_ASSERT_EQUAL_MESSAGE(v.len, n, v.name);
    int k = MSPayload::packetBody(body, sizeof(body), "N", KEY, ts, 8, -90, raw, n, false);
    TEST_ASSERT_GREATER_THAN_MESSAGE(0, k, v.name);
    check_body_common(body, k, KEY);
    JsonLite j; TEST_ASSERT_TRUE(j.parseObject(body, k));
    TEST_ASSERT_EQUAL_STRING_MESSAGE(v.hash, j.get("hash")->str.c_str(), v.name);
    TEST_ASSERT_EQUAL_STRING_MESSAGE(v.type, j.get("packet_type")->str.c_str(), v.name);
    TEST_ASSERT_EQUAL_STRING_MESSAGE(v.route, j.get("route")->str.c_str(), v.name);
    char ls[8]; snprintf(ls, sizeof(ls), "%d", n);
    TEST_ASSERT_EQUAL_STRING_MESSAGE(ls, j.get("len")->str.c_str(), v.name);
    const JField* p = j.get("path");
    if (!v.path) TEST_ASSERT_NULL_MESSAGE(p, v.name);
    else {
      TEST_ASSERT_NOT_NULL_MESSAGE(p, v.name); TEST_ASSERT_EQUAL_CHAR('a', p->type);
      std::string want = "[";
      for (const char* c = v.path; *c; ) { const char* e = strchr(c, ','); std::string t = e ? std::string(c, e - c) : std::string(c); want += (want.size() > 1 ? ",\"" : "\"") + t + "\""; c = e ? e + 1 : c + strlen(c); }
      want += "]";
      TEST_ASSERT_EQUAL_STRING_MESSAGE(want.c_str(), p->raw.c_str(), v.name);
    }
  }
  // worst case: 184-byte direct packet with a 64-hop 1-byte path fits the uplink's 1280-byte buffer
  uint8_t big[184]; big[0] = (2 << 2) | 2; big[1] = 63; for (int i = 2; i < 184; i++) big[i] = (uint8_t)i;
  int k = MSPayload::packetBody(body, sizeof(body), "A long radio name here 123456", KEY, ts, -40, -120, big, 184, true);
  TEST_ASSERT_GREATER_THAN(0, k);
  TEST_ASSERT_LESS_THAN(1280, k);
  // a raw that does not decode still publishes, without the observer fields
  uint8_t bad[3] = { 0x15, 0xFF, 0x00 };
  k = MSPayload::packetBody(body, sizeof(body), "N", KEY, ts, 0, -90, bad, 3, false);
  TEST_ASSERT_GREATER_THAN(0, k);
  JsonLite j; TEST_ASSERT_TRUE(j.parseObject(body, k)); TEST_ASSERT_NULL(j.get("hash"));
}

// stats.temp_c (board temperature, 0.1 degC): present when set, absent when NaN, valid JSON with the extra object too
void test_status_temp_c() {
  char ts[40]; MSPayload::isoTime(0, 0, ts, sizeof(ts));
  MSPayload::Status s = { "Name", KEY, ts, "2.1.1", "Heltec V4 + Expansion Kit (MeshSonar)", 910.525f, 62.5f, 7, 5, 1, 4000, 2, "{\"fw\":\"2.1.1\"}" };
  char body[800];
  int n = MSPayload::statusBody(body, sizeof(body), s);
  TEST_ASSERT_NULL(strstr(body, "temp_c"));
  s.has_temp = true; s.temp_c = 41.26f;
  n = MSPayload::statusBody(body, sizeof(body), s);
  TEST_ASSERT_GREATER_THAN(0, n);
  TEST_ASSERT_EQUAL((int)strlen(body), n);
  check_body_common(body, n, KEY);
  JsonLite j; j.parseObject(body, n);
  TEST_ASSERT_EQUAL_CHAR('o', j.get("stats")->type);
  TEST_ASSERT_NOT_NULL(strstr(j.get("stats")->raw.c_str(), "\"packets_received\":2,\"temp_c\":41.3}"));
  TEST_ASSERT_EQUAL_CHAR('o', j.get("meshsonar")->type);
  s.temp_c = -5.04f;
  n = MSPayload::statusBody(body, sizeof(body), s);
  TEST_ASSERT_NOT_NULL(strstr(body, "\"temp_c\":-5.0}"));
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_topics);
  RUN_TEST(test_packet_body);
  RUN_TEST(test_observer_fields);
  RUN_TEST(test_status_meshsonar_extra);
  RUN_TEST(test_status_body);
  RUN_TEST(test_status_temp_c);
  return UNITY_END();
}
