// Native tests: offline journal core (src/net/MSJournalCore.*) on a RAM partition with NOR rules (writes only clear
// bits, erase sets a sector to 0xFF), including a power cut in the middle of a record.
#include <unity.h>
#include <string.h>
#include <vector>
#include "MSJournalCore.h"

using namespace MSJ;

struct RamFlash : Flash {
  std::vector<uint8_t> m; uint32_t erases = 0; long cut_after = -1;   // cut_after: bytes until the "power cut"
  explicit RamFlash(uint32_t sectors) : m(sectors * SECTOR, 0xFF) {}
  bool read(uint32_t off, void* d, size_t n) override { if (off + n > m.size()) return false; memcpy(d, &m[off], n); return true; }
  bool write(uint32_t off, const void* s, size_t n) override {
    if (off + n > m.size()) return false;
    for (size_t i = 0; i < n; i++) {
      if (cut_after == 0) return false;
      if (cut_after > 0) cut_after--;
      m[off + i] &= ((const uint8_t*)s)[i];
    }
    return true;
  }
  bool erase(uint32_t s) override { if ((s + 1) * SECTOR > m.size()) return false; memset(&m[s * SECTOR], 0xFF, SECTOR); erases++; return true; }
  uint32_t size() override { return m.size(); }
};

static SecIdx idx[64];
static uint8_t buf[SECTOR];

static Rec pkt(uint32_t ts, const char* region, uint8_t len = 100, bool upload = true) {
  Rec r = {};
  r.ts = ts; r.ms = 7; r.lat = 39961000; r.lon = -82998000; r.snr4 = -12; r.rssi = -100; r.kind = K_PACKET;
  r.flags = upload ? F_UPLOAD : 0; r.len = len;
  for (int i = 0; i < len; i++) r.raw[i] = (uint8_t)(i * 7 + ts);
  if (region) strcpy(r.region, region); else r.region[0] = 0;
  return r;
}

void setUp() {}
void tearDown() {}

void test_append_read_back() {
  RamFlash f(8); Core j; j.begin(&f, idx, buf);
  Rec a = pkt(1000, "CMH"); TEST_ASSERT_EQUAL_UINT32(1, j.append(a));
  Rec b = pkt(1001, "DAY", 184); TEST_ASSERT_EQUAL_UINT32(2, j.append(b));
  Rec g = pkt(1002, "CMH", 0, false); g.kind = K_GPS; j.append(g);
  TEST_ASSERT_EQUAL_UINT32(2, j.waiting());
  TEST_ASSERT_EQUAL_UINT32(1, j.waitingIn("CMH"));
  TEST_ASSERT_EQUAL_UINT32(1, j.waitingIn("DAY"));
  Rec o; uint32_t res;
  TEST_ASSERT_EQUAL_INT(1, j.next(0, true, nullptr, nullptr, o, 4, &res));
  TEST_ASSERT_EQUAL_UINT32(1, o.seq); TEST_ASSERT_EQUAL_STRING("CMH", o.region); TEST_ASSERT_EQUAL_UINT8(100, o.len);
  TEST_ASSERT_EQUAL_MEMORY(a.raw, o.raw, 100);
  TEST_ASSERT_EQUAL_INT(1, j.next(2, true, nullptr, nullptr, o, 4, &res));
  TEST_ASSERT_EQUAL_UINT32(2, o.seq); TEST_ASSERT_EQUAL_UINT8(184, o.len); TEST_ASSERT_EQUAL_STRING("DAY", o.region);
  TEST_ASSERT_EQUAL_INT(-1, j.next(3, true, nullptr, nullptr, o, 4, &res));
  TEST_ASSERT_EQUAL_INT(1, j.next(3, false, nullptr, nullptr, o, 4, &res));   // the GPS point, not waiting
  TEST_ASSERT_EQUAL_UINT8(K_GPS, o.kind);
  TEST_ASSERT_EQUAL_INT(1, j.prev(100, true, nullptr, nullptr, o, 4, &res));   // newest waiting first
  TEST_ASSERT_EQUAL_UINT32(2, o.seq);
}

static bool only_day(const Rec& r, void*) { return strcmp(r.region, "DAY") == 0; }

