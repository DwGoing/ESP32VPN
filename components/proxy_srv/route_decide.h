#pragma once
#include "dns_cache.h"
#include "geoip.h"
#include "routing.h"
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

static inline routing_action_t proxy_route_decide(const bool *gproxy,
                                                  const rule_list_t *rules,
                                                  const geoip_db_t *geoip,
                                                  dns_cache_t *cache,
                                                  int64_t now_us,
                                                  dns_resolve_fn resolver,
                                                  void *resolver_ctx,
                                                  const char *host,
                                                  uint16_t port)
{
    if (gproxy && *gproxy) return ROUTE_PROXY;
    if (!routing_has_geoip(rules)) return routing_eval(rules, host, port, NULL, NULL);
    geoip_ip_t ip = {0};
    bool have = dns_cache_resolve(cache, host, now_us, resolver, resolver_ctx, &ip);
    return routing_eval(rules, host, port, geoip, have ? &ip : NULL);
}

static inline bool proxy_usb_local(const char *host)
{
    geoip_ip_t ip = {0};
    return dns_parse_literal_ip(host, &ip) && ip.len == 4 &&
           ip.bytes[0] == 192 && ip.bytes[1] == 168 && ip.bytes[2] == 88;
}

static inline bool proxy_direct_via_wifi(bool wifi_egress, const char *host)
{
    return wifi_egress && host && !proxy_usb_local(host);
}

typedef enum { PROXY_LAN_NONE, PROXY_LAN_USB, PROXY_LAN_STA } proxy_lan_t;

// IPv4 literals only. Both interface fields are in network byte order.
static inline proxy_lan_t proxy_lan_path(const char *host, uint32_t sta, uint32_t mask)
{
    if (proxy_usb_local(host)) return PROXY_LAN_USB;
    geoip_ip_t ip;
    if (!sta || !mask || !dns_parse_literal_ip(host, &ip) || ip.len != 4)
        return PROXY_LAN_NONE;
    uint32_t dst;
    memcpy(&dst, ip.bytes, sizeof dst);
    return (dst & mask) == (sta & mask) ? PROXY_LAN_STA : PROXY_LAN_NONE;
}

typedef enum {
    PROXY_LOCAL_NONE = 0,
    PROXY_LOCAL_PORTAL,
    PROXY_LOCAL_REJECT,
} proxy_local_action_t;

static inline bool proxy_usb_self(const char *host)
{
    geoip_ip_t ip = {0};
    return dns_parse_literal_ip(host, &ip) && ip.len == 4 &&
           ip.bytes[0] == 192 && ip.bytes[1] == 168 &&
           ip.bytes[2] == 88 && ip.bytes[3] == 1;
}

static inline proxy_local_action_t proxy_local_portal_action(const char *host,
                                                             uint16_t port,
                                                             const char *self_ip)
{
    if (!host || !*host) return PROXY_LOCAL_NONE;
    bool is_self = proxy_usb_self(host);
    if (!is_self && self_ip && *self_ip) {
        geoip_ip_t tip = {0}, sip = {0};
        if (dns_parse_literal_ip(host, &tip) &&
            dns_parse_literal_ip(self_ip, &sip) &&
            tip.len == 4 && sip.len == 4 &&
            memcmp(tip.bytes, sip.bytes, 4) == 0)
            is_self = true;
    }
    if (!is_self) return PROXY_LOCAL_NONE;
    return port == 80 ? PROXY_LOCAL_PORTAL : PROXY_LOCAL_REJECT;
}
