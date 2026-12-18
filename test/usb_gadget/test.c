#include "unity.h"
#include "usb_address.h"
#include <string.h>

void setUp(void) {}
void tearDown(void) {}

static void host_and_device_have_distinct_local_unicast_addresses(void)
{
    uint8_t mac[6] = {0xb8, 0x1f, 0x3f, 0xd0, 0x9c, 0xfc}, host[6];
    usb_address_pair(mac, host);
    TEST_ASSERT_EQUAL(2, mac[0] & 3);
    TEST_ASSERT_EQUAL(2, host[0] & 3);
    TEST_ASSERT_NOT_EQUAL(0, memcmp(mac, host, 6));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(host_and_device_have_distinct_local_unicast_addresses);
    return UNITY_END();
}
