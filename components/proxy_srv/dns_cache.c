#include "dns_cache.h"
#include <arpa/inet.h>
#include <ctype.h>
#include <string.h>
#include <sys/socket.h>

static bool normalize_host(const char *host, char out[256])
{
    if (!host || !*host) return false;
    size_t n = strlen(host);
    if (n >= 256) return false;
    memcpy(out, host, n + 1);
    if (n && out[n - 1] == '.') out[--n] = 0;
    if (!n) return false;
    for (size_t i = 0; i < n; ++i)
        out[i] = (char)tolower((unsigned char)out[i]);
    return true;
}

void dns_cache_init(dns_cache_t *c)
{
    if (!c) return;
    memset(c, 0, sizeof *c);
}

bool dns_parse_literal_ip(const char *host, geoip_ip_t *out)
{
    if (!host || !*host || !out) return false;
    size_t n = strlen(host);
    if (n >= 256) return false;
    char buf[256];
    memcpy(buf, host, n + 1);
    if (n >= 2 && buf[0] == '[' && buf[n - 1] == ']') {
        memmove(buf, buf + 1, n - 2);
        n -= 2;
        buf[n] = 0;
    }
    if (n && buf[n - 1] == '.') buf[--n] = 0;
    if (!n) return false;

    uint8_t ip4[4];
    if (inet_pton(AF_INET, buf, ip4) == 1) {
        out->len = 4;
        memcpy(out->bytes, ip4, 4);
        memset(out->bytes + 4, 0, 12);
        return true;
    }
    uint8_t ip6[16];
    if (inet_pton(AF_INET6, buf, ip6) == 1) {
        out->len = 16;
        memcpy(out->bytes, ip6, 16);
        return true;
    }
    return false;
}

bool dns_cache_get(dns_cache_t *c, const char *host, int64_t now_us,
                   geoip_ip_t *ip_out, bool *resolved_out)
{
    if (!c || !resolved_out) return false;
    char norm[256];
    if (!normalize_host(host, norm)) return false;

    for (int i = 0; i < DNS_CACHE_CAP; ++i) {
        dns_cache_entry_t *e = &c->entries[i];
        if (!e->valid || strcmp(e->host, norm) != 0) continue;
        if (now_us >= e->expires_us) {
            e->valid = false;
            return false;
        }
        e->use_seq = ++c->seq;
        *resolved_out = e->ok;
        if (e->ok && ip_out) *ip_out = e->ip;
        return true;
    }
    return false;
}

void dns_cache_put(dns_cache_t *c, const char *host, int64_t now_us,
                   const geoip_ip_t *ip, int64_t ttl_us)
{
    if (!c || ttl_us <= 0) return;
    char norm[256];
    if (!normalize_host(host, norm)) return;

    int target = -1;
    uint64_t oldest_seq = UINT64_MAX;
    for (int i = 0; i < DNS_CACHE_CAP; ++i) {
        dns_cache_entry_t *e = &c->entries[i];
        if (e->valid && strcmp(e->host, norm) == 0) {
            target = i;
            break;
        }
        if (!e->valid || now_us >= e->expires_us) {
            if (target < 0) target = i;
        } else if (e->use_seq < oldest_seq) {
            oldest_seq = e->use_seq;
            if (target < 0 || c->entries[target].valid) target = i;
        }
    }
    if (target < 0) target = 0;

    dns_cache_entry_t *dst = &c->entries[target];
    dst->valid = true;
    dst->ok = (ip != NULL);
    memcpy(dst->host, norm, strlen(norm) + 1);
    if (ip) dst->ip = *ip;
    else memset(&dst->ip, 0, sizeof dst->ip);
    dst->expires_us = now_us + ttl_us;
    dst->use_seq = ++c->seq;
}

bool dns_cache_resolve(dns_cache_t *c, const char *host, int64_t now_us,
                       dns_resolve_fn resolver, void *ctx, geoip_ip_t *out)
{
    if (!host || !out) return false;
    if (dns_parse_literal_ip(host, out)) return true;

    bool resolved = false;
    if (c && dns_cache_get(c, host, now_us, out, &resolved)) return resolved;
    if (!resolver) return false;

    geoip_ip_t tmp = {0};
    bool ok = resolver(host, &tmp, ctx);
    if (c) {
        dns_cache_put(c, host, now_us, ok ? &tmp : NULL,
                      ok ? DNS_CACHE_TTL_US : DNS_CACHE_NEG_TTL_US);
    }
    if (ok) *out = tmp;
    return ok;
}
