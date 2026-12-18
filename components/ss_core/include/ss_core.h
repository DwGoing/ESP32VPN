#pragma once
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include "esp_err.h"

typedef enum {
    SS_AES_128_GCM, SS_AES_256_GCM, SS_CHACHA20_POLY1305, SS_2022_RESERVED
} ss_cipher_t;

typedef struct {
    const char *host;
    uint16_t port;
    const char *password;
    ss_cipher_t cipher;
} ss_cfg_t;

typedef struct ss_stream ss_stream_t;
esp_err_t ss_cipher_parse(const char *name, ss_cipher_t *out);
// Send the SOCKS destination (ATYP through port) first. One reader and one writer.
esp_err_t ss_stream_open(const ss_cfg_t *cfg, ss_stream_t **out);
int ss_stream_fd(const ss_stream_t *s);
size_t ss_stream_pending(const ss_stream_t *s);
ssize_t ss_stream_read(ss_stream_t *s, void *dst, size_t size);
ssize_t ss_stream_write(ss_stream_t *s, const void *src, size_t size);
void ss_stream_close(ss_stream_t *s);
