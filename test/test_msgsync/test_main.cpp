// Native tests: the chat history frames for the MeshSonar app (src/net/MSMsgSyncCore.*, docs/message-history.md).
#include <unity.h>
#include <stdlib.h>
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

// ---------------------------------------------------------------- the phone's messages for the radio (2.4.3)
static int live = 0; static bool full = false;
static void* t_alloc(size_t n) { if (full) return nullptr; live++; return malloc(n); }
static void t_free(void* p) { live--; free(p); }

struct Put { uint8_t kind = 2; uint32_t ts = 1000, sender_ts = 990; std::string sender = "Bob", text = "hi"; uint8_t flags = 0; };
static std::vector<std::string> put_frames(const Put& m) {   // as the app builds them, without the 163 byte limit of MSG_REC
  std::string pay; pay += (char)m.sender.size(); pay += m.sender; pay += m.text;
  std::vector<std::string> v; int parts = (int)((pay.size() + PART_MAX - 1) / PART_MAX);
  for (int i = 0; i < parts; i++) {
    std::string h(REC_HDR, 0);
    h[0] = (char)CMD_PUT; h[5] = m.kind; h[7] = m.flags; h[8] = (char)-20; h[9] = 2; h[10] = 3; h[11] = 7;
    for (int b = 0; b < 4; b++) { h[16 + b] = (char)(m.ts >> 8 * b); h[20 + b] = (char)(m.sender_ts >> 8 * b); }
    h[24] = (char)i; h[25] = (char)parts; h[26] = (char)pay.size();
    v.push_back(h + pay.substr(i * PART_MAX, PART_MAX));
  }
  return v;
}
static bool put(Stage& st, const std::string& f) { return st.put((const uint8_t*)f.data(), f.size()); }

