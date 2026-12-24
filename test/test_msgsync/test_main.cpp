// Native tests: the chat history frames for the MeshSonar app (src/net/MSMsgSyncCore.*, docs/message-history.md).
#include <unity.h>
#include <string.h>
#include <string>
#include <vector>
#include "MSMsgSyncCore.h"

using namespace MSMsgSyncCore;

struct Row { uint32_t id; std::string sender, text; bool chat; uint32_t ts; };
struct FakeBook : Book {
  std::vector<Row> rows;
  int count() override { return (int)rows.size(); }
  uint32_t idAt(int i) override { return rows[i].id; }
  bool get(int i, Rec& r) override {
    if (!rows[i].chat) return false;
    r.id = rows[i].id; r.kind = 2; r.ts = rows[i].ts; r.sender_ts = rows[i].ts - 5; r.sender = rows[i].sender.c_str(); r.text = rows[i].text.c_str();
    r.key[0] = 3; r.snr4 = -20; r.hops = 2; r.flags = RF_READ;
    return true;
  }
  uint32_t storeId() override { return 0xAABBCCDD; }
};
static FakeBook book;
static Session s;
static uint8_t f[OUT_MAX];

static uint32_t u32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
void setUp() { book.rows.clear(); s.reset(); }
void tearDown() {}

// reads one answer: ids of whole records, and the DONE frame
struct Page { std::vector<uint32_t> ids; std::vector<std::string> payload; uint32_t last, newest, oldest, store; bool more; int sent; };
static Page page() {
  Page p; std::string buf;
  for (int guard = 0; guard < 1000; guard++) {
    size_t n = s.next(book, f, 0);
    TEST_ASSERT_TRUE(n > 0 && n <= OUT_MAX);
    if (f[0] == PUSH_DONE) {
      TEST_ASSERT_EQUAL(19, n);
      p.last = u32(f + 1); p.newest = u32(f + 5); p.oldest = u32(f + 9); p.store = u32(f + 13); p.more = f[17]; p.sent = f[18];
      return p;
    }
    TEST_ASSERT_EQUAL(PUSH_REC, f[0]);
    if (f[24] == 0) buf.clear();
    buf.append((const char*)f + REC_HDR, n - REC_HDR);
    if (f[24] + 1 == f[25]) { TEST_ASSERT_EQUAL(f[26], buf.size()); p.ids.push_back(u32(f + 1)); p.payload.push_back(buf); }
  }
  TEST_FAIL_MESSAGE("no end");
  return p;
}

void test_pages_in_order_until_nothing_remains() {
  for (uint32_t i = 1; i <= 40; i++) book.rows.push_back({ i * 2, "Bob", "text " + std::to_string(i), i % 5 != 0, 1000 + i });
  std::vector<uint32_t> got; uint32_t from = 0; int pages = 0; Page p;
  do { s.get(from, 8); p = page(); got.insert(got.end(), p.ids.begin(), p.ids.end()); TEST_ASSERT_EQUAL(p.ids.size(), p.sent); from = p.last + 1; pages++; } while (p.more);
  TEST_ASSERT_EQUAL(32, got.size());
  TEST_ASSERT_EQUAL(4, pages);
  for (size_t i = 1; i < got.size(); i++) TEST_ASSERT_TRUE(got[i] > got[i - 1]);
  TEST_ASSERT_EQUAL_UINT32(80, p.newest); TEST_ASSERT_EQUAL_UINT32(2, p.oldest); TEST_ASSERT_EQUAL_UINT32(0xAABBCCDD, p.store);
}
void test_long_text_goes_in_two_parts() {
  std::string t(163, 'x');
  book.rows.push_back({ 7, "A name of 23 characters", t, true, 1000 });
  s.get(0, 0);
  Page p = page();
  TEST_ASSERT_EQUAL(1, p.sent);
  TEST_ASSERT_EQUAL(23, p.payload[0][0]);
  TEST_ASSERT_TRUE(p.payload[0].substr(24) == t);
}
void test_header_fields() {
  book.rows.push_back({ 0x01020304, "Al", "hi", true, 1766000000 });
  s.get(0, 1);
  TEST_ASSERT_EQUAL(REC_HDR + 5, s.next(book, f, 0));
  TEST_ASSERT_EQUAL_UINT32(0x01020304, u32(f + 1)); TEST_ASSERT_EQUAL(2, f[5]); TEST_ASSERT_EQUAL(RF_READ, f[7]);
  TEST_ASSERT_EQUAL(-20, (int8_t)f[8]); TEST_ASSERT_EQUAL(2, f[9]); TEST_ASSERT_EQUAL(3, f[10]);
  TEST_ASSERT_EQUAL_UINT32(1766000000, u32(f + 16)); TEST_ASSERT_EQUAL_UINT32(1765999995, u32(f + 20));
}
void test_empty_history() {
  s.get(0, 8);
  Page p = page();
  TEST_ASSERT_EQUAL(0, p.sent); TEST_ASSERT_EQUAL_UINT32(0, p.last); TEST_ASSERT_FALSE(p.more);
}
void test_changes_join_and_only_after_the_app_asked() {
  book.rows.push_back({ 5, "", "a", true, 1 }); book.rows.push_back({ 9, "", "b", true, 1 });
  s.changed(5, 100);
  TEST_ASSERT_EQUAL(0, s.next(book, f, 5000));   // another app: never a frame it did not ask for
  s.get(10, 8); page();
  s.changed(9, 1000); s.changed(5, 1100);
  TEST_ASSERT_EQUAL(0, s.next(book, f, 1200));
  TEST_ASSERT_EQUAL(9, s.next(book, f, 1300));
  TEST_ASSERT_EQUAL(PUSH_CHANGED, f[0]); TEST_ASSERT_EQUAL_UINT32(5, u32(f + 1)); TEST_ASSERT_EQUAL_UINT32(9, u32(f + 5));
  TEST_ASSERT_EQUAL(0, s.next(book, f, 9000));
}
void test_record_that_leaves_the_ring_between_parts() {
  book.rows.push_back({ 1, "", std::string(163, 'y'), true, 1 }); book.rows.push_back({ 2, "", "z", true, 1 });
  s.get(0, 8);
  TEST_ASSERT_EQUAL(OUT_MAX, s.next(book, f, 0));
  book.rows.erase(book.rows.begin());
  Page p = page();
  TEST_ASSERT_EQUAL(1, p.sent); TEST_ASSERT_EQUAL_UINT32(2, p.ids[0]);
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_pages_in_order_until_nothing_remains);
  RUN_TEST(test_long_text_goes_in_two_parts);
  RUN_TEST(test_header_fields);
  RUN_TEST(test_empty_history);
  RUN_TEST(test_changes_join_and_only_after_the_app_asked);
  RUN_TEST(test_record_that_leaves_the_ring_between_parts);
  return UNITY_END();
}
