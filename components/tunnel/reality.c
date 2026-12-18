// REALITY requires an authenticated legacy_session_id and a non-PKI
// Ed25519 leaf. Stock IDF mbedTLS does not expose either handshake hook.
// Narrow RFC 8446 client: X25519, AES-128-GCM/SHA256, no PSK or 0-RTT.
#include "wire.h"
#include "mbedtls/asn1.h"
#include "mbedtls/gcm.h"
#include "mbedtls/hkdf.h"
#include "mbedtls/sha256.h"
#include <sodium.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define CHECK(x)                                                                                       \
    do {                                                                                               \
        if ((x) != 0) return -1;                                                                       \
    } while (0)
enum { MAX_RECORD = 16384 + 256, MAX_HANDSHAKE = 65536 };
typedef struct {
    mbedtls_gcm_context gcm;
    uint64_t seq;
    uint8_t iv[12];
} traffic_t;

struct reality {
    int fd;
    traffic_t tx, rx;
    size_t pos, end;
    uint8_t plain[MAX_RECORD], record[MAX_RECORD + 5];
};

typedef struct {
    uint8_t secret[32], auth[32], pub[32], sid[32];
    uint8_t client[32], server[32], master[32];
    mbedtls_sha256_context transcript;
    uint8_t messages[MAX_HANDSHAKE];
} handshake_t;

static unsigned be24(const uint8_t *p) { return (p[0] << 16) | be16(p + 1); }
static const mbedtls_md_info_t *sha(void) { return mbedtls_md_info_from_type(MBEDTLS_MD_SHA256); }

int reality_seal(const node_t *n, const uint8_t secret[32], uint32_t now, uint8_t *hello, size_t size,
                 uint8_t auth[32])
{
    uint8_t pub[32], shared[32], id[16] = {1, 8, 0, 0}, sealed[32];
    size_t len;
    if (size < 71 || hello[38] != 32) return -1;
    CHECK(sodium_base642bin(pub, 32, n->public_key, strlen(n->public_key), NULL, &len, NULL,
                            sodium_base64_VARIANT_URLSAFE_NO_PADDING));
    if (len != 32) return -1;
    CHECK(sodium_hex2bin(id + 8, 8, n->short_id, strlen(n->short_id), NULL, &len, NULL));
    put16(id + 4, now >> 16);
    put16(id + 6, now);
    CHECK(crypto_scalarmult_curve25519(shared, secret, pub));
    memset(hello + 39, 0, 32);
    int rc = mbedtls_hkdf(sha(), hello + 6, 20, shared, 32, (const uint8_t *)"REALITY", 7, auth, 32);
    sodium_memzero(shared, sizeof shared);
    CHECK(rc);
    mbedtls_gcm_context g;
    mbedtls_gcm_init(&g);
    rc = mbedtls_gcm_setkey(&g, MBEDTLS_CIPHER_ID_AES, auth, 256);
    if (!rc)
        rc = mbedtls_gcm_crypt_and_tag(&g, MBEDTLS_GCM_ENCRYPT, 16, hello + 26, 12, hello, size, id,
                                       sealed, 16, sealed + 16);
    mbedtls_gcm_free(&g);
    CHECK(rc);
    memcpy(hello + 39, sealed, 32);
    return 0;
}

static int client_hello(reality_t *r, handshake_t *h, const node_t *n)
{
    uint8_t *m = h->messages;
    time_t now = time(NULL);
    size_t k = strlen(n->sni);
    if (!k || now < 1700000000) return -1;
    CHECK(wire_random(NULL, h->secret, 32));
    CHECK(wire_random(NULL, m + 6, 32));
    m[0] = 1;
    put16(m + 4, 0x0303);
    m[38] = 32;
    uint8_t *p = m + 71;
    const uint8_t suites[] = {0, 2, 0x13, 1, 1, 0};
    memcpy(p, suites, sizeof suites);
    p += sizeof suites;
    uint8_t *ext = p;
    p += 2;
    put16(p, 0);
    put16(p + 2, k + 5);
    put16(p + 4, k + 3);
    p[6] = 0;
    put16(p + 7, k);
    memcpy(p + 9, n->sni, k);
    p += 9 + k;
    const uint8_t params[] = {
        0, 10, 0, 4, 0, 2, 0, 29, 0, 13, 0, 10, 0, 8, 4, 3, 8, 4, 8, 7, 4, 1, 0, 43, 0, 3, 2, 3, 4,
    };
    memcpy(p, params, sizeof params);
    p += sizeof params;
    if (!strcmp(n->fingerprint, "chrome")) {
        const uint8_t alpn[] = {0, 16,  0,   14,  0,   12,  2,   'h', '2',
                                8, 'h', 't', 't', 'p', '/', '1', '.', '1'};
        memcpy(p, alpn, sizeof alpn);
        p += sizeof alpn;
    }
    const uint8_t key[] = {0, 51, 0, 38, 0, 36, 0, 29, 0, 32};
    memcpy(p, key, sizeof key);
    p += sizeof key;
    CHECK(crypto_scalarmult_curve25519_base(p, h->secret));
    p += 32;
    put16(ext, p - ext - 2);
    put16(m + 2, p - m - 4);
    CHECK(reality_seal(n, h->secret, (uint32_t)now, m, p - m, h->auth));
    memcpy(h->sid, m + 39, 32);
    CHECK(mbedtls_sha256_update(&h->transcript, m, p - m));
    uint8_t header[5] = {22, 3, 1};
    put16(header + 3, p - m);
    CHECK(wire_send(r->fd, header, 5));
    return wire_send(r->fd, m, p - m);
}

