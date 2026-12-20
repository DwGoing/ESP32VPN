#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

enum { PROXY_REPLAY_MAX = 2048, PROXY_RELAY_YIELD_MS = 3000 };

// Only yield an idle worker to a queued client after a response.
static inline bool proxy_relay_can_yield(int64_t idle_us, bool answered)
{
    return answered && idle_us >= PROXY_RELAY_YIELD_MS * 1000;
}

static inline bool proxy_relay_expired(int64_t idle_us)
{
    return idle_us >= 15000000;
}

// Saturate so even multi-GiB transfers cross the threshold only once.
static inline bool proxy_upload_crossed(size_t *sent, size_t chunk, bool via_wifi)
{
    const size_t threshold = 32 * 1024;
    if (*sent >= threshold) return false;
    if (chunk < threshold - *sent) {
        *sent += chunk;
        return false;
    }
    *sent = threshold;
    return via_wifi;
}

// A preconnect can close from either end without exchanging application data.
static inline bool proxy_result_known(size_t uploaded, int first_read)
{
    return uploaded != 0 || first_read > 0;
}

static inline size_t proxy_upload_credit(size_t available, size_t initial, size_t mss)
{
    size_t target = 12 * mss;
    return initial < target && available <= initial ? available + (target - initial) : available;
}

typedef struct {
    bool socks;
    bool http_plain;
    char host[256];
    uint16_t port;
    uint8_t address[259];
    size_t length;
    uint8_t replay[PROXY_REPLAY_MAX];
    size_t replay_len;
} proxy_target_t;

int proxy_send(int fd, const void *data, size_t size);
int proxy_handshake(int fd, proxy_target_t *t);
int proxy_reply(int fd, bool socks, bool ok);
