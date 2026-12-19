#include "unity.h"
#include "usb_address.h"
#include "usb_msos20.h"
#include <stdint.h>
#include <string.h>

void setUp(void) {}
void tearDown(void) {}

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void host_and_device_have_distinct_local_unicast_addresses(void)
{
    uint8_t mac[6] = {0xb8, 0x1f, 0x3f, 0xd0, 0x9c, 0xfc}, host[6];
    usb_address_pair(mac, host);
    TEST_ASSERT_EQUAL(2, mac[0] & 3);
    TEST_ASSERT_EQUAL(2, host[0] & 3);
    TEST_ASSERT_NOT_EQUAL(0, memcmp(mac, host, 6));
}

static void bos_descriptor_advertises_ms_os_20_for_ncm(void)
{
    static const uint8_t bos[] = { USB_DESC_BOS_INIT };
    static const uint8_t expected_uuid[16] = {
        0xDFU, 0x60U, 0xDDU, 0xD8U, 0x89U, 0x45U, 0xC7U, 0x4CU,
        0x9CU, 0xD2U, 0x65U, 0x9DU, 0x9EU, 0x64U, 0x8AU, 0x9FU,
    };

    TEST_ASSERT_EQUAL_HEX16(0x0201U, USB_DESC_BCD_USB_BOS);
    TEST_ASSERT_EQUAL_HEX16(0x4021U, USB_DESC_PID_CDC_NCM);
    TEST_ASSERT_NOT_EQUAL(0x4001U, USB_DESC_PID_CDC_NCM);

    TEST_ASSERT_EQUAL_UINT32(33U, sizeof(bos));
    TEST_ASSERT_EQUAL_UINT32(USB_BOS_TOTAL_LEN, sizeof(bos));
    TEST_ASSERT_EQUAL_UINT8(5U, bos[0]);
    TEST_ASSERT_EQUAL_HEX8(0x0FU, bos[1]);
    TEST_ASSERT_EQUAL_UINT16(sizeof(bos), rd16(bos + 2));
    TEST_ASSERT_EQUAL_UINT8(1U, bos[4]);

    TEST_ASSERT_EQUAL_UINT8(28U, bos[5]);
    TEST_ASSERT_EQUAL_HEX8(0x10U, bos[6]);
    TEST_ASSERT_EQUAL_HEX8(0x05U, bos[7]);
    TEST_ASSERT_EQUAL_HEX8(0x00U, bos[8]);
    TEST_ASSERT_EQUAL_MEMORY(expected_uuid, bos + 9, sizeof(expected_uuid));
    TEST_ASSERT_EQUAL_HEX32(0x06030000UL, rd32(bos + 25));
    TEST_ASSERT_EQUAL_UINT16(USB_MS_OS_20_DESC_LEN, rd16(bos + 29));
    TEST_ASSERT_EQUAL_UINT8(USB_MS_OS_20_VENDOR_CODE, bos[31]);
    TEST_ASSERT_EQUAL_HEX8(0x00U, bos[32]);
}

static void ms_os_20_descriptor_binds_winncm_to_ncm_interface(void)
{
    static const uint8_t msos[] = { USB_DESC_MS_OS_20_INIT(USB_MS_OS_20_NCM_FIRST_ITF) };
    static const uint8_t zeros[8] = {0};

    TEST_ASSERT_EQUAL_UINT32(46U, sizeof(msos));
    TEST_ASSERT_EQUAL_UINT32(USB_MS_OS_20_DESC_LEN, sizeof(msos));

    /* Set Header Descriptor */
    TEST_ASSERT_EQUAL_UINT16(10U, rd16(msos + 0));
    TEST_ASSERT_EQUAL_HEX16(0x0000U, rd16(msos + 2));
    TEST_ASSERT_EQUAL_HEX32(0x06030000UL, rd32(msos + 4));
    TEST_ASSERT_EQUAL_UINT16(sizeof(msos), rd16(msos + 8));

    /* Configuration Subset Header (0-based config index = 0) */
    TEST_ASSERT_EQUAL_UINT16(8U, rd16(msos + 10));
    TEST_ASSERT_EQUAL_HEX16(0x0001U, rd16(msos + 12));
    TEST_ASSERT_EQUAL_UINT8(0U, msos[14]);
    TEST_ASSERT_EQUAL_UINT8(0U, msos[15]);
    TEST_ASSERT_EQUAL_UINT16(sizeof(msos) - 10U, rd16(msos + 16));

    /* Function Subset Header (CDC-NCM starts at interface 2) */
    TEST_ASSERT_EQUAL_UINT16(8U, rd16(msos + 18));
    TEST_ASSERT_EQUAL_HEX16(0x0002U, rd16(msos + 20));
    TEST_ASSERT_EQUAL_UINT8(2U, msos[22]);
    TEST_ASSERT_EQUAL_UINT8(0U, msos[23]);
    TEST_ASSERT_EQUAL_UINT16(sizeof(msos) - 18U, rd16(msos + 24));

    /* Compatible ID Feature Descriptor */
    TEST_ASSERT_EQUAL_UINT16(20U, rd16(msos + 26));
    TEST_ASSERT_EQUAL_HEX16(0x0003U, rd16(msos + 28));
    TEST_ASSERT_EQUAL_MEMORY("WINNCM\0\0", msos + 30, 8);
    TEST_ASSERT_EQUAL_MEMORY(zeros, msos + 38, 8);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(host_and_device_have_distinct_local_unicast_addresses);
    RUN_TEST(bos_descriptor_advertises_ms_os_20_for_ncm);
    RUN_TEST(ms_os_20_descriptor_binds_winncm_to_ncm_interface);
    return UNITY_END();
}
