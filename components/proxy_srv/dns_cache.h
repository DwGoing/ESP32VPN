#pragma once
#include "geoip.h"
#include <stdbool.h>
#include <stdint.h>

enum { DNS_CACHE_CAP = 64 };

#define DNS_CACHE_TTL_US     (300LL * 1000000LL)
#define DNS_CACHE_NEG_TTL_US (30LL * 1000000LL)

typedef struct {
    bool valid;
    bool ok;
    char host[256];
    geoip_ip_t ip;
    int64_t expires_us;
    uint64_t use_seq;
} dns_cache_entry_t;

typedef struct {
    dns_cache_entry_t entries[DNS_CACHE_CAP];
    uint64_t seq;
} dns_cache_t;

typedef bool (*dns_resolve_fn)(const char *host, geoip_ip_t *out, void *ctx);

void dns_cache_init(dns_cache_t *c);
bool dns_parse_literal_ip(const char *host, geoip_ip_t *out);
bool dns_cache_get(dns_cache_t *c, const char *host, int64_t now_us,
                   geoip_ip_t *ip_out, bool *resolved_out);
void dns_cache_put(dns_cache_t *c, const char *host, int64_t now_us,
                   const geoip_ip_t *ip, int64_t ttl_us);
bool dns_cache_resolve(dns_cache_t *c, const char *host, int64_t now_us,
                       dns_resolve_fn resolver, void *ctx, geoip_ip_t *out);
