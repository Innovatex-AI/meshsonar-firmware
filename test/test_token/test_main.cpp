// Native tests: the broker login token (src/net/MSToken.*), checked against the broker's rules
// (meshsonar-infra stack/broker/README.md "Token claims (M2)", owner-hint.patch) with a real Ed25519 signature.
#include <unity.h>
#include <string>
#include <cstring>
#include "MSToken.h"
#include "../support/json_lite.h"
extern "C" {
#include <ed_25519.h>
}

static unsigned char pub[32], prv[64];
static char key_hex[65];
static const char* OWNER = "0123456789abcdef0123456789ABCDEF0123456789abcdef0123456789ABCDEF";

void setUp() {}
void tearDown() {}

static int build(char* tok, const char* owner, uint32_t iat = 1795000000) {
  char pl[300];
  int n = MSToken::payload(pl, sizeof(pl), key_hex, iat, "0.1.0", owner);
  TEST_ASSERT_GREATER_THAN(0, n);
  int sl = MSToken::signingInput(tok, MSToken::TOKEN_MAX, pl, n);
  TEST_ASSERT_GREATER_THAN(0, sl);
  unsigned char sig[64];
  ed25519_sign(sig, (const unsigned char*)tok, sl, pub, prv);   // what LocalIdentity::sign does on the radio
  int tl = MSToken::finish(tok, MSToken::TOKEN_MAX, sl, sig);
  TEST_ASSERT_GREATER_THAN(0, tl);
  TEST_ASSERT_EQUAL((int)strlen(tok), tl);
  return tl;
}

struct Parts { std::string h, p, s; };
static Parts split(const char* tok) {
  const char* a = strchr(tok, '.'); const char* b = a ? strchr(a + 1, '.') : nullptr;
  TEST_ASSERT_NOT_NULL(a); TEST_ASSERT_NOT_NULL(b);
  TEST_ASSERT_NULL(strchr(b + 1, '.'));
  return { std::string(tok, a - tok), std::string(a + 1, b - a - 1), std::string(b + 1) };
}

static void check_broker_rules(const char* tok, const char* expect_owner) {
  Parts t = split(tok);
  std::string hdr, pl;
  TEST_ASSERT_TRUE(b64url_decode(t.h.data(), t.h.size(), hdr));
  TEST_ASSERT_EQUAL_STRING("{\"alg\":\"Ed25519\",\"typ\":\"JWT\"}", hdr.c_str());
  TEST_ASSERT_TRUE(b64url_decode(t.p.data(), t.p.size(), pl));
  JsonLite j;
  TEST_ASSERT_TRUE_MESSAGE(j.parseObject(pl.data(), pl.size()), pl.c_str());
  const JField* pk = j.get("publicKey"); TEST_ASSERT_NOT_NULL(pk); TEST_ASSERT_EQUAL_CHAR('s', pk->type);
  TEST_ASSERT_EQUAL_STRING(key_hex, pk->str.c_str());
  const JField* aud = j.get("aud"); TEST_ASSERT_NOT_NULL(aud); TEST_ASSERT_EQUAL_CHAR('s', aud->type);
  TEST_ASSERT_EQUAL_STRING("mqtt.meshsonar.com", aud->str.c_str());   // exactly, never an array
  const JField* iat = j.get("iat"); const JField* exp = j.get("exp");
  TEST_ASSERT_NOT_NULL(iat); TEST_ASSERT_NOT_NULL(exp);
  TEST_ASSERT_EQUAL_CHAR('n', iat->type); TEST_ASSERT_EQUAL_CHAR('n', exp->type);
  TEST_ASSERT_NULL(strchr(iat->raw.c_str(), '.')); TEST_ASSERT_NULL(strchr(exp->raw.c_str(), '.'));   // integers
  long long i = atoll(iat->raw.c_str()), e = atoll(exp->raw.c_str());
  TEST_ASSERT_TRUE(e > i);
  TEST_ASSERT_TRUE(e - i <= 25LL * 3600);
  const JField* cl = j.get("client"); TEST_ASSERT_NOT_NULL(cl); TEST_ASSERT_EQUAL_STRING("meshsonar-fw/0.1.0", cl->str.c_str());
  const JField* ow = j.get("owner");
  if (expect_owner) {
    TEST_ASSERT_NOT_NULL(ow); TEST_ASSERT_EQUAL_CHAR('s', ow->type);
    TEST_ASSERT_EQUAL_STRING(expect_owner, ow->str.c_str());
    TEST_ASSERT_EQUAL(64, (int)ow->str.size());   // owner-hint.patch: /^[0-9A-Fa-f]{64}$/, never the observer's own key
    TEST_ASSERT_NOT_EQUAL(0, strcmp(ow->str.c_str(), key_hex));
  } else {
    TEST_ASSERT_NULL(ow);
  }
  TEST_ASSERT_NULL(j.get("email"));   // the firmware never sends an email claim
  // signature: 128 upper-case hex over "header.payload"
  TEST_ASSERT_EQUAL(128, (int)t.s.size());
  unsigned char sig[64];
  for (int k = 0; k < 64; k++) {
    char b[3] = { t.s[2 * k], t.s[2 * k + 1], 0 };
    TEST_ASSERT_TRUE(isxdigit((unsigned char)b[0]) && !islower((unsigned char)b[0]));
    sig[k] = (unsigned char)strtoul(b, nullptr, 16);
  }
  std::string signed_part = t.h + "." + t.p;
  TEST_ASSERT_EQUAL(1, ed25519_verify(sig, (const unsigned char*)signed_part.data(), signed_part.size(), pub));
  std::string tampered = signed_part; tampered[tampered.size() - 2] ^= 1;
  TEST_ASSERT_EQUAL(0, ed25519_verify(sig, (const unsigned char*)tampered.data(), tampered.size(), pub));
}

