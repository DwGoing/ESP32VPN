#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

typedef struct {
    bool socks;
    char host[256];
    uint16_t port;
    uint8_t address[259];
    size_t length;
} proxy_target_t;

int proxy_send(int fd, const void *data, size_t size);
int proxy_handshake(int fd, proxy_target_t *t);
int proxy_reply(int fd, bool socks, bool ok);
