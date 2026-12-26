// Native tests: the radio's inbox for phone apps (src/net/MSInboxCore.*). Each scenario is "N messages arrive while no
// app is connected, then apps sync", with link drops, restarts and version changes on the way. Pass = every message
// reaches an app at least once, in order, and a message is only ever repeated when its link dropped before confirming.
#include <unity.h>
#include <string.h>
#include <stdio.h>
#include <set>
#include <string>
#include <vector>
#include "MSInboxCore.h"

using namespace MSInboxCore;

static Frame store[512];
static Box box;

void setUp() { box.begin(store, 512); }
void tearDown() {}

// a V3 direct message frame: code, snr, 2 reserved, 6-byte sender prefix, path len, txt type, timestamp, text
static int dm(uint8_t* f, int i, bool v3 = true) {
  int o = 0;
  f[o++] = v3 ? RESP_CONTACT_MSG_V3 : RESP_CONTACT_MSG;
  if (v3) { f[o++] = 40; f[o++] = 0; f[o++] = 0; }
  const uint8_t pre[6] = { 1, 2, 3, 4, 5, 6 }; memcpy(f + o, pre, 6); o += 6;
  f[o++] = 2; f[o++] = 0;
  uint32_t ts = 1765000000u + i; memcpy(f + o, &ts, 4); o += 4;
  o += sprintf((char*)f + o, "dm %d", i);
  return o;
}
static int ch(uint8_t* f, int i, bool v3 = true) {
  int o = 0;
  f[o++] = v3 ? RESP_CHANNEL_MSG_V3 : RESP_CHANNEL_MSG;
  if (v3) { f[o++] = 20; f[o++] = 0; f[o++] = 0; }
  f[o++] = 0; f[o++] = 3; f[o++] = 0;
  uint32_t ts = 1765000000u + i; memcpy(f + o, &ts, 4); o += 4;
  o += sprintf((char*)f + o, "Bob: ch %d", i);
  return o;
}
static std::string text(const uint8_t* f, int n) {   // the message's identity: its text
  int start = (f[0] == RESP_CONTACT_MSG_V3) ? 16 : (f[0] == RESP_CONTACT_MSG) ? 13 : (f[0] == RESP_CHANNEL_MSG_V3) ? 11 : 8;
  return std::string((const char*)f + start, n - start);
}

// an app: syncs until the box says no more (or until it "drops" after `stop_after` messages, without confirming)
struct App {
  const void* id; uint8_t ver; std::vector<std::string> got;
  int run(int stop_after = -1) {
    uint8_t out[FRAME_CAP];
    int k = 0;
    for (;;) {
      int m = box.onSync(id, ver, out);
      if (m == 0) return k;
      got.push_back(text(out, m));
      k++;
      if (stop_after >= 0 && k >= stop_after) { box.linkLost(id); return k; }
    }
  }
};
static int A_, B_;

void test_n_while_disconnected_all_arrive_in_order() {
  uint8_t f[FRAME_CAP];
  const int N = 200;
  for (int i = 0; i < N; i++) TEST_ASSERT_TRUE(box.push(f, (i % 3) ? dm(f, i) : ch(f, i)));
  TEST_ASSERT_EQUAL(N, box.total());
  App a{ &A_, 3 };
  TEST_ASSERT_EQUAL(N, a.run());
  TEST_ASSERT_EQUAL(N, (int)a.got.size());
  for (int i = 0; i < N; i++) TEST_ASSERT_EQUAL_STRING(((i % 3) ? "dm " + std::to_string(i) : "Bob: ch " + std::to_string(i)).c_str(), a.got[i].c_str());
  TEST_ASSERT_EQUAL(0, box.total());   // the final SYNC (answered "no more") confirmed the last one
  TEST_ASSERT_EQUAL_UINT32(0, box.dropped);
}

void test_last_message_stays_until_confirmed() {
  uint8_t f[FRAME_CAP], out[FRAME_CAP];
  box.push(f, dm(f, 1));
  TEST_ASSERT_TRUE(box.onSync(&A_, 3, out) > 0);
  TEST_ASSERT_EQUAL(1, box.total());   // handed out, not confirmed: still on the radio
  TEST_ASSERT_EQUAL(1, box.inFlight());
  box.linkLost(&A_);                   // Bluetooth dropped before the app asked again
  TEST_ASSERT_EQUAL(1, box.queued());
  TEST_ASSERT_TRUE(box.onSync(&B_, 3, out) > 0);
  TEST_ASSERT_EQUAL_STRING("dm 1", text(out, 16 + 4).c_str());
}