void test_ack_in_place_survives_reboot() {
  RamFlash f(8);
  { Core j; j.begin(&f, idx, buf);
    for (int i = 0; i < 100; i++) { Rec r = pkt(2000 + i, i % 2 ? "DAY" : "CMH"); j.append(r); }
    TEST_ASSERT_EQUAL_UINT32(100, j.waiting());
    TEST_ASSERT_EQUAL_UINT32(10, j.mark(11, 20, A_DELIVERED));
    TEST_ASSERT_EQUAL_UINT32(0, j.mark(11, 20, A_DELIVERED));   // twice: no change
    TEST_ASSERT_EQUAL_UINT32(90, j.waiting());
    Rec o; uint32_t res;
    TEST_ASSERT_EQUAL_INT(1, j.next(11, true, only_day, nullptr, o, 8, &res));
    TEST_ASSERT_EQUAL_UINT32(22, o.seq);
  }
  Core k; k.begin(&f, idx, buf);   // reboot: the index is rebuilt from flash
  TEST_ASSERT_EQUAL_UINT32(90, k.waiting());
  TEST_ASSERT_EQUAL_UINT32(45, k.waitingIn("DAY"));
  TEST_ASSERT_EQUAL_UINT32(101, k.nextSeq());
  Rec r = pkt(3000, "CMH"); TEST_ASSERT_EQUAL_UINT32(101, k.append(r));   // seqs never reused
}

void test_ring_wrap_counts_lost() {
  RamFlash f(4); Core j; j.begin(&f, idx, buf);
  // 4 sectors of 4080 usable bytes, 129-byte records: 31 per sector
  for (int i = 0; i < 31 * 4; i++) { Rec r = pkt(1000 + i, "CMH"); j.append(r); }
  TEST_ASSERT_EQUAL_UINT32(0, j.lost());
  TEST_ASSERT_EQUAL_UINT32(4, j.usedSectors());
  j.mark(1, 31, A_DELIVERED);   // the oldest sector was uploaded
  Rec r = pkt(5000, "CMH"); j.append(r);    // reuses sector 0: nothing lost
  TEST_ASSERT_EQUAL_UINT32(0, j.lost());
  for (int i = 0; i < 31; i++) { Rec q = pkt(6000 + i, "CMH"); j.append(q); }   // reuses sector 1: 31 waiting lost
  TEST_ASSERT_EQUAL_UINT32(31, j.lost());
  TEST_ASSERT_EQUAL_UINT32(31 * 4 - 31 - 31 + 32, j.waiting());
  Rec o; uint32_t res;
  TEST_ASSERT_EQUAL_INT(1, j.next(0, true, nullptr, nullptr, o, 8, &res));
  TEST_ASSERT_EQUAL_UINT32(63, o.seq);   // oldest left: the start of sector 2
  Core k; k.begin(&f, idx, buf);
  TEST_ASSERT_EQUAL_UINT32(j.waiting(), k.waiting());
  TEST_ASSERT_EQUAL_INT(1, k.next(0, true, nullptr, nullptr, o, 8, &res));
  TEST_ASSERT_EQUAL_UINT32(63, o.seq);
}

void test_region_pending_then_resolved() {
  RamFlash f(4); Core j; j.begin(&f, idx, buf);
  Rec a = pkt(1000, nullptr); j.append(a);
  Rec b = pkt(1001, "CMH"); j.append(b);
  TEST_ASSERT_TRUE(j.regionPendingAny());
  TEST_ASSERT_EQUAL_UINT32(1, j.waitingIn(""));
  TEST_ASSERT_TRUE(j.setRegion(1, "DAY"));
  TEST_ASSERT_FALSE(j.setRegion(1, "CMH"));   // already set
  TEST_ASSERT_FALSE(j.regionPendingAny());
  Core k; k.begin(&f, idx, buf);
  TEST_ASSERT_EQUAL_UINT32(1, k.waitingIn("DAY"));
  Rec o; uint32_t res; k.next(0, true, nullptr, nullptr, o, 4, &res);
  TEST_ASSERT_EQUAL_STRING("DAY", o.region);
}

