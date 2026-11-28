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
  static char body[700];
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
  TEST_ASSERT_EQUAL_STRING("meshsonar-fw 0.1.0 (MeshCore companion-v1.18.0)", j.get("firmware_version")->str.c_str());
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

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_topics);
  RUN_TEST(test_packet_body);
  RUN_TEST(test_status_meshsonar_extra);
  RUN_TEST(test_status_body);
  return UNITY_END();
}
