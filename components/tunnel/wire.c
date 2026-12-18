#include "wire.h"
#include "stream_io.h"
#include <errno.h>
#include <netdb.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <sodium.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#ifdef ESP_PLATFORM
#include "esp_crt_bundle.h"
#include "esp_random.h"
#endif

bool wire_destination(const uint8_t *p, size_t n)
{
    if (!p || n < 5 || !be16(p + n - 2)) return false;
    return (p[0] == 1 && n == 7) || (p[0] == 4 && n == 19) ||
           (p[0] == 3 && p[1] && n == (size_t)p[1] + 4);
}

int wire_random(void *ctx, unsigned char *p, size_t n)
{
    (void)ctx;
#ifdef ESP_PLATFORM
    esp_fill_random(p, n);
#else
    randombytes_buf(p, n);
#endif
    return 0;
}

int wire_send(int fd, const uint8_t *p, size_t n)
{
    while (n) {
        ssize_t k = stream_send(fd, p, n);
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) return -1;
        n -= k;
        p += k;
    }
    return 0;
}

int wire_recv(int fd, uint8_t *p, size_t n)
{
    while (n) {
        ssize_t k = stream_recv(fd, p, n);
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) return -1;
        n -= k;
        p += k;
    }
    return 0;
}

static int send_tls(void *ctx, const unsigned char *p, size_t n)
{
    return wire_send(*(int *)ctx, p, n) ? MBEDTLS_ERR_SSL_INTERNAL_ERROR : (int)n;
}

static int recv_tls(void *ctx, unsigned char *p, size_t n)
{
    ssize_t k;
    do
        k = stream_recv(*(int *)ctx, p, n);
    while (k < 0 && errno == EINTR);
    return k < 0 ? MBEDTLS_ERR_SSL_INTERNAL_ERROR : (int)k;
}

static struct {
    pthread_mutex_t lock;
    char host[256], sni[256], fingerprint[32];
    uint16_t port;
    bool insecure;
    mbedtls_ssl_session *session;
} tls_cache = {.lock = PTHREAD_MUTEX_INITIALIZER};

static bool tls_cache_match(const node_t *node, const char *sni)
{
    return tls_cache.session && tls_cache.port == node->port && tls_cache.insecure == node->insecure &&
           !strcmp(tls_cache.host, node->host) && !strcmp(tls_cache.sni, sni) &&
           !strcmp(tls_cache.fingerprint, node->fingerprint);
}

static void tls_cache_replace(mbedtls_ssl_session *next)
{
    if (tls_cache.session) {
        mbedtls_ssl_session_free(tls_cache.session);
        free(tls_cache.session);
    }
    tls_cache.session = next;
}

static int tls_open(tunnel_t *t, const node_t *node)
{
    t->ssl = calloc(1, sizeof *t->ssl);
    if (!t->ssl) return -1;
    mbedtls_ssl_init(t->ssl);
    mbedtls_ssl_config *cfg = &t->config;
    mbedtls_ssl_config_init(cfg);
    if (mbedtls_ssl_config_defaults(cfg, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM,
                                    MBEDTLS_SSL_PRESET_DEFAULT))
        return -1;
    mbedtls_ssl_conf_rng(cfg, wire_random, NULL);
    if (node->insecure)
        mbedtls_ssl_conf_authmode(cfg, MBEDTLS_SSL_VERIFY_NONE);
    else {
        mbedtls_ssl_conf_authmode(cfg, MBEDTLS_SSL_VERIFY_REQUIRED);
#ifdef ESP_PLATFORM
        if (esp_crt_bundle_attach(cfg) != ESP_OK) return -1;
#else
        mbedtls_x509_crt_init(&t->ca);
        if (mbedtls_x509_crt_parse_file(&t->ca, "/etc/ssl/cert.pem") < 0) return -1;
        mbedtls_ssl_conf_ca_chain(cfg, &t->ca, NULL);
#endif
    }
    if (!strcmp(node->fingerprint, "chrome")) {
        static const char *alpn[] = {"h2", "http/1.1", NULL};
        if (mbedtls_ssl_conf_alpn_protocols(cfg, alpn)) return -1;
    }
    const char *sni = *node->sni ? node->sni : node->host;
    if (mbedtls_ssl_setup(t->ssl, cfg) || mbedtls_ssl_set_hostname(t->ssl, sni)) return -1;
    bool tried_resume = false;
    pthread_mutex_lock(&tls_cache.lock);
    if (tls_cache_match(node, sni)) tried_resume = mbedtls_ssl_set_session(t->ssl, tls_cache.session) == 0;
    pthread_mutex_unlock(&tls_cache.lock);
    mbedtls_ssl_set_bio(t->ssl, &t->fd, send_tls, recv_tls, NULL);
    int rc = mbedtls_ssl_handshake(t->ssl);
    if (rc) {
        if (tried_resume) {
            pthread_mutex_lock(&tls_cache.lock);
            if (tls_cache_match(node, sni)) tls_cache_replace(NULL);
            pthread_mutex_unlock(&tls_cache.lock);
        }
        return rc;
    }
    mbedtls_ssl_session *next = calloc(1, sizeof *next);
    if (next) {
        mbedtls_ssl_session_init(next);
        if (!mbedtls_ssl_get_session(t->ssl, next)) {
            pthread_mutex_lock(&tls_cache.lock);
            tls_cache_replace(next);
            tls_cache.port = node->port;
            tls_cache.insecure = node->insecure;
            snprintf(tls_cache.host, sizeof tls_cache.host, "%s", node->host);
            snprintf(tls_cache.sni, sizeof tls_cache.sni, "%s", sni);
            snprintf(tls_cache.fingerprint, sizeof tls_cache.fingerprint, "%s", node->fingerprint);
            pthread_mutex_unlock(&tls_cache.lock);
        } else {
            mbedtls_ssl_session_free(next);
            free(next);
        }
    }
    return 0;
}