void test_put_same_layout_as_msg_rec() {
  book.rows.push_back({ 5, "Bob", std::string(160, 'q'), true, 1000 });
  Stage st(t_alloc, t_free); Rec r; book.get(0, r);
  for (int i = 0; i < recParts(r); i++) { size_t n = recFrame(r, i, f); f[0] = CMD_PUT; TEST_ASSERT_TRUE(st.put(f, n)); }
  TEST_ASSERT_EQUAL(1, st.count());
  Staged& s1 = st.at(0);
  TEST_ASSERT_EQUAL_STRING("Bob", s1.sender); TEST_ASSERT_EQUAL(160, strlen(s1.text)); TEST_ASSERT_EQUAL(2, s1.kind); TEST_ASSERT_EQUAL(-20, s1.snr4);
  TEST_ASSERT_EQUAL_UINT32(1000, s1.ts); TEST_ASSERT_EQUAL_UINT32(995, s1.sender_ts); TEST_ASSERT_EQUAL(3, s1.key[0]); TEST_ASSERT_EQUAL(RF_READ, s1.flags);
}
void test_put_lost_and_mixed_parts() {
  Stage st(t_alloc, t_free);
  Put a; a.text = std::string(200, 'a'); Put b = a; b.ts = 2000; b.sender_ts = 1990; b.text = std::string(200, 'b');
  auto fa = put_frames(a), fb = put_frames(b);
  TEST_ASSERT_EQUAL(2, fa.size());
  TEST_ASSERT_FALSE(put(st, fa[1]));                       // no first part
  TEST_ASSERT_TRUE(put(st, fa[0])); TEST_ASSERT_FALSE(put(st, fb[1]));   // the rest is of another message
  TEST_ASSERT_FALSE(put(st, fa[1])); TEST_ASSERT_EQUAL(0, st.count());
  TEST_ASSERT_TRUE(put(st, fa[0])); TEST_ASSERT_TRUE(put(st, fb[0])); TEST_ASSERT_TRUE(put(st, fb[1]));   // starts over
  TEST_ASSERT_EQUAL(1, st.count()); TEST_ASSERT_EQUAL(163, strlen(st.at(0).text)); TEST_ASSERT_EQUAL('b', st.at(0).text[0]);
}
void test_put_hostile_frames() {
  Stage st(t_alloc, t_free);
  std::string g = put_frames(Put())[0];
  for (size_t n = 0; n < g.size(); n++) TEST_ASSERT_FALSE(st.put((const uint8_t*)g.data(), n));
  std::string x = g; x[REC_HDR] = (char)200; TEST_ASSERT_FALSE(put(st, x));   // name longer than the record
  x = g; x[25] = 0; TEST_ASSERT_FALSE(put(st, x));
  x = g; x[25] = 9; TEST_ASSERT_FALSE(put(st, x));
  x = g; x[24] = 1; TEST_ASSERT_FALSE(put(st, x));
  x = g; x[26] = 0; TEST_ASSERT_FALSE(put(st, x));
  x = g; x[26] = (char)255; TEST_ASSERT_FALSE(put(st, x));
  x = g + std::string(200, 'z'); TEST_ASSERT_FALSE(put(st, x));
  uint32_t seed = 1;
  for (int i = 0; i < 200000; i++) {   // noise behind a plausible header, in exactly sized buffers for the address sanitizer
    auto rnd = [&]() { seed = seed * 1103515245 + 12345; return seed >> 16; };
    size_t n = rnd() % (OUT_MAX + 6); std::vector<uint8_t> v(n);
    for (auto& c : v) c = (uint8_t)rnd();
    if (n) v[0] = CMD_PUT;
    if (n > REC_HDR && rnd() % 4) { v[24] = rnd() % 2; v[25] = 1 + rnd() % 2; if (v[25] == 1) v[26] = (uint8_t)(n - REC_HDR); }
    st.put(v.data(), n);
    if (st.count() == Stage::MAX) st.clear();
  }
}
void test_put_limit_and_memory() {
  {
    Stage st(t_alloc, t_free); Put m;
    for (uint32_t i = 0; i < 310; i++) { m.ts = i + 1; put(st, put_frames(m)[0]); }
    TEST_ASSERT_EQUAL(300, st.count()); TEST_ASSERT_EQUAL_UINT32(300, st.at(299).ts);
    st.clear(); TEST_ASSERT_EQUAL(0, live); TEST_ASSERT_EQUAL(0, st.count());
    full = true; TEST_ASSERT_FALSE(put(st, put_frames(m)[0])); TEST_ASSERT_TRUE(st.noMemory()); full = false;
    st.clear(); TEST_ASSERT_FALSE(st.noMemory()); TEST_ASSERT_TRUE(put(st, put_frames(m)[0]));
  }
  TEST_ASSERT_EQUAL(0, live);
}

static Item it(uint32_t id, uint32_t ts, const char* text, uint8_t kind = 0, uint8_t flags = 0) {
  Item i = {}; i.id = id; i.ts = ts; i.sender_ts = ts; i.kind = kind; i.flags = flags; i.text = text; i.key[0] = 1; i.key[1] = 9; return i;
}
static Item out[700];
static std::string order(int n) { std::string s; for (int i = 0; i < n; i++) s += out[i].text; return s; }

