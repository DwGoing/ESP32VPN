#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

enum { PROXY_REPLAY_MAX = 2048 };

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
