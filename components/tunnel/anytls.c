// One TCP stream per TLS session. IDs increase from 1 within each session.
#include "wire.h"
#include "mbedtls/sha256.h"
#include "mbedtls/platform_util.h"
#include <string.h>
#include <stdlib.h>

enum { WASTE, SYN, PSH, FIN, SETTINGS, ALERT, UPDATE, SYN_ACK, PING, PONG, SERVER_SETTINGS };

static void header(uint8_t *p, unsigned cmd, unsigned id, size_t len)
{
    p[0] = cmd;
    p[1] = p[2] = p[3] = 0;
    p[4] = id;
    put16(p + 5, len);
}

static unsigned range(unsigned min, unsigned max)
{
    uint16_t r;
    wire_random(NULL, (uint8_t *)&r, sizeof r);
    return min + r % (max - min + 1);
}

// Default scheme from anytls-go. Packet 2 has conditional split points.
// A new client is created per connection, so there is no later session to
// which a server's updated padding scheme would apply.
static int packet(tunnel_t *t, uint8_t *p, size_t len)
{
    unsigned i = t->packet;
    if (!i || i >= 8) return wire_write(t, p, len);
    t->packet++;
    unsigned parts = i == 2 ? 5 : i == 3 ? 2 : 1;
    for (unsigned j = 0; j < parts; j++) {
        unsigned target = i == 1         ? range(100, 400)
                          : i == 2 && !j ? range(400, 500)
                          : i == 3 && !j ? 9
                                         : range(500, 1000);
        if (len < target && len + 7 <= target) {
            header(p + len, WASTE, 0, target - len - 7);
            memset(p + len + 7, 0, target - len - 7);
            len = target;
        }
        size_t n = len < target ? len : target;
        if (wire_write(t, p, n)) return -1;
        len -= n;
        p += n;
        if (!len && i != 3) break;
    }
    return len ? wire_write(t, p, len) : 0;
}

int anytls_start(tunnel_t *t, const char *password, const uint8_t *addr, size_t len)
{
    if (!*password || !wire_destination(addr, len)) return -1;
    uint8_t auth[64] = {0};
    if (mbedtls_sha256((const uint8_t *)password, strlen(password), auth, 0)) return -1;
    put16(auth + 32, 30);
    int rc = wire_write(t, auth, sizeof auth);
    mbedtls_platform_zeroize(auth, sizeof auth);
    if (rc) return -1;
    static const char settings[] =
        "v=2\nclient=esp32-vpn/1\npadding-md5=75cff2ad89aadf5e257059ee571ebe11";
    uint8_t data[512];
    header(data, SETTINGS, 0, sizeof settings - 1);
    memcpy(data + 7, settings, sizeof settings - 1);
    size_t pos = 7 + sizeof settings - 1;
    header(data + pos, SYN, 1, 0);
    header(data + pos + 7, PSH, 1, len);
    memcpy(data + pos + 14, addr, len);
    t->packet = 1;
    return packet(t, data, pos + 14 + len);
}

int anytls_write(tunnel_t *t, const uint8_t *src, size_t len)
{
    while (len) {
        size_t k = len > 16377 ? 16377 : len;
        // Leave room for a waste frame after each of the first split writes.
        uint8_t *data = malloc(k + 7 + 1100);
        if (!data) return -1;
        header(data, PSH, 1, k);
        memcpy(data + 7, src, k);
        int rc = packet(t, data, k + 7);
        free(data);
        if (rc) return -1;
        src += k;
        len -= k;
    }
    return 0;
}

int anytls_read(tunnel_t *t, void *dst, size_t len)
{
    if (!t->left) {
        uint8_t h[7];
        if (wire_take(t, h, 7)) return -1;
        size_t n = be16(h + 5);
        if (h[1] || h[2] || h[3] || h[4] > 1) return -1;
        switch (h[0]) {
        case FIN:
            return h[4] == 1 && !n ? 0 : -1;
        case PSH:
            if (h[4] != 1 || !n) return -1;
            t->left = n;
            break;
        case SYN_ACK:
            return h[4] == 1 && !n ? TUNNEL_CONTROL : -1;
        case PING:
            h[0] = PONG;
            return n || wire_write(t, h, 7) ? -1 : TUNNEL_CONTROL;
        case PONG:
        case WASTE:
        case UPDATE:
        case SERVER_SETTINGS:
            return wire_skip(t, n) ? -1 : TUNNEL_CONTROL;
        case ALERT:
        default:
            return -1;
        }
    }
    int n = wire_read(t, dst, len < t->left ? len : t->left);
    if (n <= 0) return -1;
    t->left -= n;
    return n;
}