static int digest(handshake_t *h, uint8_t out[32])
{
    mbedtls_sha256_context tmp;
    mbedtls_sha256_init(&tmp);
    mbedtls_sha256_clone(&tmp, &h->transcript);
    int rc = mbedtls_sha256_finish(&tmp, out);
    mbedtls_sha256_free(&tmp);
    return rc;
}

static int expand(const uint8_t *secret, const char *label, const uint8_t *hash, uint8_t *out, size_t n)
{
    uint8_t info[80];
    size_t l = strlen(label);
    if (l > 32) return -1;
    put16(info, n);
    info[2] = 6 + l;
    memcpy(info + 3, "tls13 ", 6);
    memcpy(info + 9, label, l);
    info[9 + l] = hash ? 32 : 0;
    if (hash) memcpy(info + 10 + l, hash, 32);
    return mbedtls_hkdf_expand(sha(), secret, 32, info, 10 + l + (hash ? 32 : 0), out, n);
}

static int keys(traffic_t *t, const uint8_t *secret)
{
    uint8_t key[16];
    t->seq = 0;
    CHECK(expand(secret, "iv", NULL, t->iv, 12));
    CHECK(expand(secret, "key", NULL, key, 16));
    // IDF 5.5's partial hardware GCM path caches the GHASH table from
    // its first start. Reinitialize when switching from handshake to app keys.
    mbedtls_gcm_free(&t->gcm);
    mbedtls_gcm_init(&t->gcm);
    int rc = mbedtls_gcm_setkey(&t->gcm, MBEDTLS_CIPHER_ID_AES, key, 128);
    sodium_memzero(key, sizeof key);
    return rc;
}

static int server_hello(handshake_t *h, uint8_t *m, size_t len)
{
    if (len < 78 || m[0] != 2 || be24(m + 1) != len - 4 || be16(m + 4) != 0x0303 || m[38] != 32 ||
        memcmp(m + 39, h->sid, 32) || be16(m + 71) != 0x1301 || m[73] || be16(m + 74) != len - 76)
        return -1;
    bool version = false;
    uint8_t *pub = NULL;
    for (size_t i = 76; i < len;) {
        if (len - i < 4) return -1;
        unsigned typ = be16(m + i), k = be16(m + i + 2);
        i += 4;
        if (k > len - i) return -1;
        if (typ == 43 && !version && k == 2 && be16(m + i) == 0x0304)
            version = true;
        else if (typ == 51 && !pub && k == 36 && be16(m + i) == 29 && be16(m + i + 2) == 32)
            pub = m + i + 4;
        else
            return -1;
        i += k;
    }
    if (!version || !pub) return -1;
    uint8_t shared[32], zeros[32] = {0}, empty[32], hash[32], prk[32], derived[32];
    CHECK(crypto_scalarmult_curve25519(shared, h->secret, pub));
    CHECK(mbedtls_sha256_update(&h->transcript, m, len));
    CHECK(digest(h, hash));
    CHECK(mbedtls_sha256(zeros, 0, empty, 0));
    CHECK(mbedtls_hkdf_extract(sha(), zeros, 32, zeros, 32, prk));
    CHECK(expand(prk, "derived", empty, derived, 32));
    CHECK(mbedtls_hkdf_extract(sha(), derived, 32, shared, 32, prk));
    CHECK(expand(prk, "c hs traffic", hash, h->client, 32));
    CHECK(expand(prk, "s hs traffic", hash, h->server, 32));
    CHECK(expand(prk, "derived", empty, derived, 32));
    CHECK(mbedtls_hkdf_extract(sha(), derived, 32, zeros, 32, h->master));
    sodium_memzero(prk, 32);
    sodium_memzero(derived, 32);
    sodium_memzero(shared, 32);
    return 0;
}

