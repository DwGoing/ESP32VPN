#include "ss_aead.h"
#include "stream_io.h"
#include "mbedtls/platform_util.h"
#include <errno.h>
#include <netdb.h>
#include <netinet/tcp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#ifdef ESP_PLATFORM
#include "esp_random.h"
#else
#include "mbedtls/entropy.h"
#endif

struct ss_stream {
    int fd;
    ss_box_t tx, rx;
    uint8_t salt[32];
    char *password;
    size_t pos, remaining;
    uint8_t output[SS_HEAD + SS_MAX + SS_TAG];
    uint8_t input[SS_MAX + SS_TAG], plain[SS_MAX];
};

static int write_all(int fd, const uint8_t *p, size_t n)
{
    while (n) {
        ssize_t k = stream_send(fd, p, n);
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) return -1;
        p += k;
        n -= k;
    }
    return 0;
}

// Zero means EOF at a record boundary. A truncated record is an error.
static int read_exact(int fd, uint8_t *p, size_t n)
{
    size_t left = n;
    while (left) {
        ssize_t k = stream_recv(fd, p, left);
        if (k < 0 && errno == EINTR) continue;
        if (k == 0 && left == n) return 0;
        if (k <= 0) return -1;
        p += k;
        left -= k;
    }
    return 1;
}

static void forget_password(ss_stream_t *s)
{
    if (!s->password) return;
    mbedtls_platform_zeroize(s->password, strlen(s->password));
    free(s->password);
    s->password = NULL;
}

void ss_stream_close(ss_stream_t *s)
{
    if (!s) return;
    if (s->fd >= 0) close(s->fd);
    ss_box_free(&s->tx);
    ss_box_free(&s->rx);
    forget_password(s);
    mbedtls_platform_zeroize(s, sizeof *s);
    free(s);
}

esp_err_t ss_stream_open(const ss_cfg_t *cfg, ss_stream_t **out)
{
    if (!out) return ESP_ERR_INVALID_ARG;
    *out = NULL;
    if (!cfg || !cfg->host || !*cfg->host || !cfg->port ||
        !cfg->password || !*cfg->password || !ss_key_size(cfg->cipher))
        return ESP_ERR_INVALID_ARG;
    ss_stream_t *s = calloc(1, sizeof *s);
    if (!s) return ESP_ERR_NO_MEM;
    s->fd = -1;
    size_t n = ss_key_size(cfg->cipher);
#ifdef ESP_PLATFORM
    esp_fill_random(s->salt, n);
#else
    mbedtls_entropy_context rng;
    mbedtls_entropy_init(&rng);
    int err = mbedtls_entropy_func(&rng, s->salt, n);
    mbedtls_entropy_free(&rng);
    if (err) goto fail;
#endif
    s->password = strdup(cfg->password);
    if (!s->password || ss_box_init(&s->tx, cfg->cipher, cfg->password, s->salt)) goto fail;
    s->fd = stream_dial(cfg->host, cfg->port);
    if (s->fd < 0 || write_all(s->fd, s->salt, n)) goto fail;
    *out = s;
    return ESP_OK;
fail:
    ss_stream_close(s);
    return ESP_FAIL;
}

int ss_stream_fd(const ss_stream_t *s) { return s->fd; }
size_t ss_stream_pending(const ss_stream_t *s) { return s->remaining; }

ssize_t ss_stream_write(ss_stream_t *s, const void *src, size_t size)
{
    const uint8_t *p = src;
    for (size_t left = size; left;) {
        size_t n = left > SS_MAX ? SS_MAX : left;
        int k = ss_encode(&s->tx, p, n, s->output);
        if (k < 0 || write_all(s->fd, s->output, k)) return -1;
        p += n;
        left -= n;
    }
    return size;
}

ssize_t ss_stream_read(ss_stream_t *s, void *dst, size_t size)
{
    if (!size) return 0;
    if (s->password) {
        uint8_t salt[32];
        size_t n = ss_key_size(s->tx.cipher);
        if (read_exact(s->fd, salt, n) != 1 || !memcmp(salt, s->salt, n) ||
            ss_box_init(&s->rx, s->tx.cipher, s->password, salt)) return -1;
        forget_password(s);
    }
    if (!s->remaining) {
        int rc = read_exact(s->fd, s->input, SS_HEAD);
        if (rc <= 0) return rc;
        int n = ss_length(&s->rx, s->input);
        if (n < 0 || read_exact(s->fd, s->input, n + SS_TAG) != 1 ||
            ss_decode(&s->rx, s->input, n, s->plain)) return -1;
        s->pos = 0;
        s->remaining = n;
    }
    if (size > s->remaining) size = s->remaining;
    memcpy(dst, s->plain + s->pos, size);
    s->pos += size;
    s->remaining -= size;
    return size;
}
