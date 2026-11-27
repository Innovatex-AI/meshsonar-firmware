// Native tests: MSMP map-pack header and index reader (src/ui/MSMapIndex.*) against a pack written by tools/mappack.py
// (fixture_msmp.h, regenerate with test/fixtures/make_msmp_fixture.py). Tiles are inflated with zlib the way the radio's
// ROM tinfl does (raw deflate) and checked for the I4 layout (left pixel in the high nibble).
#include <unity.h>
#include <cstring>
#include <vector>
#include <zlib.h>
#include "MSMapIndex.h"
#include "fixture_msmp.h"

void setUp() {}
void tearDown() {}

static MSMapIndex::Header H;
static std::vector<uint32_t> idx;

static bool load() {
  if (!MSMapIndex::parseHeader(FIXTURE, FIXTURE_LEN, H)) return false;
  idx.assign(H.count * 3, 0);
  memcpy(idx.data(), FIXTURE + H.index_off, H.count * 12);   // little-endian, as esp_partition_read gives it
  return true;
}

static std::vector<uint8_t> inflate_tile(uint32_t off, uint32_t len) {
  std::vector<uint8_t> out(256 * 256 / 2);
  z_stream z = {};
  inflateInit2(&z, -15);
  z.next_in = (Bytef*)(FIXTURE + off); z.avail_in = len;
  z.next_out = out.data(); z.avail_out = out.size();
  int rc = inflate(&z, Z_FINISH);
  size_t got = out.size() - z.avail_out;
  inflateEnd(&z);
  if (rc != Z_STREAM_END || got != out.size()) out.clear();
  return out;
}

static int pixel(const std::vector<uint8_t>& t, int x, int y) {
  uint8_t v = t[(y * 256 + x) / 2];
  return (x & 1) ? (v & 0x0F) : (v >> 4);
}

void test_header() {
  TEST_ASSERT_TRUE(load());
  TEST_ASSERT_EQUAL(8, H.zmin); TEST_ASSERT_EQUAL(14, H.zmax); TEST_ASSERT_EQUAL(13, H.zdef);
  TEST_ASSERT_EQUAL(4, H.count);
  TEST_ASSERT_EQUAL_UINT32(FIXTURE_LEN, H.total);
  TEST_ASSERT_EQUAL_UINT32(256, H.index_off);
  TEST_ASSERT_EQUAL_UINT32(256 + 4 * 12, H.data_off);
  TEST_ASSERT_EQUAL(40080000, (int)(H.lat * 1e6 + (H.lat > 0 ? 0.5 : -0.5)));   // mappack.py stores int(lat * 1e6)
  TEST_ASSERT_EQUAL(-82950000, (int)(H.lon * 1e6 + (H.lon > 0 ? 0.5 : -0.5)));
  TEST_ASSERT_EQUAL_STRING("Fixture Columbus", H.name);
  TEST_ASSERT_TRUE(MSMapIndex::indexFits(H));
  uint16_t p[16];
  MSMapIndex::palette565(H.palette, p);
  TEST_ASSERT_EQUAL_HEX16(0x08C4, p[0]);    // land 0D1B26
  TEST_ASSERT_EQUAL_HEX16(0xEF9E, p[12]);   // city label E8F1F4 (the UI's text colour)
}

