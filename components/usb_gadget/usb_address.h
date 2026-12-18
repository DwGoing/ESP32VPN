#pragma once
#include <stdint.h>
#include <string.h>

static inline void usb_address_pair(uint8_t device[6], uint8_t host[6])
{
    device[0] = (device[0] & 0xfc) | 2;
    memcpy(host, device, 6);
    host[5] ^= 1;
}
