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

static int http_connect(int fd, proxy_target_t *t)
{
    // Consume exactly through the blank line so a pipelined ClientHello survives.
    char line[320] = "C";
    size_t used = 1;
    uint32_t tail = 0;
    bool first = true;
    for (size_t i = 1; i <= 8192; i++) {
        uint8_t c;
        if (take(fd, &c, 1) || !c) return -1;
        tail = tail << 8 | c;
        if (first) {
            if ((tail & 0xffff) == 0x0d0a) {
                line[used-1] = 0;
                first = false;
            } else if (used < sizeof line) line[used++] = c;
            else return -1;
        }
        if (tail == 0x0d0a0d0a) break;
        if (i == 8192) return -1;
    }
    if (strncmp(line, "CONNECT ", 8)) return -1;
    char *host = line + 8, *ver = strchr(host, ' ');
    if (!ver || (strcmp(ver, " HTTP/1.1") && strcmp(ver, " HTTP/1.0"))) return -1;
    *ver = 0;
    char *port = strrchr(host, ':');
    if (!port) return -1;
    *port++ = 0;
    unsigned value = 0;
    for (; *port; ++port) {
        if (*port < '0' || *port > '9') return -1;
        value = 10*value + (*port - '0');
        if (value > 65535) return -1;
    }
    if (*host == '[') {
        char *end = strchr(++host, ']');
        if (!end || end[1]) return -1;
        *end = 0;
    }
    if (strlen(host) >= sizeof t->host) return -1;
    strcpy(t->host, host);
    t->port = value;
    return 0;
}

int proxy_handshake(int fd, proxy_target_t *t)
{
    memset(t, 0, sizeof *t);
    uint8_t first;
    if (take(fd, &first, 1)) return -1;
    t->socks = first == 5;
    if (t->socks ? socks5(fd, t) : (first != 'C' || http_connect(fd, t))) return -1;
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