int wire_write(tunnel_t *t, const void *src, size_t n)
{
    const uint8_t *p = src;
    if (t->reality) return reality_write(t->reality, p, n);
    if (!t->ssl) return wire_send(t->fd, p, n);
    while (n) {
        int k = mbedtls_ssl_write(t->ssl, p, n);
        if (k <= 0) return -1;
        p += k;
        n -= k;
    }
    return 0;
}

int wire_read(tunnel_t *t, void *dst, size_t n)
{
    if (t->reality) return reality_read(t->reality, dst, n);
    if (!t->ssl) return recv_tls(&t->fd, dst, n);
    int k = mbedtls_ssl_read(t->ssl, dst, n);
    return k == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY ? 0 : k;
}

int wire_take(tunnel_t *t, void *dst, size_t n)
{
    uint8_t *p = dst;
    while (n) {
        int k = wire_read(t, p, n);
        if (k <= 0) return -1;
        p += k;
        n -= k;
    }
    return 0;
}

int wire_skip(tunnel_t *t, size_t n)
{
    uint8_t scratch[256];
    while (n) {
        size_t k = n < sizeof scratch ? n : sizeof scratch;
        if (wire_take(t, scratch, k)) return -1;
        n -= k;
    }
    return 0;
}

tunnel_t *tunnel_open(const node_t *node, const uint8_t *addr, size_t len)
{
    if (!node || (node->type != NODE_VLESS && node->type != NODE_ANYTLS && node->type != NODE_SS) ||
        !wire_destination(addr, len) || (*node->fingerprint && strcmp(node->fingerprint, "chrome")))
        return NULL;
    tunnel_t *t = calloc(1, sizeof *t);
    if (!t) return NULL;
    t->type = node->type;
    if (node->type == NODE_SS) {
        t->fd = -1;
        const ss_cfg_t cfg = {node->host, node->port, node->password, node->cipher};
        if (ss_stream_open(&cfg, &t->ss) != ESP_OK || ss_stream_write(t->ss, addr, len) != (ssize_t)len)
            goto fail;
        return t;
    }
    t->fd = stream_dial(node->host, node->port);
    if (t->fd < 0) goto fail;
    if (node->type == NODE_ANYTLS) {
        if (tls_open(t, node) || anytls_start(t, node->password, addr, len)) goto fail;
        return t;
    }
    if (*node->public_key) {
        if (reality_open(t, node)) goto fail;
    } else if (node->tls && tls_open(t, node))
        goto fail;
    if (vless_start(t, node, addr, len)) goto fail;
    return t;
fail:
    tunnel_close(t);
    return NULL;
}

int tunnel_fd(const tunnel_t *t) { return t->ss ? ss_stream_fd(t->ss) : t->fd; }

bool tunnel_pending(tunnel_t *t)
{
    if (t->ss) return ss_stream_pending(t->ss) != 0;
    if (t->direct) return false;
    if (t->reality) return reality_pending(t->reality);
    return t->ssl && mbedtls_ssl_check_pending(t->ssl);
}

ssize_t tunnel_read(tunnel_t *t, void *dst, size_t len)
{
    if (t->ss) return ss_stream_read(t->ss, dst, len);
    return t->type == NODE_ANYTLS ? anytls_read(t, dst, len) : vless_read(t, dst, len);
}

ssize_t tunnel_write(tunnel_t *t, const void *src, size_t len)
{
    if (t->ss) return ss_stream_write(t->ss, src, len);
    int rc = t->type == NODE_ANYTLS ? anytls_write(t, src, len) : wire_write(t, src, len);
    return rc ? -1 : (ssize_t)len;
}

void tunnel_close(tunnel_t *t)
{
    if (!t) return;
    if (t->ss) ss_stream_close(t->ss);
    if (t->fd >= 0) close(t->fd);
    if (t->ssl) {
        mbedtls_ssl_free(t->ssl);
        free(t->ssl);
        mbedtls_ssl_config_free(&t->config);
#ifndef ESP_PLATFORM
        mbedtls_x509_crt_free(&t->ca);
#endif
    }
    reality_free(t->reality);
    sodium_memzero(t, sizeof *t);
    free(t);
}
