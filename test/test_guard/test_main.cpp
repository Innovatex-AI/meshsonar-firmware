// The data guard's decisions (src/board/MSGuardCore): what happens to the data of a radio that comes from other firmware.
#include <unity.h>
#include <string.h>
#include <vector>
#include <ed_25519.h>
#include "MSGuardCore.h"
using namespace MSGuardCore;
void setUp() { } void tearDown() { }

static uint8_t pub[32], prv[64];
static void make_key(uint8_t s) { uint8_t seed[32]; memset(seed, s, 32); ed25519_create_keypair(pub, prv, seed); }

void test_storage() {
  TEST_ASSERT_EQUAL(STORE_OK, storage(true, false));
  TEST_ASSERT_EQUAL(STORE_FORMAT_EMPTY, storage(false, true));
  TEST_ASSERT_EQUAL(STORE_STOP, storage(false, false));   // never formatted without the owner's word
  std::vector<uint8_t> b(4096, 0xFF);
  TEST_ASSERT_TRUE(isBlank(b.data(), b.size()));
  b[4095] = 0xFE; TEST_ASSERT_FALSE(isBlank(b.data(), b.size()));
}
void test_identity_choice() {
  for (int m = 0; m < 16; m++) {
    bool flash = m & 1, radio = m & 2, card = m & 4, data = m & 8;
    IdAction want = flash ? ID_KEEP : radio ? ID_RESTORE : card ? ID_ASK_CARD : data ? ID_ASK_NEW : ID_NEW;
    TEST_ASSERT_EQUAL(want, identity(flash, radio, card, data));
  }
}
static void check_layout(const std::vector<uint8_t>& in) {
  uint8_t out[ID_LEN];
  TEST_ASSERT_TRUE(identityFrom(in.data(), in.size(), out));
  TEST_ASSERT_EQUAL_MEMORY(pub, out, 32); TEST_ASSERT_EQUAL_MEMORY(prv, out + 32, 64);
}
void test_identity_layouts() {
  make_key(7);
  std::vector<uint8_t> a(pub, pub + 32); a.insert(a.end(), prv, prv + 64); check_layout(a);
  std::vector<uint8_t> named = a; named.insert(named.end(), 32, 'n'); check_layout(named);   // MeshCore may add a name
  std::vector<uint8_t> b(prv, prv + 64); b.insert(b.end(), pub, pub + 32); check_layout(b);
  std::vector<uint8_t> c(11, 1); c.insert(c.end(), b.begin(), b.end()); check_layout(c);
}
void test_identity_refused() {
  make_key(9); uint8_t out[ID_LEN];
  std::vector<uint8_t> a(pub, pub + 32); a.insert(a.end(), prv, prv + 64);
  for (size_t n = 0; n < ID_LEN; n++) TEST_ASSERT_FALSE(identityFrom(a.data(), n, out));   // cut short
  a[3] ^= 1; TEST_ASSERT_FALSE(identityFrom(a.data(), a.size(), out));                      // the keys are not a pair
  std::vector<uint8_t> z(200, 0); TEST_ASSERT_FALSE(identityFrom(z.data(), z.size(), out));
  std::vector<uint8_t> f(200, 0xFF); TEST_ASSERT_FALSE(identityFrom(f.data(), f.size(), out));
}
void test_card_lists() {
  TEST_ASSERT_TRUE(takeFromCard(true, true, 0, 12));
  TEST_ASSERT_TRUE(takeFromCard(true, true, 3, 12));
  TEST_ASSERT_FALSE(takeFromCard(true, true, 12, 12));
  TEST_ASSERT_FALSE(takeFromCard(true, true, 0, 0));
  TEST_ASSERT_FALSE(takeFromCard(true, false, 0, 12));    // another radio's card
  TEST_ASSERT_FALSE(takeFromCard(false, true, 3, 12));    // later starts: contacts the owner deleted stay deleted
}
static std::vector<uint8_t> contacts(size_t n, bool (*fav)(size_t), uint32_t (*t)(size_t)) {
  std::vector<uint8_t> v(n * CONTACT_LEN, 0);
  for (size_t i = 0; i < n; i++) { uint8_t* c = &v[i * CONTACT_LEN]; uint32_t k = i, m = t(i); memcpy(c, &k, 4); c[65] = fav(i) ? 1 : 0; memcpy(c + 140, &m, 4); }
  return v;
}
static uint32_t no(const std::vector<uint8_t>& v, size_t i) { uint32_t k; memcpy(&k, &v[i * CONTACT_LEN], 4); return k; }
void test_trim() {
  auto v = contacts(350, [](size_t) { return false; }, [](size_t i) { return (uint32_t)i; }); auto w = v;
  TEST_ASSERT_EQUAL(350, trimContacts(v.data(), 350, 350)); TEST_ASSERT_TRUE(v == w);   // it fits: nothing moves
  TEST_ASSERT_EQUAL(0, trimContacts(v.data(), 0, 350));
  v = contacts(1000, [](size_t i) { return i < 10; }, [](size_t i) { return (uint32_t)i; });   // the oldest ten are favorites
  TEST_ASSERT_EQUAL(350, trimContacts(v.data(), 1000, 350));
  for (size_t i = 0; i < 10; i++) TEST_ASSERT_EQUAL(i, no(v, i));
  for (size_t i = 10; i < 350; i++) TEST_ASSERT_EQUAL(650 + i, no(v, i));
  v = contacts(400, [](size_t) { return true; }, [](size_t) { return 5u; });              // all the same: the first ones
  TEST_ASSERT_EQUAL(350, trimContacts(v.data(), 400, 350));
  for (size_t i = 0; i < 350; i++) TEST_ASSERT_EQUAL(i, no(v, i));
}
void test_settings() {
  TEST_ASSERT_TRUE(setOldPrefsAside(true, true, true, true));
  TEST_ASSERT_FALSE(setOldPrefsAside(false, true, true, true));
  TEST_ASSERT_FALSE(setOldPrefsAside(true, false, true, true));   // stock MeshCore: /prefs.json is the newer one
  TEST_ASSERT_FALSE(setOldPrefsAside(true, true, true, false));
}
int main() {
  UNITY_BEGIN();
  RUN_TEST(test_storage); RUN_TEST(test_identity_choice); RUN_TEST(test_identity_layouts); RUN_TEST(test_identity_refused);
  RUN_TEST(test_card_lists); RUN_TEST(test_trim); RUN_TEST(test_settings);
  return UNITY_END();
}
