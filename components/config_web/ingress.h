#pragma once
#include <stdbool.h>
#include <stdint.h>

// Both addresses and masks are in network byte order. Only the local LAN may
// reach the unauthenticated services. The setup AP only serves the web portal.
static inline bool gateway_accepts(uint32_t local, uint32_t peer, uint32_t usb,
                                   uint32_t host, uint32_t sta, uint32_t mask,
                                   uint32_t portal, bool setup_web)
{
    if (local == usb) return peer == host;
    if (local == portal && setup_web) return true;
    return sta && mask && local == sta && (peer & mask) == (sta & mask);
}