void test_token_without_owner_matches_broker_rules() {
  char tok[MSToken::TOKEN_MAX];
  build(tok, nullptr);
  check_broker_rules(tok, nullptr);
  build(tok, "");   // "" = not linked
  check_broker_rules(tok, nullptr);
}

void test_token_with_owner_matches_broker_rules() {
  char norm[65];
  TEST_ASSERT_TRUE(MSToken::normalizeKey(OWNER, norm));
  char tok[MSToken::TOKEN_MAX];
  int n = build(tok, norm);
  TEST_ASSERT_TRUE(n < (int)MSToken::TOKEN_MAX);
  TEST_ASSERT_TRUE(n < 1024 - 200);   // fits esp-mqtt's 1024-byte buffer with username and client id in CONNECT
  check_broker_rules(tok, norm);
}

void test_payload_is_byte_identical_to_previous_firmware() {
  // the 0.1.0 firmware built exactly this (snprintf in MSUplink::make_token before the refactor)
  char pl[300];
  int n = MSToken::payload(pl, sizeof(pl), "AB", 1000, "0.1.0", nullptr);
  const char* want = "{\"publicKey\":\"AB\",\"aud\":\"mqtt.meshsonar.com\",\"iat\":1000,\"exp\":86800,\"client\":\"meshsonar-fw/0.1.0\"}";
  TEST_ASSERT_EQUAL_STRING(want, pl);
  TEST_ASSERT_EQUAL((int)strlen(want), n);
}

void test_normalize_key() {
  char out[65];
  TEST_ASSERT_TRUE(MSToken::normalizeKey(OWNER, out));
  TEST_ASSERT_EQUAL_STRING("0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF", out);
  TEST_ASSERT_TRUE(MSToken::normalizeKey("  0123456789abcdef0123456789ABCDEF0123456789abcdef0123456789ABCDEF \r\n", out));
  TEST_ASSERT_FALSE(MSToken::normalizeKey("0123456789abcdef", out));                                           // short
  TEST_ASSERT_FALSE(MSToken::normalizeKey("0123456789abcdef0123456789ABCDEF0123456789abcdef0123456789ABCDEF0", out));   // long
  TEST_ASSERT_FALSE(MSToken::normalizeKey("g123456789abcdef0123456789ABCDEF0123456789abcdef0123456789ABCDEF", out));   // not hex
  TEST_ASSERT_FALSE(MSToken::normalizeKey("0123456789abcdef0123456789ABCDEF 0123456789abcdef0123456789ABCDEF", out)); // space inside
  TEST_ASSERT_FALSE(MSToken::normalizeKey("", out));
  TEST_ASSERT_FALSE(MSToken::normalizeKey(nullptr, out));
}

