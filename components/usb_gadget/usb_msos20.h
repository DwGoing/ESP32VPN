#pragma once
#include <stdint.h>

#define USB_DESC_BCD_USB_BOS          0x0201U
// Distinct from esp_tinyusb's default 0x4001 (which omits NCM from its PID map and
// collides with CDC-only / prior Code 28 cached Windows DevNodes). Matches TinyUSB's
// net_lwip_webserver bitmap: CDC (bit 0) | NET (bit 5) = 0x4021.
#define USB_DESC_PID_CDC_NCM          0x4021U

#define USB_MS_OS_20_VENDOR_CODE      0x01U
#define USB_MS_OS_20_DESCRIPTOR_INDEX 0x0007U
// In esp_tinyusb's default CDC+NCM layout (enforced by tusb_conf.h):
// ITF 0..1 = CDC-ACM console, ITF 2..3 = CDC-NCM Ethernet.
#define USB_MS_OS_20_NCM_FIRST_ITF    2U

#define USB_BOS_DESC_LEN              5U
#define USB_BOS_MS_OS_20_CAP_LEN      28U
#define USB_BOS_TOTAL_LEN             (USB_BOS_DESC_LEN + USB_BOS_MS_OS_20_CAP_LEN)

// Set header (10) + Config subset (8) + Function subset (8) + Compatible ID (20) = 46 (0x2E)
#define USB_MS_OS_20_SET_HDR_LEN      0x000AU
#define USB_MS_OS_20_CFG_SUBSET_LEN   0x0008U
#define USB_MS_OS_20_FUNC_SUBSET_LEN  0x0008U
#define USB_MS_OS_20_COMPAT_ID_LEN    0x0014U
#define USB_MS_OS_20_DESC_LEN \
    (USB_MS_OS_20_SET_HDR_LEN + USB_MS_OS_20_CFG_SUBSET_LEN + \
     USB_MS_OS_20_FUNC_SUBSET_LEN + USB_MS_OS_20_COMPAT_ID_LEN)

#define USB_U16_LE(v) (uint8_t)((v) & 0xFFU), (uint8_t)(((v) >> 8) & 0xFFU)
#define USB_U32_LE(v) \
    (uint8_t)((v) & 0xFFU), (uint8_t)(((v) >> 8) & 0xFFU), \
    (uint8_t)(((v) >> 16) & 0xFFU), (uint8_t)(((v) >> 24) & 0xFFU)

// BOS descriptor (33 bytes): 1 capability = Microsoft OS 2.0 Platform Capability
// UUID {D8DD60DF-4589-4CC7-9CD2-659D9E648A9F}, dwWindowsVersion = 0x06030000 (Win 8.1+)
#define USB_DESC_BOS_INIT \
    USB_BOS_DESC_LEN, 0x0FU, USB_U16_LE(USB_BOS_TOTAL_LEN), 1U, \
    USB_BOS_MS_OS_20_CAP_LEN, 0x10U, 0x05U, 0x00U, \
    0xDFU, 0x60U, 0xDDU, 0xD8U, 0x89U, 0x45U, 0xC7U, 0x4CU, \
    0x9CU, 0xD2U, 0x65U, 0x9DU, 0x9EU, 0x64U, 0x8AU, 0x9FU, \
    USB_U32_LE(0x06030000UL), \
    USB_U16_LE(USB_MS_OS_20_DESC_LEN), \
    USB_MS_OS_20_VENDOR_CODE, 0x00U

// Microsoft OS 2.0 descriptor set (46 bytes): binds Compatible ID "WINNCM" to the NCM
// function so Windows 10 (1903+) / 11 auto-load inbox UsbNcm.sys without an INF.
// Note: Windows treats bConfigurationValue in the MS OS 2.0 config subset header as a
// 0-based configuration index (0 = first configuration, even though USB bConfigurationValue is 1).
#define USB_DESC_MS_OS_20_INIT(first_itf) \
    /* Set Header Descriptor (0x0000) */ \
    USB_U16_LE(USB_MS_OS_20_SET_HDR_LEN), USB_U16_LE(0x0000U), \
    USB_U32_LE(0x06030000UL), USB_U16_LE(USB_MS_OS_20_DESC_LEN), \
    /* Configuration Subset Header (0x0001): 0-based config index = 0 */ \
    USB_U16_LE(USB_MS_OS_20_CFG_SUBSET_LEN), USB_U16_LE(0x0001U), \
    0x00U, 0x00U, USB_U16_LE(USB_MS_OS_20_DESC_LEN - USB_MS_OS_20_SET_HDR_LEN), \
    /* Function Subset Header (0x0002): NCM first interface */ \
    USB_U16_LE(USB_MS_OS_20_FUNC_SUBSET_LEN), USB_U16_LE(0x0002U), \
    (uint8_t)(first_itf), 0x00U, \
    USB_U16_LE(USB_MS_OS_20_DESC_LEN - USB_MS_OS_20_SET_HDR_LEN - USB_MS_OS_20_CFG_SUBSET_LEN), \
    /* Compatible ID Feature Descriptor (0x0003): "WINNCM\0\0" + 8 zero sub-compat bytes */ \
    USB_U16_LE(USB_MS_OS_20_COMPAT_ID_LEN), USB_U16_LE(0x0003U), \
    'W', 'I', 'N', 'N', 'C', 'M', 0x00U, 0x00U, \
    0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U