void test_drops_mid_sync_lose_nothing() {
  uint8_t f[FRAME_CAP];
  const int N = 100;
  for (int i = 0; i < N; i++) box.push(f, dm(f, i));
  App a{ &A_, 3 }, b{ &B_, 3 };
  a.run(7);  a.run(1);  b.run(13);  a.run(30);  b.run();   // stock app, ours, stock again... with drops
  std::set<std::string> all;
  for (auto& s : a.got) all.insert(s);
  for (auto& s : b.got) all.insert(s);
  TEST_ASSERT_EQUAL(N, (int)all.size());
  int dups = (int)(a.got.size() + b.got.size()) - N;
  TEST_ASSERT_EQUAL(4, dups);   // exactly one repeat per drop (the message in flight at that moment)
  TEST_ASSERT_EQUAL(0, box.total());
}

void test_restart_keeps_everything_including_in_flight() {
  uint8_t f[FRAME_CAP], out[FRAME_CAP];
  const int N = 300;
  for (int i = 0; i < N; i++) box.push(f, (i & 1) ? dm(f, i) : ch(f, i));
  box.onSync(&A_, 3, out); box.onSync(&A_, 3, out);   // the 1st confirmed, the 2nd in flight when power goes
  static uint8_t img[Box::maxImage(512)];
  size_t len = box.serialize(img, sizeof(img));
  TEST_ASSERT_TRUE(len > 8);
  static Frame store2[512]; Box after; after.begin(store2, 512);
  TEST_ASSERT_TRUE(after.load(img, len));
  TEST_ASSERT_EQUAL(N - 1, after.total());
  int m = after.onSync(&B_, 3, out);
  TEST_ASSERT_EQUAL_STRING("dm 1", text(out, m).c_str());   // the one that was in flight comes first
  int k = 1; while (after.onSync(&B_, 3, out)) k++;
  TEST_ASSERT_EQUAL(N - 1, k);
}

void test_full_box_drops_oldest_channel_first() {
  static Frame small[8]; box.begin(small, 8);
  uint8_t f[FRAME_CAP], out[FRAME_CAP];
  for (int i = 0; i < 4; i++) box.push(f, dm(f, i));
  for (int i = 4; i < 8; i++) box.push(f, ch(f, i));
  box.push(f, dm(f, 8));   // full: "Bob: ch 4" goes
  TEST_ASSERT_EQUAL_UINT32(1, box.dropped);
  std::vector<std::string> got; int m;
  while ((m = box.onSync(&A_, 3, out))) got.push_back(text(out, m));
  TEST_ASSERT_EQUAL(8, (int)got.size());
  TEST_ASSERT_EQUAL_STRING("Bob: ch 5", got[4].c_str());
  TEST_ASSERT_EQUAL_STRING("dm 8", got[7].c_str());
}

void test_versions() {
  uint8_t f[FRAME_CAP], out[FRAME_CAP];
  int n = dm(f, 5, false);             // queued before any app said its version: legacy frame
  box.push(f, n);
  int m = box.onSync(&A_, 3, out);     // a V3 app gets code 16 with SNR 0
  TEST_ASSERT_EQUAL(RESP_CONTACT_MSG_V3, out[0]);
  TEST_ASSERT_EQUAL(n + 3, m);
  TEST_ASSERT_EQUAL_STRING("dm 5", text(out, m).c_str());
  box.linkLost(&A_);
  m = box.onSync(&B_, 1, out);         // an old app gets code 7 back, byte for byte
  TEST_ASSERT_EQUAL(n, m);
  TEST_ASSERT_EQUAL_MEMORY(f, out, n);
  n = ch(f, 6, true); box.push(f, n);
  m = box.onSync(&B_, 1, out);
  TEST_ASSERT_EQUAL(RESP_CHANNEL_MSG, out[0]);
  TEST_ASSERT_EQUAL_STRING("Bob: ch 6", text(out, m).c_str());
}

void test_reply_meshcore_gave_directly_is_tracked() {
  uint8_t f[FRAME_CAP], out[FRAME_CAP];
  int n = dm(f, 9);
  TEST_ASSERT_EQUAL(0, box.onSync(&A_, 3, out));   // empty: passed to MeshCore, which had one
  box.onPassReply(&A_, f, n);
  TEST_ASSERT_EQUAL(1, box.inFlight());
  box.linkLost(&A_);
  TEST_ASSERT_EQUAL(n, box.onSync(&B_, 3, out));
  TEST_ASSERT_EQUAL_MEMORY(f, out, n);
}

void test_not_messages_are_refused() {
  uint8_t f[3] = { 0x83, 0, 0 };
  TEST_ASSERT_FALSE(box.push(f, 1));
  f[0] = RESP_NO_MORE; TEST_ASSERT_FALSE(box.push(f, 1));
  TEST_ASSERT_EQUAL(0, box.total());
}

