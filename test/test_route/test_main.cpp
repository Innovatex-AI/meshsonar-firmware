// Native tests: reply routing between companion links (src/net/MSRoute.h).
#include <unity.h>
#include "MSRoute.h"

static int A, B, C;   // three links: touch UI tap, Bluetooth app, Wi-Fi app
void setUp() { MSRoute::st() = MSRoute::St(); }
void tearDown() {}
static bool to(const void* who, uint8_t code) { uint8_t f[1] = { code }; return MSRoute::deliver(who, f); }

void test_push_goes_everywhere() {
  MSRoute::onCommand(&A, 10);
  TEST_ASSERT_TRUE(to(&A, 0x83)); TEST_ASSERT_TRUE(to(&B, 0x83)); TEST_ASSERT_TRUE(to(&C, 0x88));
}
void test_reply_only_to_the_asker() {
  MSRoute::onCommand(&B, 2);                  // Bluetooth app sends a message
  TEST_ASSERT_TRUE(to(&B, 6)); TEST_ASSERT_FALSE(to(&A, 6)); TEST_ASSERT_FALSE(to(&C, 6));   // RESP_CODE_SENT
  MSRoute::onCommand(&A, 3);                  // then the UI
  TEST_ASSERT_TRUE(to(&A, 0)); TEST_ASSERT_FALSE(to(&B, 0));
}
void test_nothing_asked_yet_goes_everywhere() { TEST_ASSERT_TRUE(to(&A, 0)); TEST_ASSERT_TRUE(to(&B, 0)); }
void test_contact_sync_stays_with_its_link() {
  MSRoute::onCommand(&C, MSRoute::CMD_GET_CONTACTS);   // Wi-Fi app syncs contacts
  TEST_ASSERT_TRUE(to(&C, 2)); TEST_ASSERT_FALSE(to(&B, 2));
  MSRoute::onCommand(&A, 56);                          // the UI asks for stats mid-sync
  TEST_ASSERT_TRUE(to(&A, 24)); TEST_ASSERT_FALSE(to(&C, 24));   // its reply goes to the UI
  TEST_ASSERT_TRUE(to(&C, 3)); TEST_ASSERT_FALSE(to(&A, 3));     // contacts keep going to the Wi-Fi app
  TEST_ASSERT_TRUE(to(&C, 4)); TEST_ASSERT_FALSE(to(&A, 4)); TEST_ASSERT_FALSE(to(&B, 4));   // END too
  MSRoute::onCommand(&B, MSRoute::CMD_GET_CONTACTS);   // a new sync by Bluetooth
  TEST_ASSERT_TRUE(to(&B, 2)); TEST_ASSERT_FALSE(to(&C, 2));
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_push_goes_everywhere);
  RUN_TEST(test_reply_only_to_the_asker);
  RUN_TEST(test_nothing_asked_yet_goes_everywhere);
  RUN_TEST(test_contact_sync_stays_with_its_link);
  return UNITY_END();
}