void test_power_cut_mid_record() {
  RamFlash f(4);
  { Core j; j.begin(&f, idx, buf);
    for (int i = 0; i < 5; i++) { Rec r = pkt(1000 + i, "CMH"); j.append(r); }
    f.cut_after = 40;   // the next record is torn after 40 bytes
    Rec r = pkt(2000, "CMH"); TEST_ASSERT_EQUAL_UINT32(0, j.append(r));
  }
  f.cut_after = -1;
  Core k; k.begin(&f, idx, buf);
  TEST_ASSERT_EQUAL_UINT32(5, k.waiting());
  Rec r = pkt(3000, "CMH"); uint32_t s = k.append(r);
  TEST_ASSERT_EQUAL_UINT32(6, s);   // the torn record never got a seq that counts
  Rec o; uint32_t res;
  TEST_ASSERT_EQUAL_INT(1, k.next(6, true, nullptr, nullptr, o, 4, &res));
  TEST_ASSERT_EQUAL_UINT32(3000, o.ts);
  TEST_ASSERT_EQUAL_UINT32(6, k.waiting());
}

void test_expire_and_budget() {
  RamFlash f(8); Core j; j.begin(&f, idx, buf);
  for (int i = 0; i < 100; i++) { Rec r = pkt(1000 + i * 10, "CMH"); j.append(r); }
  TEST_ASSERT_EQUAL_UINT32(50, j.expire(1500));
  TEST_ASSERT_EQUAL_UINT32(50, j.expired());
  TEST_ASSERT_EQUAL_UINT32(50, j.waiting());
  Rec o; uint32_t res;
  TEST_ASSERT_EQUAL_INT(0, j.next(0, true, nullptr, nullptr, o, 0, &res));   // no budget: call again
  TEST_ASSERT_EQUAL_INT(1, j.next(res, true, nullptr, nullptr, o, 8, &res));
  TEST_ASSERT_EQUAL_UINT32(51, o.seq);
}

void test_reboot_continues_head_sector() {
  RamFlash f(8);
  { Core j; j.begin(&f, idx, buf); for (int i = 0; i < 3; i++) { Rec r = pkt(1000 + i, "CMH"); j.append(r); } }
  uint32_t e = f.erases;
  Core k; k.begin(&f, idx, buf);
  Rec r = pkt(2000, "CMH"); k.append(r);
  TEST_ASSERT_EQUAL_UINT32(e, f.erases);   // a clean head sector is filled on, not abandoned
  TEST_ASSERT_EQUAL_UINT32(1, k.usedSectors());
}

// the log download's size and jumps come from the index: they must equal a walk over every record
static void check_out(Core& j) {
  std::vector<uint32_t> at, seqs; Rec r; uint32_t res, from = 0, total = 0;
  while (j.next(from, false, nullptr, nullptr, r, 1000, &res) == 1) { at.push_back(total); seqs.push_back(r.seq); total += OUT_HDR + r.len; from = r.seq + 1; }
  TEST_ASSERT_EQUAL_UINT32(total, j.outSize());
  uint32_t start = 0, seq = 0;
  TEST_ASSERT_FALSE(j.outSeek(total, start, seq));
  for (size_t i = 0; i < at.size(); i++) {
    TEST_ASSERT_TRUE(j.outSeek(at[i], start, seq));
    TEST_ASSERT_TRUE(start <= at[i]);
    TEST_ASSERT_EQUAL_INT(1, j.next(seq, false, nullptr, nullptr, r, 1000, &res));   // the record at `start`
    size_t k = 0; while (at[k] != start) k++;
    TEST_ASSERT_EQUAL_UINT32(seqs[k], r.seq);
  }
}
void test_download_size_and_jumps() {
  RamFlash f(6); Core j; j.begin(&f, idx, buf);
  check_out(j);
  for (int i = 0; i < 400; i++) { Rec r = pkt(1000 + i, "CMH", (i * 37) % 185, i % 3 != 0); if (i % 50 == 49) r.seq = j.nextSeq() + 5; j.append(r); if (i % 23 == 0) check_out(j); }   // wraps the ring
  check_out(j);
  j.mark(1, 1000, A_DELIVERED); check_out(j);
  f.cut_after = 40; Rec t = pkt(9000, "CMH"); j.append(t); f.cut_after = -1; check_out(j);   // torn
  Core k; k.begin(&f, idx, buf); check_out(k);
  Rec n = pkt(9100, "CMH"); k.append(n); check_out(k);
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_append_read_back);
  RUN_TEST(test_ack_in_place_survives_reboot);
  RUN_TEST(test_ring_wrap_counts_lost);
  RUN_TEST(test_region_pending_then_resolved);
  RUN_TEST(test_power_cut_mid_record);
  RUN_TEST(test_expire_and_budget);
  RUN_TEST(test_reboot_continues_head_sector);
  RUN_TEST(test_download_size_and_jumps);
  return UNITY_END();
}
