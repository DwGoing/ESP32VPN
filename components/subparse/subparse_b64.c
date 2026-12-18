#include "internal.h"
#include "mbedtls/base64.h"
#include <ctype.h>
#include <stdio.h>

// Input c == 0 flushes a final unpadded group. Accept URL-safe subscriptions.
int decode_char(decoder_t *state, int c, unsigned char bytes[3])
{
    if (!c) {
        if (!state->used) return 0;
        if (state->used == 1) return -1;
        while (state->used < 4) state->group[state->used++] = '=';
    } else {
        if (isspace((unsigned char)c)) return 0;
        if (state->ended) return -1;
        state->group[state->used++] = c == '-' ? '+' : c == '_' ? '/' : c;
        if (state->used < 4) return 0;
    }
    size_t n = 0;
    state->used = 0;
    if (mbedtls_base64_decode(bytes, 3, &n, state->group, 4) || !n) return -1;
    state->ended = n < 3;
    return (int)n;
}

static bool unwrap(char *s)
{
    decoder_t d = {0};
    char *out = s;
    for (;;) {
        unsigned char bytes[3];
        int c = (unsigned char)*s++;
        int n = decode_char(&d, c, bytes);
        if (n < 0 || memchr(bytes, 0, n)) return false;
        memcpy(out, bytes, n);
        out += n;
        if (!c) break;
    }
    *out = 0;
    return true;
}

static int hex(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    c = tolower((unsigned char)c);
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

static bool unescape(char *s)
{
    char *p = s;
    while (*s) {
        if (*s != '%') { *p++ = *s++; continue; }
        int a = hex(s[1]);
        if (a < 0) return false;
        int b = hex(s[2]);
        if (b < 0 || (!a && !b)) return false;
        *p++ = (char)(a*16+b);
        s += 3;
    }
    *p = 0;
    return true;
}

bool parse_uri(char *line, node_t *node)
{
    char *user = line + 5;
    char *name = strchr(user, '#');
    if (name) {
        *name++ = 0;
        if (!unescape(name)) return false;
    }
    char *query = strchr(user, '?');
    if (query) {
        *query++ = 0;
        if (*query) return false; // No plugins in V1.
    }
    size_t n = strlen(user);
    if (n && user[n-1] == '/') user[n-1] = 0;
    char *host = strrchr(user, '@');
    if (!host) {
        if (!unwrap(user) || !(host = strrchr(user, '@'))) return false;
        *host++ = 0;
    } else {
        *host++ = 0;
        if (!unescape(user) || (!strchr(user, ':') && !unwrap(user))) return false;
    }
    char *password = strchr(user, ':');
    char *port = strrchr(host, ':');
    if (!password || !port) return false;
    *password++ = 0;
    *port++ = 0;
    node->port = port_number(port);
    return node->port && ss_cipher_parse(user, &node->cipher) == ESP_OK &&
           field(node->password, password) && field(node->host, host) &&
           field(node->name, name && *name ? name : host);
}