void test_index_sorted_and_found() {
  TEST_ASSERT_TRUE(load());
  for (int i = 1; i < H.count; i++) TEST_ASSERT_TRUE(idx[(i - 1) * 3] < idx[i * 3]);
  struct { int z, x, y; uint32_t empty; } tiles[] = { {12, 1123, 1545, 0}, {8, 70, 96, 1}, {14, 4493, 6180, 0}, {10, 280, 386, 0} };
  for (auto& t : tiles) {
    TEST_ASSERT_TRUE(MSMapIndex::validTile(t.z, t.x, t.y));
    int i = MSMapIndex::find(idx.data(), H.count, MSMapIndex::key(t.z, t.x, t.y));
    TEST_ASSERT_TRUE(i >= 0);
    uint32_t off = idx[i * 3 + 1], len = idx[i * 3 + 2];
    if (t.empty) { TEST_ASSERT_EQUAL_UINT32(0, len); continue; }
    TEST_ASSERT_TRUE(off >= H.data_off && off + len <= H.total);
    std::vector<uint8_t> px = inflate_tile(off, len);
    TEST_ASSERT_EQUAL(32768, (int)px.size());
    if (t.z == 12) { TEST_ASSERT_EQUAL(0, pixel(px, 0, 0)); TEST_ASSERT_EQUAL(1, pixel(px, 16, 0)); TEST_ASSERT_EQUAL(3, pixel(px, 17, 37)); }
    if (t.z == 14) { TEST_ASSERT_EQUAL(7, pixel(px, 5, 5)); TEST_ASSERT_EQUAL(1, pixel(px, 6, 5)); }
    if (t.z == 10) { TEST_ASSERT_EQUAL(15, pixel(px, 255, 3)); TEST_ASSERT_EQUAL(0, pixel(px, 15, 3)); TEST_ASSERT_EQUAL(1, pixel(px, 16, 3)); }
  }
  TEST_ASSERT_EQUAL(-1, MSMapIndex::find(idx.data(), H.count, MSMapIndex::key(12, 1123, 1546)));
  TEST_ASSERT_EQUAL(-1, MSMapIndex::find(idx.data(), H.count, MSMapIndex::key(0, 0, 0)));
  TEST_ASSERT_EQUAL(-1, MSMapIndex::find(idx.data(), H.count, 0xFFFFFFFFu));
}

void test_key_and_bounds() {
  TEST_ASSERT_EQUAL_HEX32(0xC118C609u, MSMapIndex::key(12, 1123, 1545));   // (12 << 28) | (1123 << 14) | 1545, as mappack.py
  TEST_ASSERT_EQUAL_HEX32((12u << 28) | (1123u << 14) | 1545u, MSMapIndex::key(12, 1123, 1545));
  TEST_ASSERT_FALSE(MSMapIndex::validTile(15, 0, 0));
  TEST_ASSERT_FALSE(MSMapIndex::validTile(-1, 0, 0));
  TEST_ASSERT_FALSE(MSMapIndex::validTile(3, 8, 0));
  TEST_ASSERT_FALSE(MSMapIndex::validTile(3, 0, -1));
  TEST_ASSERT_TRUE(MSMapIndex::validTile(0, 0, 0));
  TEST_ASSERT_TRUE(MSMapIndex::validTile(14, 16383, 16383));
}

void test_bad_headers_refused() {
  uint8_t h[256];
  MSMapIndex::Header o;
  memcpy(h, FIXTURE, 256);
  TEST_ASSERT_FALSE(MSMapIndex::parseHeader(h, FIXTURE_LEN - 1, o));   // pack larger than its storage
  memcpy(h, FIXTURE, 256); h[0] = 'X';
  TEST_ASSERT_FALSE(MSMapIndex::parseHeader(h, FIXTURE_LEN, o));
  memcpy(h, FIXTURE, 256); h[4] = 2;                                    // version 2
  TEST_ASSERT_FALSE(MSMapIndex::parseHeader(h, FIXTURE_LEN, o));
  memcpy(h, FIXTURE, 256); h[10] = 0;                                   // unknown tile format
  TEST_ASSERT_FALSE(MSMapIndex::parseHeader(h, FIXTURE_LEN, o));
  memcpy(h, FIXTURE, 256); memset(h + 12, 0, 4);                        // no tiles
  TEST_ASSERT_FALSE(MSMapIndex::parseHeader(h, FIXTURE_LEN, o));
  memcpy(h, FIXTURE, 256); h[12] = 0x41; h[13] = 0x0D; h[14] = 0x03; h[15] = 0;   // 200001 tiles
  TEST_ASSERT_FALSE(MSMapIndex::parseHeader(h, 0xFFFFFFFF, o));
  memcpy(h, FIXTURE, 256); h[12] = 100;                                 // index would run past the pack
  TEST_ASSERT_TRUE(MSMapIndex::parseHeader(h, FIXTURE_LEN, o));
  TEST_ASSERT_FALSE(MSMapIndex::indexFits(o));
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_header);
  RUN_TEST(test_index_sorted_and_found);
  RUN_TEST(test_key_and_bounds);
  RUN_TEST(test_bad_headers_refused);
  return UNITY_END();
}
