#include "ss_aead.h"
#include "mbedtls/hkdf.h"
#include "mbedtls/md5.h"
#include "mbedtls/platform_util.h"
#include <string.h>

esp_err_t ss_cipher_parse(const char *name, ss_cipher_t *out)
{
    if (!name || !out) return ESP_ERR_INVALID_ARG;
    if (!strcmp(name, "aes-128-gcm")) *out = SS_AES_128_GCM;
    else if (!strcmp(name, "aes-256-gcm")) *out = SS_AES_256_GCM;
    else if (!strcmp(name, "chacha20-poly1305") ||
             !strcmp(name, "chacha20-ietf-poly1305")) *out = SS_CHACHA20_POLY1305;
    else return ESP_ERR_NOT_SUPPORTED;
    return ESP_OK;
}

size_t ss_key_size(ss_cipher_t c)
{
    if (c == SS_AES_128_GCM) return 16;
    if (c == SS_AES_256_GCM || c == SS_CHACHA20_POLY1305) return 32;
    return 0;
}

void ss_box_free(ss_box_t *b)
{
    if (b->cipher == SS_CHACHA20_POLY1305) mbedtls_chachapoly_free(&b->cha);
    else mbedtls_gcm_free(&b->aes);
    mbedtls_platform_zeroize(b, sizeof(*b));
}

int ss_box_init(ss_box_t *b, ss_cipher_t c, const char *password, const uint8_t *salt)
{
    size_t n = ss_key_size(c);
    if (!n || !password || !*password || !salt) return -1;
    memset(b, 0, sizeof(*b));
    b->cipher = c;
    uint8_t key[32], sub[32];
    const uint8_t info[] = "ss-subkey";
    mbedtls_md5_context md;
    mbedtls_md5_init(&md);
    int err = 0;
    // Legacy Shadowsocks EVP_BytesToKey, followed by per-direction HKDF.
    for (size_t pos = 0; pos < n && !err; pos += 16) {
        err = mbedtls_md5_starts(&md);
        if (!err && pos) err = mbedtls_md5_update(&md, key + pos - 16, 16);
        if (!err) err = mbedtls_md5_update(&md, (const uint8_t *)password, strlen(password));
        if (!err) err = mbedtls_md5_finish(&md, key + pos);
    }
    mbedtls_md5_free(&md);
    if (!err) err = mbedtls_hkdf(mbedtls_md_info_from_type(MBEDTLS_MD_SHA1),
                                  salt, n, key, n, info, sizeof(info)-1, sub, n);
    if (c == SS_CHACHA20_POLY1305) {
        mbedtls_chachapoly_init(&b->cha);
        if (!err) err = mbedtls_chachapoly_setkey(&b->cha, sub);
    } else {
        mbedtls_gcm_init(&b->aes);
        if (!err) err = mbedtls_gcm_setkey(&b->aes, MBEDTLS_CIPHER_ID_AES, sub, n*8);
    }
    mbedtls_platform_zeroize(key, sizeof(key));
    mbedtls_platform_zeroize(sub, sizeof(sub));
    if (err) ss_box_free(b);
    return err;
}

static int record(ss_box_t *b, int encrypt, const uint8_t *in, size_t n, uint8_t *out)
{
    int err;
    if (b->cipher == SS_CHACHA20_POLY1305) {
        err = encrypt ?
            mbedtls_chachapoly_encrypt_and_tag(&b->cha, n, b->nonce, NULL, 0, in, out, out+n) :
            mbedtls_chachapoly_auth_decrypt(&b->cha, n, b->nonce, NULL, 0, in+n, in, out);
    } else {
        err = encrypt ?
            mbedtls_gcm_crypt_and_tag(&b->aes, MBEDTLS_GCM_ENCRYPT, n, b->nonce, 12,
                                      NULL, 0, in, out, SS_TAG, out+n) :
            mbedtls_gcm_auth_decrypt(&b->aes, n, b->nonce, 12, NULL, 0, in+n, SS_TAG, in, out);
    }
    if (err) return -1;
    for (size_t i = 0; i < sizeof(b->nonce); i++)
        if (++b->nonce[i]) return 0;
    return -1;
}

int ss_encode(ss_box_t *b, const uint8_t *src, size_t n, uint8_t *frame)
{
    if (!n || n > SS_MAX) return -1;
    uint8_t len[2] = {n >> 8, n};
    if (record(b, 1, len, 2, frame) || record(b, 1, src, n, frame + SS_HEAD)) return -1;
    return SS_HEAD + n + SS_TAG;
}

int ss_length(ss_box_t *b, const uint8_t *header)
{
    uint8_t len[2];
    if (record(b, 0, header, 2, len)) return -1;
    int n = (len[0] << 8) | len[1];
    return n > 0 && n <= SS_MAX ? n : -1;
}

int ss_decode(ss_box_t *b, const uint8_t *body, size_t n, uint8_t *dst)
{
    if (!n || n > SS_MAX) return -1;
    return record(b, 0, body, n, dst);
}
