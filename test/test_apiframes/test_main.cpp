// Native tests: the app's settings calls over Bluetooth, cut into frames and joined again (src/net/MSApiFrames.h).
#include <unity.h>
#include <string>
#include "MSApiFrames.h"
using namespace MSApiFrames;
void setUp() {}
void tearDown() {}

static size_t req(uint8_t* f, uint8_t id, uint8_t part, uint8_t parts, const std::string& s) {
  f[0] = CMD_REQ; f[1] = id; f[2] = part; f[3] = parts; memcpy(f + 4, s.data(), s.size()); return 4 + s.size();
}
static std::string join(Answer& a, uint8_t id, int& frames) {
  std::string all; uint8_t f[FRAME]; size_t n; frames = 0;
  while ((n = a.frame(f)) != 0) {
    TEST_ASSERT_TRUE(n <= FRAME);
    TEST_ASSERT_EQUAL(PUSH_RESP, f[0]); TEST_ASSERT_EQUAL(id, f[1]); TEST_ASSERT_EQUAL(frames, f[2]);
    all.append((char*)f + 4, n - 4); frames++;
    TEST_ASSERT_TRUE(frames <= f[3]);
    TEST_ASSERT_EQUAL(frames == f[3], !a.busy());
  }
  return all;
}

void test_request_in_one_and_in_parts() {
  static Request r; uint8_t f[FRAME];
  TEST_ASSERT_EQUAL(1, r.add(f, req(f, 7, 0, 1, "GET /status")));
  TEST_ASSERT_EQUAL_STRING("GET /status", r.text);
  TEST_ASSERT_EQUAL(0, r.add(f, req(f, 8, 0, 2, "POST /settings\nname=A")));
  TEST_ASSERT_EQUAL(1, r.add(f, req(f, 8, 1, 2, "ndy")));
  TEST_ASSERT_EQUAL_STRING("POST /settings\nname=Andy", r.text);
  TEST_ASSERT_EQUAL(8, r.id);
}
void test_bad_requests() {
  static Request r; uint8_t f[FRAME];
  TEST_ASSERT_EQUAL(-1, r.add(f, req(f, 1, 1, 2, "x")));                     // no part 0
  TEST_ASSERT_EQUAL(0, r.add(f, req(f, 2, 0, 3, "a")));
  TEST_ASSERT_EQUAL(-1, r.add(f, req(f, 2, 2, 3, "c")));                     // part 1 missing
  TEST_ASSERT_EQUAL(-1, r.add(f, req(f, 2, 1, 3, "b")));                     // and it does not go on after that
  TEST_ASSERT_EQUAL(0, r.add(f, req(f, 3, 0, 2, "a")));
  TEST_ASSERT_EQUAL(-1, r.add(f, req(f, 4, 1, 2, "b")));                     // another id in the middle
  TEST_ASSERT_EQUAL(4, r.id);
  TEST_ASSERT_EQUAL(-1, r.add(f, req(f, 5, 0, 0, "a")));                     // zero parts
  std::string big(CHUNK, 'x'); int rc = 0;
  for (int i = 0; i < 20 && rc == 0; i++) rc = r.add(f, req(f, 6, i, 20, big));
  TEST_ASSERT_EQUAL(-1, rc);                                                 // too long
  TEST_ASSERT_EQUAL(1, r.add(f, req(f, 9, 0, 1, "GET /info")));              // the next one is fine
  TEST_ASSERT_EQUAL(-1, r.add(f, 2));
}
void test_part_zero_starts_over() {
  static Request r; uint8_t f[FRAME];
  TEST_ASSERT_EQUAL(0, r.add(f, req(f, 1, 0, 2, "old")));
  TEST_ASSERT_EQUAL(1, r.add(f, req(f, 1, 0, 1, "GET /info")));
  TEST_ASSERT_EQUAL_STRING("GET /info", r.text);
}
void test_answers_of_every_size() {
  const size_t sizes[] = { 0, 1, CHUNK - 3, CHUNK - 2, CHUNK - 1, 2 * CHUNK - 2, 2 * CHUNK - 1, 3000, RESP_MAX };
  for (size_t n : sizes) {
    std::string body; for (size_t i = 0; i < n; i++) body += (char)('a' + i % 26);
    Answer a; int frames; a.start(9, 404, body.data(), body.size());
    std::string all = join(a, 9, frames);
    TEST_ASSERT_EQUAL(n + 2, all.size());
    TEST_ASSERT_EQUAL(404, (uint8_t)all[0] | (uint8_t)all[1] << 8);
    TEST_ASSERT_TRUE(all.substr(2) == body);
    TEST_ASSERT_EQUAL((n + 2 + CHUNK - 1) / CHUNK, frames);
  }
}
void test_form() {
  char v[16];
  TEST_ASSERT_TRUE(form("name=An%64y+L&flash=1&x", "name", v, sizeof(v))); TEST_ASSERT_EQUAL_STRING("Andy L", v);
  TEST_ASSERT_TRUE(form("name=A&flash=1", "flash", v, sizeof(v))); TEST_ASSERT_EQUAL_STRING("1", v);
  TEST_ASSERT_FALSE(form("rename=A", "name", v, sizeof(v)));
  TEST_ASSERT_FALSE(form("names=A", "name", v, sizeof(v)));
  TEST_ASSERT_TRUE(form("a=&b=2", "a", v, sizeof(v))); TEST_ASSERT_EQUAL_STRING("", v);
  TEST_ASSERT_TRUE(form("a=100%", "a", v, sizeof(v))); TEST_ASSERT_EQUAL_STRING("100%", v);
  TEST_ASSERT_TRUE(form("a=12345678901234567890", "a", v, 5)); TEST_ASSERT_EQUAL_STRING("1234", v);
}
int main() {
  UNITY_BEGIN();
  RUN_TEST(test_request_in_one_and_in_parts); RUN_TEST(test_bad_requests); RUN_TEST(test_part_zero_starts_over);
  RUN_TEST(test_answers_of_every_size); RUN_TEST(test_form);
  return UNITY_END();
}