static int nonce(traffic_t *t, uint8_t iv[12])
{
    if (t->seq >= ((uint64_t)1 << 24)) return -1;
    memcpy(iv, t->iv, 12);
    uint64_t v = t->seq++;
    for (int i = 11; i >= 4; i--, v >>= 8)
        iv[i] ^= v;
    return 0;
}

static int send_record(reality_t *r, uint8_t type, const uint8_t *data, size_t n)
{
    uint8_t iv[12], *p = r->record;
    if (n > 16384) return -1;
    CHECK(nonce(&r->tx, iv));
    p[0] = 23;
    put16(p + 1, 0x0303);
    put16(p + 3, n + 17);
    memcpy(p + 5, data, n);
    p[5 + n] = type;
    CHECK(mbedtls_gcm_crypt_and_tag(&r->tx.gcm, MBEDTLS_GCM_ENCRYPT, n + 1, iv, 12, p, 5, p + 5, p + 5,
                                    16, p + 6 + n));
    return wire_send(r->fd, p, n + 22);
}

static int receive(reality_t *r, bool handshake)
{
    uint8_t iv[12], *p = r->record;
    for (;;) {
        CHECK(wire_recv(r->fd, p, 5));
        size_t n = be16(p + 3);
        if (be16(p + 1) != 0x0303 || n > MAX_RECORD || !n) return -1;
        CHECK(wire_recv(r->fd, p + 5, n));
        if (handshake && p[0] == 20 && n == 1 && p[5] == 1) continue;
        if (p[0] != 23 || n < 17) return -1;
        CHECK(nonce(&r->rx, iv));
        n -= 16;
        CHECK(mbedtls_gcm_auth_decrypt(&r->rx.gcm, n, iv, 12, p, 5, p + 5 + n, 16, p + 5, r->plain));
        while (n && !r->plain[n - 1])
            n--;
        if (!n || n > 16385) return -1;
        r->pos = 0;
        r->end = n - 1;
        return r->plain[n - 1];
    }
}

// Authenticate the leaf public key with the REALITY MAC, then require
// CertificateVerify over the transcript. Both checks are mandatory.
static int leaf(handshake_t *h, uint8_t *p, size_t n)
{
    if (n < 9 || p[0] || be24(p + 1) != n - 4 || be24(p + 4) > n - 9) return -1;
    size_t len = be24(p + 4);
    p += 7;
    const uint8_t *end = p + len;
    const int seq = MBEDTLS_ASN1_CONSTRUCTED | MBEDTLS_ASN1_SEQUENCE;
    CHECK(mbedtls_asn1_get_tag(&p, end, &len, seq));
    if (p + len != end) return -1;
    CHECK(mbedtls_asn1_get_tag(&p, end, &len, seq));
    const uint8_t *tbs = p + len;
    if (p < tbs && *p == 0xa0) {
        CHECK(mbedtls_asn1_get_tag(&p, tbs, &len, 0xa0));
        p += len;
    }
    for (int i = 0; i < 5; i++) {
        CHECK(mbedtls_asn1_get_tag(&p, tbs, &len, i ? seq : MBEDTLS_ASN1_INTEGER));
        p += len;
    }
    const uint8_t ed25519[] = {0x30, 0x2a, 0x30, 5, 6, 3, 0x2b, 0x65, 0x70, 3, 0x21, 0};
    if (tbs - p < 44 || memcmp(p, ed25519, sizeof ed25519)) return -1;
    memcpy(h->pub, p + sizeof ed25519, 32);
    p = (uint8_t *)tbs;
    CHECK(mbedtls_asn1_get_tag(&p, end, &len, seq));
    p += len;
    CHECK(mbedtls_asn1_get_tag(&p, end, &len, MBEDTLS_ASN1_BIT_STRING));
    if (len != 65 || p + len != end || *p) return -1;
    uint8_t mac[64];
    CHECK(mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA512), h->auth, 32, h->pub, 32, mac));
    return sodium_memcmp(mac, p + 1, 64);
}

static int verify_signature(handshake_t *h, const uint8_t *p, size_t len)
{
    if (len != 68 || be16(p) != 0x0807 || be16(p + 2) != 64) return -1;
    static const char label[] = "TLS 1.3, server CertificateVerify";
    uint8_t msg[64 + sizeof label + 32];
    memset(msg, 32, 64);
    memcpy(msg + 64, label, sizeof label);
    CHECK(digest(h, msg + 64 + sizeof label));
    return crypto_sign_verify_detached(p + 4, msg, sizeof msg, h->pub);
}

