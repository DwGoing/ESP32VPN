#pragma once
#include "ss_core.h"
#include "mbedtls/gcm.h"
#include "mbedtls/chachapoly.h"

#define SS_MAX 0x3fff
#define SS_HEAD 18
#define SS_TAG 16

typedef struct {
    ss_cipher_t cipher;
    uint8_t nonce[12];
    union {
        mbedtls_gcm_context aes;
        mbedtls_chachapoly_context cha;
    };
} ss_box_t;

size_t ss_key_size(ss_cipher_t cipher);
int ss_box_init(ss_box_t *b, ss_cipher_t cipher, const char *password, const uint8_t *salt);
void ss_box_free(ss_box_t *b);
int ss_encode(ss_box_t *b, const uint8_t *src, size_t n, uint8_t *frame);
int ss_length(ss_box_t *b, const uint8_t *header);
int ss_decode(ss_box_t *b, const uint8_t *body, size_t n, uint8_t *dst);
