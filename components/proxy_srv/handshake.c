#include "handshake.h"
#include <arpa/inet.h>
#include <errno.h>
#include <string.h>
#include <sys/socket.h>

int proxy_send(int fd, const void *data, size_t size)
{
    const uint8_t *p = data;
    while (size) {
        ssize_t n = send(fd, p, size, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return -1;
        p += n;
        size -= n;
    }
    return 0;
}

static int take(int fd, void *buf, size_t size)
{
    uint8_t *p = buf;
    while (size) {
        ssize_t n = recv(fd, p, size, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return -1;
        p += n;
        size -= n;
    }
    return 0;
}

int proxy_reply(int fd, bool socks, bool ok)
{
    if (socks) {
        uint8_t reply[10] = {5, ok ? 0 : 1, 0, 1};
        return proxy_send(fd, reply, sizeof reply);
    }
    const char *text = ok ? "HTTP/1.1 200 Connection Established\r\n\r\n" :
                            "HTTP/1.1 502 Bad Gateway\r\nConnection: close\r\n\r\n";
    return proxy_send(fd, text, strlen(text));
}

static int socks5(int fd, proxy_target_t *t)
{
    uint8_t count, methods[255], head[4];
    if (take(fd, &count, 1) || !count || take(fd, methods, count)) return -1;
    if (!memchr(methods, 0, count)) {
        proxy_send(fd, "\005\377", 2);
        return -1;
    }
    if (proxy_send(fd, "\005\000", 2) || take(fd, head, 4)) return -1;
    if (head[0] != 5 || head[1] != 1 || head[2]) return -1;
    if (head[3] == 3) {
        if (take(fd, &count, 1) || !count || take(fd, t->host, count) ||
            memchr(t->host, 0, count)) return -1;
    } else {
        uint8_t ip[16];
        if (head[3] != 1 && head[3] != 4) return -1;
        int family = head[3] == 1 ? AF_INET : AF_INET6;
        if (take(fd, ip, family == AF_INET ? 4 : 16) ||
            !inet_ntop(family, ip, t->host, sizeof t->host)) return -1;
    }
    if (take(fd, head, 2)) return -1;
    t->port = (head[0] << 8) | head[1];
    return 0;
}

static int parse_port(const char *s, size_t len, uint16_t *out)
{
    if (!len) return -1;
    unsigned value = 0;
    for (size_t i = 0; i < len; i++) {
        if (s[i] < '0' || s[i] > '9') return -1;
        value = 10 * value + (unsigned)(s[i] - '0');
        if (value > 65535) return -1;
    }
    if (!value) return -1;
    *out = (uint16_t)value;
    return 0;
}

static int parse_authority(const char *auth, size_t len, uint16_t default_port,
                           char *host_out, size_t host_cap, uint16_t *port_out)
{
    if (!len) return -1;
    const char *host = auth;
    size_t host_len = 0;
    uint16_t port = default_port;
    if (auth[0] == '[') {
        const char *end = memchr(auth + 1, ']', len - 1);
        if (!end) return -1;
        host = auth + 1;
        host_len = (size_t)(end - host);
        size_t rest_off = (size_t)(end - auth) + 1;
        if (rest_off == len) {
            if (!default_port) return -1;
            port = default_port;
        } else if (auth[rest_off] == ':') {
            if (parse_port(auth + rest_off + 1, len - rest_off - 1, &port)) return -1;
        } else {
            return -1;
        }
        if (!host_len || host_len >= host_cap) return -1;
        memcpy(host_out, host, host_len);
        host_out[host_len] = 0;
        struct in6_addr v6_tmp;
        if (inet_pton(AF_INET6, host_out, &v6_tmp) != 1) return -1;
    } else {
        const char *colon = NULL;
        for (size_t i = len; i > 0; i--) {
            if (auth[i - 1] == ':') {
                colon = auth + i - 1;
                break;
            }
        }
        if (colon) {
            host_len = (size_t)(colon - auth);
            if (parse_port(colon + 1, (size_t)((auth + len) - (colon + 1)), &port)) return -1;
        } else {
            if (!default_port) return -1;
            host_len = len;
            port = default_port;
        }
        if (!host_len || host_len >= host_cap) return -1;
        memcpy(host_out, host, host_len);
        host_out[host_len] = 0;
    }
    *port_out = port;
    return 0;
}

static int http_request(int fd, uint8_t first, proxy_target_t *t)
{
    t->replay[0] = first;
    size_t len = 1;
    bool got_crlf = false;
    while (len < PROXY_REPLAY_MAX) {
        uint8_t c;
        if (take(fd, &c, 1) || !c) return -1;
        t->replay[len++] = c;
        if (len >= 2 && t->replay[len - 2] == '\r' && t->replay[len - 1] == '\n') {
            got_crlf = true;
            break;
        }
    }
    if (!got_crlf) return -1;
    size_t line_len = len - 2;
    const char *line = (const char *)t->replay;

    if (line_len >= 8 && !memcmp(line, "CONNECT ", 8)) {
        if (line_len >= 320) return -1;
        // Consume exactly through the blank line so a pipelined ClientHello survives.
        uint32_t tail = 0x0d0a;
        for (size_t i = len; i < 8192; i++) {
            uint8_t c;
            if (take(fd, &c, 1) || !c) return -1;
            tail = (tail << 8) | c;
            if (tail == 0x0d0a0d0a) break;
            if (i + 1 == 8192) return -1;
        }
        const char *ver = memchr(line + 8, ' ', line_len - 8);
        if (!ver) return -1;
        size_t ver_len = (size_t)((line + line_len) - ver);
        if (ver_len != 9 || (memcmp(ver, " HTTP/1.1", 9) && memcmp(ver, " HTTP/1.0", 9))) return -1;
        if (parse_authority(line + 8, (size_t)(ver - (line + 8)), 0,
                            t->host, sizeof t->host, &t->port))
            return -1;
        t->http_plain = false;
        t->replay_len = 0;
        return 0;
    }

    const char *sp1 = memchr(line, ' ', line_len);
    if (!sp1) return -1;
    size_t mlen = (size_t)(sp1 - line);
    if (mlen < 1 || mlen > 15) return -1;
    for (size_t i = 0; i < mlen; i++) {
        if (line[i] < 'A' || line[i] > 'Z') return -1;
    }
    const char *uri = sp1 + 1;
    size_t rem = (size_t)((line + line_len) - uri);
    const char *sp2 = memchr(uri, ' ', rem);
    if (!sp2) return -1;
    size_t uri_len = (size_t)(sp2 - uri);
    for (size_t i = 0; i < uri_len; i++) {
        unsigned char c = (unsigned char)uri[i];
        if (c <= 32 || c >= 127) return -1;
    }
    size_t ver_len = (size_t)((line + line_len) - sp2);
    if (ver_len != 9 || (memcmp(sp2, " HTTP/1.1", 9) && memcmp(sp2, " HTTP/1.0", 9))) return -1;
    if (uri_len <= 7 ||
        (uri[0] | 0x20) != 'h' || (uri[1] | 0x20) != 't' ||
        (uri[2] | 0x20) != 't' || (uri[3] | 0x20) != 'p' ||
        uri[4] != ':' || uri[5] != '/' || uri[6] != '/')
        return -1;
    const char *auth = uri + 7;
    const char *auth_end = auth;
    while (auth_end < sp2 && *auth_end != '/' && *auth_end != '?' && *auth_end != '#')
        auth_end++;
    if (auth_end == auth) return -1;
    if (parse_authority(auth, (size_t)(auth_end - auth), 80,
                        t->host, sizeof t->host, &t->port))
        return -1;
    t->http_plain = true;
    t->replay_len = len;
    return 0;
}

int proxy_handshake(int fd, proxy_target_t *t)
{
    memset(t, 0, sizeof *t);
    uint8_t first;
    if (take(fd, &first, 1)) return -1;
    t->socks = first == 5;
    if (t->socks ? socks5(fd, t) : (first < 'A' || first > 'Z' || http_request(fd, first, t))) return -1;
    if (!t->port || !t->host[0]) return -1;
    uint8_t *p = t->address;
    if (inet_pton(AF_INET, t->host, p+1) == 1) {
        *p = 1;
        p += 5;
    } else if (inet_pton(AF_INET6, t->host, p+1) == 1) {
        *p = 4;
        p += 17;
    } else {
        size_t len = strlen(t->host);
        for (size_t i = 0; i < len; i++) {
            unsigned char c = t->host[i];
            if (c <= 32 || c >= 127 || strchr(":/@[]\\", c)) return -1;
        }
        *p++ = 3;
        *p++ = len;
        memcpy(p, t->host, len);
        p += len;
    }
    *p++ = t->port >> 8;
    *p++ = t->port;
    t->length = p - t->address;
    return 0;
}