static int finished(handshake_t *h, const uint8_t secret[32], uint8_t out[32])
{
    uint8_t hash[32], fk[32];
    CHECK(digest(h, hash));
    CHECK(expand(secret, "finished", NULL, fk, 32));
    int rc = mbedtls_md_hmac(sha(), fk, 32, hash, 32, out);
    sodium_memzero(fk, 32);
    return rc;
}

static int negotiate(reality_t *r, handshake_t *h, const node_t *node)
{
    CHECK(mbedtls_sha256_starts(&h->transcript, 0));
    CHECK(client_hello(r, h, node));
    uint8_t header[5], *m = h->messages;
    CHECK(wire_recv(r->fd, header, 5));
    size_t len = be16(header + 3);
    if (header[0] != 22 || be16(header + 1) != 0x0303 || len > 16384) return -1;
    CHECK(wire_recv(r->fd, m, len));
    CHECK(server_hello(h, m, len));
    CHECK(keys(&r->tx, h->client));
    CHECK(keys(&r->rx, h->server));
    size_t used = 0;
    static const uint8_t order[] = {8, 11, 15, 20};
    unsigned step = 0;
    while (step < sizeof order) {
        if (receive(r, true) != 22 || r->end > MAX_HANDSHAKE - used) return -1;
        memcpy(m + used, r->plain, r->end);
        used += r->end;
        while (used >= 4) {
            size_t n = be24(m + 1);
            if (step >= sizeof order || m[0] != order[step] || n > MAX_HANDSHAKE - 4) return -1;
            if (used < n + 4) break;
            switch (m[0]) {
            case 8:
                if (n < 2 || be16(m + 4) != n - 2) return -1;
                break;
            case 11:
                CHECK(leaf(h, m + 4, n));
                break;
            case 15:
                CHECK(verify_signature(h, m + 4, n));
                break;
            case 20: {
                uint8_t expected[32];
                CHECK(finished(h, h->server, expected));
                if (n != 32 || sodium_memcmp(m + 4, expected, 32)) return -1;
                break;
            }
            }
            CHECK(mbedtls_sha256_update(&h->transcript, m, n + 4));
            step++;
            used -= n + 4;
            memmove(m, m + n + 4, used);
        }
    }
    if (used) return -1;
    r->pos = r->end = 0;
    uint8_t reply[36] = {20, 0, 0, 32}, hash[32];
    CHECK(finished(h, h->client, reply + 4));
    CHECK(send_record(r, 22, reply, sizeof reply));
    CHECK(digest(h, hash));
    CHECK(expand(h->master, "c ap traffic", hash, h->client, 32));
    CHECK(expand(h->master, "s ap traffic", hash, h->server, 32));
    CHECK(keys(&r->tx, h->client));
    CHECK(keys(&r->rx, h->server));
    return 0;
}

int reality_open(tunnel_t *t, const node_t *node)
{
    reality_t *r = t->reality = calloc(1, sizeof *r);
    if (!r) return -1;
    r->fd = t->fd;
    mbedtls_gcm_init(&r->tx.gcm);
    mbedtls_gcm_init(&r->rx.gcm);
    handshake_t *h = calloc(1, sizeof *h);
    if (!h) return -1;
    mbedtls_sha256_init(&h->transcript);
    int rc = negotiate(r, h, node);
    mbedtls_sha256_free(&h->transcript);
    sodium_memzero(h, sizeof *h);
    free(h);
    return rc;
}

void reality_free(reality_t *r)
{
    if (!r) return;
    mbedtls_gcm_free(&r->tx.gcm);
    mbedtls_gcm_free(&r->rx.gcm);
    sodium_memzero(r, sizeof *r);
    free(r);
}

int reality_write(reality_t *r, const uint8_t *p, size_t n)
{
    while (n) {
        size_t k = n < 16384 ? n : 16384;
        CHECK(send_record(r, 23, p, k));
        n -= k;
        p += k;
    }
    return 0;
}

bool reality_pending(const reality_t *r) { return r->pos < r->end; }

int reality_read(reality_t *r, uint8_t *p, size_t n)
{
    while (!reality_pending(r)) {
        int typ = receive(r, false);
        if (typ == 22 && r->end >= 4 && r->plain[0] == 4) {
            r->pos = r->end; // No ticket resumption.
            continue;
        }
        if (typ == 21 && r->end == 2 && r->plain[1] == 0) return 0;
        if (typ != 23) return -1;
    }
    if (n > r->end - r->pos) n = r->end - r->pos;
    memcpy(p, r->plain + r->pos, n);
    r->pos += n;
    return (int)n;
}
