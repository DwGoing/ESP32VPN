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