void test_same_message() {
  Item a = it(1, 1000, "hello"), b = it(0, 1000, "hello");
  TEST_ASSERT_TRUE(sameMessage(a, b));
  b.ts = 5000; TEST_ASSERT_TRUE(sameMessage(a, b));          // the sender's time counts, not when it came
  b.text = "hell"; TEST_ASSERT_FALSE(sameMessage(a, b));     // a short text must be equal
  std::string l(170, 'x'), c(163, 'x'); a.text = c.c_str(); b.text = l.c_str(); TEST_ASSERT_TRUE(sameMessage(a, b));
  b = a; b.kind = 1; TEST_ASSERT_FALSE(sameMessage(a, b));
  b = a; b.key[5] = 1; TEST_ASSERT_FALSE(sameMessage(a, b));
  a.kind = b.kind = 2; a.key[5] = 1; b.key[0] = 7; TEST_ASSERT_TRUE(sameMessage(a, b));   // a channel in another slot
  a.sender_ts = 0; b.ts = a.ts + 600; TEST_ASSERT_TRUE(sameMessage(a, b)); b.ts++; TEST_ASSERT_FALSE(sameMessage(a, b));
}
void test_merge_by_time_without_copies() {
  Item have[] = { it(1, 10, "a"), it(2, 30, "c"), it(3, 40, "d", 0, MF_DELETED), it(4, 60, "f") };
  Item add[] = { it(0, 70, "g"), it(0, 50, "e"), it(0, 40, "d"), it(0, 20, "b"), it(0, 20, "b"), it(0, 30, "c"), it(0, 55, "x", 0, MF_SKIP), it(0, 56, ""), it(0, 57, "y", 9) };
  int added = 0, n = mergePlan(have, 4, add, 9, 300, out, added);
  TEST_ASSERT_EQUAL(3, added); TEST_ASSERT_EQUAL(7, n); TEST_ASSERT_EQUAL_STRING("abcdefg", order(n).c_str());
}
void test_merge_nothing_new() {
  Item have[] = { it(1, 10, "a"), it(2, 30, "c") }, add[] = { it(0, 30, "c"), it(0, 10, "a") };
  int added = 9; mergePlan(have, 2, add, 2, 300, out, added); TEST_ASSERT_EQUAL(0, added);
  mergePlan(have, 2, add, 0, 300, out, added); TEST_ASSERT_EQUAL(0, added);
  Item old[] = { it(0, 5, "o") };                             // full, and older than all: not added, now or next time
  int n = mergePlan(have, 2, old, 1, 2, out, added); TEST_ASSERT_EQUAL(0, added); TEST_ASSERT_EQUAL_STRING("ac", order(n).c_str());
  n = mergePlan(nullptr, 0, old, 1, 2, out, added); TEST_ASSERT_EQUAL(1, added); TEST_ASSERT_EQUAL(1, n);
}
void test_merge_keeps_the_newest() {
  std::vector<Item> have, add;
  for (int i = 0; i < 300; i++) { have.push_back(it(i + 1, 1000 + i * 10, "h")); add.push_back(it(0, 1005 + i * 10, "n")); }
  int added = 0, n = mergePlan(have.data(), 300, add.data(), 300, 300, out, added);
  TEST_ASSERT_EQUAL(300, n); TEST_ASSERT_EQUAL(150, added);
  for (int i = 1; i < n; i++) TEST_ASSERT_TRUE(out[i].ts > out[i - 1].ts);
  TEST_ASSERT_EQUAL_UINT32(1005 + 299 * 10, out[299].ts);
}
void test_merge_on_a_full_radio_keeps_the_chats() {   // Andy's V4, 24 Dec 2026: old chats went before channel messages
  std::vector<Item> have, add;
  for (int i = 0; i < 300; i++) have.push_back(it(i + 1, 1000 + i * 10, "h", i < 5 ? i % 2 ? 7 : 5 : 2));   // 5 old command replies and notes
  for (int i = 0; i < 40; i++) add.push_back(it(0, 5000 + i, "n", 2));
  int added = 0, n = mergePlan(have.data(), 300, add.data(), 40, 300, out, added);
  TEST_ASSERT_EQUAL(300, n); TEST_ASSERT_EQUAL(40, added);
  for (int i = 0; i < 5; i++) TEST_ASSERT_EQUAL_UINT32(i + 1, out[i].id);
  TEST_ASSERT_EQUAL_UINT32(46, out[5].id);   // the 40 oldest channel messages went
  for (Item& h : have) h.kind = 1;           // only chats, more than their share: the oldest goes
  n = mergePlan(have.data(), 300, add.data(), 40, 300, out, added);
  TEST_ASSERT_EQUAL(300, n); TEST_ASSERT_EQUAL(40, added); TEST_ASSERT_EQUAL_UINT32(41, out[0].id);
  for (int i = 0; i < 120; i++) have[i].kind = 2;   // 180 chats: a deleted one counts as gone
  have[200].flags = MF_DELETED;
  n = mergePlan(have.data(), 300, add.data(), 40, 300, out, added);
  int chats = 0;
  for (int i = 0; i < n; i++) chats += out[i].kind == 1 && !(out[i].flags & MF_DELETED);
  TEST_ASSERT_EQUAL(179, chats); TEST_ASSERT_EQUAL(300, n);
}
void test_merge_stored_order_stays_with_a_wrong_clock() {
  Item have[] = { it(1, 10, "a"), it(2, 9999, "!"), it(3, 30, "c"), it(4, 1, "?"), it(5, 50, "e") };
  Item add[] = { it(0, 40, "d"), it(0, 20, "b"), it(0, 60, "f") };
  int added = 0, n = mergePlan(have, 5, add, 3, 300, out, added);
  TEST_ASSERT_EQUAL(3, added);
  std::string s = order(n), old;
  for (char c : s) if (strchr("a!c?e", c)) old += c;
  TEST_ASSERT_EQUAL_STRING("a!c?e", old.c_str());
  TEST_ASSERT_TRUE(s.find('b') > s.find('a') && s.find('b') < s.find('c') && s.find('d') > s.find('c') && s.find('d') < s.find('e') && s.find('f') > s.find('e'));
}
void test_read_marks() {
  uint8_t k[6] = { 1, 9 };
  // read up to 2; then: read on the phone, ours, unread, read on the phone
  Item a[] = { it(1, 1, "a"), it(2, 2, "b"), it(0, 3, "c", 0, MF_READ), it(3, 4, "d", 1), it(0, 5, "e"), it(0, 6, "f", 0, MF_READ) };
  TEST_ASSERT_EQUAL(3, mergeMark(a, 6, 0, k, 2));
  TEST_ASSERT_EQUAL(-1, mergeMark(a, 6, 0, k, 0));           // nothing was read, the first is unread
  Item b[] = { it(0, 1, "a"), it(5, 2, "b"), it(6, 3, "c") };
  TEST_ASSERT_EQUAL(1, mergeMark(b, 3, 0, k, 5));            // never back, also with an unread one in front
  Item c[] = { it(0, 1, "a", 1), it(0, 2, "b", 1) };
  TEST_ASSERT_EQUAL(-1, mergeMark(c, 2, 0, k, 0));           // only our own
  Item d[] = { it(0, 1, "a", 2, MF_READ), it(7, 2, "b", 2, MF_DELETED), it(8, 3, "c", 2, MF_SKIP), it(0, 4, "d", 2, MF_READ), it(0, 5, "z", 0, MF_READ) };
  TEST_ASSERT_EQUAL(3, mergeMark(d, 5, 1, k, 0));            // deleted ones and another channel's do not count
}
void test_put_ack_frame() {
  TEST_ASSERT_EQUAL(17, putAckFrame({ PUT_MERGE, true, 0x0102, 3, 300, 0xAABBCCDD, 0x01020304 }, f));
  const uint8_t want[17] = { 0xFB, 2, 1, 2, 1, 3, 0, 0x2C, 1, 0xDD, 0xCC, 0xBB, 0xAA, 4, 3, 2, 1 };
  TEST_ASSERT_EQUAL(0, memcmp(want, f, 17));
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_pages_in_order_until_nothing_remains);
  RUN_TEST(test_long_text_goes_in_two_parts);
  RUN_TEST(test_header_fields);
  RUN_TEST(test_empty_history);
  RUN_TEST(test_changes_join_and_only_after_the_app_asked);
  RUN_TEST(test_record_that_leaves_the_ring_between_parts);
  RUN_TEST(test_put_same_layout_as_msg_rec);
  RUN_TEST(test_put_lost_and_mixed_parts);
  RUN_TEST(test_put_hostile_frames);
  RUN_TEST(test_put_limit_and_memory);
  RUN_TEST(test_same_message);
  RUN_TEST(test_merge_by_time_without_copies);
  RUN_TEST(test_merge_nothing_new);
  RUN_TEST(test_merge_keeps_the_newest);
  RUN_TEST(test_merge_on_a_full_radio_keeps_the_chats);
  RUN_TEST(test_merge_stored_order_stays_with_a_wrong_clock);
  RUN_TEST(test_read_marks);
  RUN_TEST(test_put_ack_frame);
  return UNITY_END();
}