void test_b64url_known_vectors() {
  char out[16];
  const char* in[] = { "", "f", "fo", "foo", "foob", "fooba", "foobar" };
  const char* want[] = { "", "Zg", "Zm8", "Zm9v", "Zm9vYg", "Zm9vYmE", "Zm9vYmFy" };
  for (int i = 0; i < 7; i++) {
    int n = MSToken::b64url((const uint8_t*)in[i], strlen(in[i]), out);
    TEST_ASSERT_EQUAL_STRING(want[i], out);
    TEST_ASSERT_EQUAL((int)strlen(want[i]), n);
  }
  const uint8_t bin[] = { 0xFB, 0xFF, 0xBF };   // uses the url-safe characters
  MSToken::b64url(bin, 3, out);
  TEST_ASSERT_EQUAL_STRING("-_-_", out);
  std::string hdr = "{\"alg\":\"Ed25519\",\"typ\":\"JWT\"}";
  char h[64]; MSToken::b64url((const uint8_t*)hdr.data(), hdr.size(), h);
  TEST_ASSERT_EQUAL_STRING(MSToken::HEADER_B64, h);
}

void test_buffers_too_small_fail_cleanly() {
  char small[40];
  TEST_ASSERT_EQUAL(-1, MSToken::payload(small, sizeof(small), key_hex, 1, "0.1.0", nullptr));
  char pl[300];
  int n = MSToken::payload(pl, sizeof(pl), key_hex, 1, "0.1.0", nullptr);
  char tok[100];
  TEST_ASSERT_EQUAL(-1, MSToken::signingInput(tok, sizeof(tok), pl, n));
  uint8_t sig[64] = {0};
  TEST_ASSERT_EQUAL(-1, MSToken::finish(tok, 100, 60, sig));
}

void test_payload_for_other_broker() {
  char pl[400];
  int n = MSToken::payloadFor(pl, sizeof(pl), "AB", 1000, "0.4.0", nullptr, "mqtt-us-v1.letsmesh.net", 3300);
  TEST_ASSERT_GREATER_THAN(0, n);
  TEST_ASSERT_NOT_NULL(strstr(pl, "\"aud\":\"mqtt-us-v1.letsmesh.net\""));
  TEST_ASSERT_NOT_NULL(strstr(pl, "\"exp\":4300"));
  char a[400], b[400];   // MeshSonar's own payload is payloadFor with its audience and lifetime
  MSToken::payload(a, sizeof(a), "AB", 1000, "0.4.0", nullptr);
  MSToken::payloadFor(b, sizeof(b), "AB", 1000, "0.4.0", nullptr, MSToken::AUD, MSToken::LIFETIME_S);
  TEST_ASSERT_EQUAL_STRING(a, b);
}

int main(int, char**) {
  unsigned char seed[32];
  for (int i = 0; i < 32; i++) seed[i] = (unsigned char)(i * 7 + 3);
  ed25519_create_keypair(pub, prv, seed);
  MSToken::hexUpper(pub, 32, key_hex);
  UNITY_BEGIN();
  RUN_TEST(test_token_without_owner_matches_broker_rules);
  RUN_TEST(test_token_with_owner_matches_broker_rules);
  RUN_TEST(test_payload_is_byte_identical_to_previous_firmware);
  RUN_TEST(test_normalize_key);
  RUN_TEST(test_b64url_known_vectors);
  RUN_TEST(test_buffers_too_small_fail_cleanly);
  RUN_TEST(test_payload_for_other_broker);
  return UNITY_END();
}
