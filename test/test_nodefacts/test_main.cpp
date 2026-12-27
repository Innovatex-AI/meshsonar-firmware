// Native tests: what MeshSonar knows about a repeater (src/net/MSNodeFacts.cpp)
#include <unity.h>
#include <string.h>
#include <string>
#include "MSNodeFacts.h"
using namespace MSNodeFacts;
void setUp() {}
void tearDown() {}
static const uint32_t NOW = 1798329600;   // 2026-12-27T00:00:00Z
static bool P(const std::string& facts, Facts& f) {
  std::string b = "{\"data\":{\"key\":\"4aab\",\"verdict\":\"healthy\",\"headline\":\"Heard\",\"findings\":[{\"code\":\"a\",\"batteryMv\":1,\"fix\":null}],\"facts\":" + facts + "},\"meta\":{}}";
  return parse(b.data(), b.data() + b.size(), f);
}
static std::string T(const std::string& facts) {
  Facts f; char t[280];
  if (!P(facts, f)) return "none";
  text(t, sizeof(t), f, NOW); return t;
}

void test_time() {
  TEST_ASSERT_EQUAL_UINT32(NOW, isoUtc("2026-12-27T00:00:00.000Z"));
  TEST_ASSERT_EQUAL_UINT32(1709210096, isoUtc("2024-02-29T12:34:56Z"));
  TEST_ASSERT_EQUAL_UINT32(0, isoUtc("soon"));
  char a[24];
  ago(a, sizeof(a), NOW, NOW + 90); TEST_ASSERT_EQUAL_STRING("just now", a);   // the radio's clock is behind
  ago(a, sizeof(a), NOW, NOW - 59); TEST_ASSERT_EQUAL_STRING("just now", a);
  ago(a, sizeof(a), NOW, NOW - 240); TEST_ASSERT_EQUAL_STRING("4 min ago", a);
  ago(a, sizeof(a), NOW, NOW - 47 * 3600); TEST_ASSERT_EQUAL_STRING("47 h ago", a);
  ago(a, sizeof(a), NOW, NOW - 4 * 86400); TEST_ASSERT_EQUAL_STRING("4 days ago", a);
}
void test_all_facts() {
  TEST_ASSERT_EQUAL_STRING("Last heard 4 min ago by OH.FRA.EASTON\nPassed on 400 packets in 24 hours\nPassed on 5,764 packets in 7 days\nNeighbors: 18\n"
                           "Share of region traffic: 5.7%, 10th of 100\nBattery 3.90 V, 23 h ago",
    T("{\"lastHeardAt\":\"2026-12-26T23:56:00.000Z\",\"lastHeardBy\":\"OH.FRA.EASTON\",\"relayed24h\":400,\"relayed7d\":5764,\"neighbours\":18,"
      "\"strongestNeighbour\":{\"name\":\"X\",\"snrDb\":5.5},\"days\":[[\"2026-12-20\",1,2,3]],\"regionShare24h\":0.0572,\"regionRank\":10,\"regionRankOf\":100,"
      "\"batteryMv\":3897,\"batteryAt\":\"2026-12-26T00:59:00.000Z\"}").c_str());
}
void test_missing_values_have_no_line() {   // the answer before the server sends the share, and one with nothing known
  TEST_ASSERT_EQUAL_STRING("Last heard 4 days ago\nPassed on 1 packet in 24 hours\nPassed on 55 packets in 7 days\nBattery: no reading",
    T("{\"lastHeardAt\":\"2026-12-22T20:51:00.000Z\",\"relayed24h\":1,\"relayed7d\":55,\"neighbours\":null,\"batteryMv\":null,\"batteryAt\":null}").c_str());
  TEST_ASSERT_EQUAL_STRING("Not heard yet\nBattery: no reading", T("{}").c_str());
  TEST_ASSERT_EQUAL_STRING("Not heard yet\nPassed on 0 packets in 24 hours\nNeighbors: none seen in 7 days\nShare of region traffic: 0%\nBattery: no reading",
    T("{\"lastHeardAt\":null,\"relayed24h\":0,\"relayed7d\":null,\"neighbours\":0,\"regionShare24h\":0}").c_str());
}
void test_neighbors_not_seen_lately_are_left_out() {   // the same number as the website and the app
  TEST_ASSERT_TRUE(T("{\"neighbours\":18,\"neighboursNotSeen2d\":2}").find("Neighbors: 16\n") != std::string::npos);
  TEST_ASSERT_TRUE(T("{\"neighbours\":18,\"neighboursNotSeen2d\":null}").find("Neighbors: 18\n") != std::string::npos);
  TEST_ASSERT_TRUE(T("{\"neighbours\":3,\"neighboursNotSeen2d\":3}").find("Neighbors: none seen in 2 days\n") != std::string::npos);
  TEST_ASSERT_TRUE(T("{\"neighbours\":null,\"neighboursNotSeen2d\":3}").find("Neighbors") == std::string::npos);
}
void test_share() {
  TEST_ASSERT_TRUE(T("{\"regionShare24h\":0.0002,\"regionRank\":3,\"regionRankOf\":113}").find("under 0.1%, 3rd of 113") != std::string::npos);
  TEST_ASSERT_TRUE(T("{\"regionShare24h\":0.34,\"regionRank\":112,\"regionRankOf\":113}").find("traffic: 34%, 112th of 113") != std::string::npos);
  TEST_ASSERT_TRUE(T("{\"regionShare24h\":0.0996,\"regionRank\":1,\"regionRankOf\":1}").find("traffic: 10%, 1st of 1") != std::string::npos);
  TEST_ASSERT_TRUE(T("{\"regionShare24h\":0.05,\"regionRank\":null,\"regionRankOf\":100}").find("traffic: 5.0%\n") != std::string::npos);
}
void test_bad_answers() {
  Facts f; const char* bad[] = { "", "{", "[]", "{\"data\":null}", "{\"data\":{\"facts\":null}}", "{\"data\":{\"facts\":[1]}}" };
  for (const char* b : bad) TEST_ASSERT_FALSE(parse(b, b + strlen(b), f));
}
void test_longest_text_fits() {
  std::string t = T("{\"lastHeardAt\":\"2020-01-01T00:00:00Z\",\"lastHeardBy\":\"01234567890123456789012345678901\",\"relayed24h\":2000000000,\"relayed7d\":2000000000,"
                    "\"neighbours\":2000000000,\"regionShare24h\":1,\"regionRank\":1999999999,\"regionRankOf\":2000000000,\"batteryMv\":65535,\"batteryAt\":\"2020-01-01T00:00:00Z\"}");
  TEST_ASSERT_LESS_THAN(260, t.size()); TEST_ASSERT_EQUAL_STRING("days ago", t.substr(t.size() - 8).c_str());
}
int main() {
  UNITY_BEGIN();
  RUN_TEST(test_time); RUN_TEST(test_all_facts); RUN_TEST(test_missing_values_have_no_line); RUN_TEST(test_neighbors_not_seen_lately_are_left_out); RUN_TEST(test_share); RUN_TEST(test_bad_answers); RUN_TEST(test_longest_text_fits);
  return UNITY_END();
}