void test_full_of_direct_messages_keeps_them_as_meshcore_does() {
  static Frame small[4]; box.begin(small, 4);
  uint8_t f[FRAME_CAP], out[FRAME_CAP];
  for (int i = 0; i < 4; i++) box.push(f, dm(f, i));
  uint32_t dropped = box.dropped;
  TEST_ASSERT_TRUE(box.push(f, dm(f, 4)));   // taken from MeshCore, but there is no room for it
  TEST_ASSERT_TRUE(box.push(f, ch(f, 5)));
  TEST_ASSERT_EQUAL_UINT32(dropped + 2, box.dropped);
  box.onSync(&A_, 3, out);                   // "dm 0" is on its way, a new one takes its place, then the link drops
  box.push(f, dm(f, 6));
  box.linkLost(&A_);
  App b{ &B_, 3 };
  TEST_ASSERT_EQUAL(4, b.run());
  for (int i = 0; i < 4; i++) TEST_ASSERT_EQUAL_STRING(("dm " + std::to_string(i)).c_str(), b.got[i].c_str());
}

// drive pings: slot 7 holds #wardriving
static int ping(uint8_t* f, int i, uint8_t slot = 7) {
  int o = 0;
  f[o++] = RESP_CHANNEL_MSG_V3; f[o++] = 20; f[o++] = 0; f[o++] = 0; f[o++] = slot; f[o++] = 3; f[o++] = 0;
  uint32_t ts = 1765000000u + i; memcpy(f + o, &ts, 4); o += 4;
  o += sprintf((char*)f + o, "Car: MS:%010d", i);
  return o;
}
void test_pings_never_push_out_a_message() {
  uint8_t f[FRAME_CAP];
  box.begin(store, 20);
  box.pingSlot = [](uint8_t s) { return s == 7; };
  uint32_t dropped = box.dropped;
  for (int i = 0; i < 5; i++) box.push(f, ch(f, i));
  for (int i = 0; i < 100; i++) box.push(f, ping(f, i));      // the box is full of pings: only pings make room
  for (int i = 5; i < 20; i++) box.push(f, i % 2 ? dm(f, i) : ch(f, i));
  for (int i = 0; i < 100; i++) box.push(f, ping(f, i));      // full of messages: new pings are not kept
  TEST_ASSERT_EQUAL_UINT32(dropped, box.dropped);
  App a{ &A_, 3 };
  TEST_ASSERT_EQUAL(20, a.run());
  for (int i = 0; i < 20; i++) TEST_ASSERT_EQUAL_STRING(((i >= 5 && i % 2) ? "dm " + std::to_string(i) : "Bob: ch " + std::to_string(i)).c_str(), a.got[i].c_str());
  box.pingSlot = nullptr;
}
void test_ping_shape_only_counts_on_the_wardriving_channel() {
  uint8_t f[FRAME_CAP];
  box.begin(store, 4);
  box.pingSlot = [](uint8_t s) { return s == 7; };
  for (int i = 0; i < 4; i++) box.push(f, ping(f, i, 2));
  uint32_t dp = box.dropped_pings;
  box.push(f, ping(f, 9, 2));
  TEST_ASSERT_EQUAL_UINT32(dp, box.dropped_pings);            // an ordinary channel: the oldest message went
  TEST_ASSERT_TRUE(pingShape("MM:T1V2XUPB0g", 13));
  TEST_ASSERT_TRUE(pingShape("MM:O_L2VS7sTA:39.99497,-82.97965", 32));
  TEST_ASSERT_FALSE(pingShape("MM:O_L2VS7sTA:see you there", 27));
  TEST_ASSERT_FALSE(pingShape("MM:O_L2VS7sTA:", 14));
  TEST_ASSERT_FALSE(pingShape("OK: see you there", 17));
  TEST_ASSERT_FALSE(pingShape("MS:abc", 6));
  box.pingSlot = nullptr;
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_n_while_disconnected_all_arrive_in_order);
  RUN_TEST(test_last_message_stays_until_confirmed);
  RUN_TEST(test_drops_mid_sync_lose_nothing);
  RUN_TEST(test_restart_keeps_everything_including_in_flight);
  RUN_TEST(test_full_box_drops_oldest_channel_first);
  RUN_TEST(test_versions);
  RUN_TEST(test_reply_meshcore_gave_directly_is_tracked);
  RUN_TEST(test_not_messages_are_refused);
  RUN_TEST(test_full_of_direct_messages_keeps_them_as_meshcore_does);
  RUN_TEST(test_pings_never_push_out_a_message);
  RUN_TEST(test_ping_shape_only_counts_on_the_wardriving_channel);
  return UNITY_END();
}
