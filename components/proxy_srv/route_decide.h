#pragma once
#include "dns_cache.h"
#include "geoip.h"
#include "routing.h"
#include <stdbool.h>
#include <stdint.h>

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
