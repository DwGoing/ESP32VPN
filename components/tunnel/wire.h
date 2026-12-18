#pragma once
#include "tunnel.h"
#include "mbedtls/ssl.h"

typedef struct reality reality_t;
struct tunnel {
    int fd;
    ss_stream_t *ss;
    node_type_t type;
    mbedtls_ssl_context *ssl;
    mbedtls_ssl_config config;
#ifndef ESP_PLATFORM
    mbedtls_x509_crt ca;
#endif
    reality_t *reality;
    uint8_t id[16], command;
    bool response, vision, first_block, direct;
    size_t left, padding;
    unsigned packet;
};

static inline unsigned be16(const uint8_t *p) { return (p[0] << 8) | p[1]; }
static inline void put16(uint8_t *p, unsigned n)
{
    p[0] = n >> 8;
    p[1] = n;
}
int wire_random(void *, unsigned char *, size_t);
int wire_send(int, const uint8_t *, size_t);
int wire_recv(int, uint8_t *, size_t);
int wire_write(tunnel_t *, const void *, size_t);
int wire_read(tunnel_t *, void *, size_t);
int wire_take(tunnel_t *, void *, size_t);
int wire_skip(tunnel_t *, size_t);
bool wire_destination(const uint8_t *, size_t);

int reality_open(tunnel_t *, const node_t *);
void reality_free(reality_t *);
int reality_write(reality_t *, const uint8_t *, size_t);
int reality_read(reality_t *, uint8_t *, size_t);
bool reality_pending(const reality_t *);
int vless_header(const node_t *, const uint8_t *, size_t, uint8_t out[320]);
int vless_start(tunnel_t *, const node_t *, const uint8_t *, size_t);
int vless_read(tunnel_t *, void *, size_t);

int reality_seal(const node_t *, const uint8_t secret[32], uint32_t now, uint8_t *hello, size_t size,
                 uint8_t auth[32]);

int anytls_start(tunnel_t *, const char *, const uint8_t *, size_t);
int anytls_read(tunnel_t *, void *, size_t);
int anytls_write(tunnel_t *, const uint8_t *, size_t);
