#include "unity.h"
#include "handshake.h"
#include "rate.h"
#include "route_decide.h"
#include "dns_cache.h"
#include "routing.h"
#include <arpa/inet.h>
#include <stdio.h>
#include <sys/socket.h>
#include <unistd.h>
#include <string.h>

static int pair[2];
static proxy_target_t target;
void setUp(void) { TEST_ASSERT_EQUAL(0, socketpair(AF_UNIX, SOCK_STREAM, 0, pair)); }
void tearDown(void) { close(pair[0]); close(pair[1]); }

static int request(const void *bytes, size_t n)
{
    if (write(pair[0], bytes, n) != (ssize_t)n) return -1;
    shutdown(pair[0], SHUT_WR);
    return proxy_handshake(pair[1], &target);
}

static void connect_keeps_tunnel_bytes(void)
{
    const char *msg = "CONNECT Example.org:443 HTTP/1.1\r\nHost: Example.org\r\n\r\nX";
    TEST_ASSERT_EQUAL(0, request(msg, strlen(msg)));
    TEST_ASSERT_FALSE(target.socks);
    TEST_ASSERT_EQUAL_STRING("Example.org", target.host);
    TEST_ASSERT_EQUAL(443, target.port);
    TEST_ASSERT_EQUAL(15, target.length);
    TEST_ASSERT_EQUAL_MEMORY("\003\013Example.org\001\273", target.address, 15);
    char c;
    TEST_ASSERT_EQUAL(1, read(pair[1], &c, 1));
    TEST_ASSERT_EQUAL('X', c);
}

static void socks_domain(void)
{
    const uint8_t msg[] = {5,2,2,0,5,1,0,3,3,'a','.','b',0,80};
    TEST_ASSERT_EQUAL(0, request(msg, sizeof msg));
    TEST_ASSERT_TRUE(target.socks);
    TEST_ASSERT_EQUAL_STRING("a.b", target.host);
    TEST_ASSERT_EQUAL_MEMORY(msg+7, target.address, 7);
    uint8_t response[2];
    TEST_ASSERT_EQUAL(2, recv(pair[0], response, 2, MSG_DONTWAIT));
    TEST_ASSERT_EQUAL_MEMORY("\005\000", response, 2);
}

static void socks_ip(void)
{
    const uint8_t msg[] = {5,1,0,5,1,0,1,192,168,88,2,0x46,0xa0};
    TEST_ASSERT_EQUAL(0, request(msg, sizeof msg));
    TEST_ASSERT_EQUAL_STRING("192.168.88.2", target.host);
    TEST_ASSERT_EQUAL(18080, target.port);
}

static void invalid_port(void)
{
    const char *msg = "CONNECT a.b:65536 HTTP/1.1\r\n\r\n";
    TEST_ASSERT_NOT_EQUAL(0, request(msg, strlen(msg)));
}
static void reject_udp(void)
{
    const uint8_t msg[] = {5,1,0,5,3,0,1,192,168,88,2,0,53};
    TEST_ASSERT_NOT_EQUAL(0, request(msg, sizeof msg));
}
static void reject_nul_in_hostname(void)
{
    const uint8_t msg[] = {5,1,0,5,1,0,3,3,'a',0,'b',0,80};
    TEST_ASSERT_NOT_EQUAL(0, request(msg, sizeof msg));
}

static void rate_idle_and_si_conversion(void)
{
    proxy_rate_t r;
    proxy_rate_reset(&r);
    proxy_rate_sample(&r, 1000, 2000, 1000000);
    TEST_ASSERT_TRUE(r.initialized);
    TEST_ASSERT_FLOAT_WITHIN(1e-5f, 0.0f, (float)r.up_mbps);
    TEST_ASSERT_FLOAT_WITHIN(1e-5f, 0.0f, (float)r.down_mbps);

    // 125000 B in 1s = 1.0 Mbps; 500000 B in 1s = 4.0 Mbps (cold-start snaps to instant)
    proxy_rate_sample(&r, 1000 + 125000, 2000 + 500000, 2000000);
    TEST_ASSERT_FLOAT_WITHIN(1e-5f, 1.0f, (float)r.up_mbps);
    TEST_ASSERT_FLOAT_WITHIN(1e-5f, 4.0f, (float)r.down_mbps);

    // Fractional interval: 500ms with 125000 B up = 2.0 Mbps -> EMA = 0.5*2.0 + 0.5*1.0 = 1.5 Mbps
    proxy_rate_sample(&r, 1000 + 250000, 2000 + 500000, 2500000);
    TEST_ASSERT_FLOAT_WITHIN(1e-5f, 1.5f, (float)r.up_mbps);
    // Down had 0 bytes over 500ms (1 idle tick): halves 4.0 -> 2.0
    TEST_ASSERT_FLOAT_WITHIN(1e-5f, 2.0f, (float)r.down_mbps);
}

static void rate_ema_and_idle_decay(void)
{
    proxy_rate_t r;
    proxy_rate_reset(&r);
    proxy_rate_sample(&r, 0, 0, 0);

    // Active 10.0 Mbps down
    proxy_rate_sample(&r, 0, 1250000, 1000000);
    TEST_ASSERT_FLOAT_WITHIN(1e-5f, 10.0f, (float)r.down_mbps);
    // Active 2.0 Mbps down -> EMA = 0.5*2 + 0.5*10 = 6.0 Mbps
    proxy_rate_sample(&r, 0, 1500000, 2000000);
    TEST_ASSERT_FLOAT_WITHIN(1e-5f, 6.0f, (float)r.down_mbps);

    // 1s idle pause -> halves to 3.0 Mbps
    proxy_rate_sample(&r, 0, 1500000, 3000000);
    TEST_ASSERT_FLOAT_WITHIN(1e-5f, 3.0f, (float)r.down_mbps);
    // 2nd consecutive idle second -> snaps cleanly to 0.0
    proxy_rate_sample(&r, 0, 1500000, 4000000);
    TEST_ASSERT_FLOAT_WITHIN(1e-5f, 0.0f, (float)r.down_mbps);

    // Restart from 0 snaps to instant rate, then a 2s idle jump snaps straight to 0.0
    proxy_rate_sample(&r, 0, 1500000 + 250000, 5000000);
    TEST_ASSERT_FLOAT_WITHIN(1e-5f, 2.0f, (float)r.down_mbps);
    proxy_rate_sample(&r, 0, 1500000 + 250000, 7000000);
    TEST_ASSERT_FLOAT_WITHIN(1e-5f, 0.0f, (float)r.down_mbps);
}

static void rate_independent_directions_and_guards(void)
{
    proxy_rate_t r;
    proxy_rate_reset(&r);
    proxy_rate_sample(&r, 100, 100, 1000000);

    // Non-monotonic or zero dt must be ignored
    proxy_rate_sample(&r, 50000, 50000, 1000000);
    proxy_rate_sample(&r, 50000, 50000, 900000);
    TEST_ASSERT_FLOAT_WITHIN(1e-5f, 0.0f, (float)r.up_mbps);
    TEST_ASSERT_FLOAT_WITHIN(1e-5f, 0.0f, (float)r.down_mbps);

    // Up active while down stays idle
    proxy_rate_sample(&r, 100 + 125000, 100, 2000000);
    TEST_ASSERT_FLOAT_WITHIN(1e-5f, 1.0f, (float)r.up_mbps);
    TEST_ASSERT_FLOAT_WITHIN(1e-5f, 0.0f, (float)r.down_mbps);

    // Counter regression guard does not underflow
    proxy_rate_sample(&r, 50, 50, 3000000);
    TEST_ASSERT_FLOAT_WITHIN(1e-5f, 0.5f, (float)r.up_mbps);
    TEST_ASSERT_FLOAT_WITHIN(1e-5f, 0.0f, (float)r.down_mbps);

    // Rounding helper checks
    TEST_ASSERT_FLOAT_WITHIN(1e-5f, 0.0f, (float)proxy_rate_round2(0.0));
    TEST_ASSERT_FLOAT_WITHIN(1e-5f, 0.0f, (float)proxy_rate_round2(-1.5));
    TEST_ASSERT_FLOAT_WITHIN(1e-5f, 0.0f, (float)proxy_rate_round2(0.0 / 0.0));
    TEST_ASSERT_FLOAT_WITHIN(1e-5f, 0.0f, (float)proxy_rate_round2(0.004));
    TEST_ASSERT_FLOAT_WITHIN(1e-5f, 3.85f, (float)proxy_rate_round2(3.846));
}

static void gproxy_on_bypasses_rules(void)
{
    bool g = true;
    rule_list_t r;
    TEST_ASSERT_EQUAL(ESP_OK, routing_parse("DOMAIN,a.com,DIRECT\nMATCH,DIRECT", &r));
    TEST_ASSERT_EQUAL(ROUTE_PROXY, proxy_route_decide(&g, &r, NULL, NULL, 0, NULL, NULL, "a.com", 443));
    TEST_ASSERT_EQUAL(ESP_OK, routing_parse("", &r));
    TEST_ASSERT_EQUAL(ROUTE_PROXY, proxy_route_decide(&g, &r, NULL, NULL, 0, NULL, NULL, "a.com", 443));
}

static void gproxy_off_and_live_toggle(void)
{
    bool g = false;
    const bool *ptr = &g;
    rule_list_t r;
    TEST_ASSERT_EQUAL(ESP_OK, routing_parse("", &r));
    TEST_ASSERT_EQUAL(ROUTE_DIRECT, proxy_route_decide(ptr, &r, NULL, NULL, 0, NULL, NULL, "a.com", 443));
    g = true;
    TEST_ASSERT_EQUAL(ROUTE_PROXY, proxy_route_decide(ptr, &r, NULL, NULL, 0, NULL, NULL, "a.com", 443));
    g = false;
    TEST_ASSERT_EQUAL(ROUTE_DIRECT, proxy_route_decide(ptr, &r, NULL, NULL, 0, NULL, NULL, "a.com", 443));
    TEST_ASSERT_EQUAL(ROUTE_DIRECT, proxy_route_decide(NULL, &r, NULL, NULL, 0, NULL, NULL, "a.com", 443));
}

typedef struct {
    int calls;
    const char *answer_v4;
    bool ok;
    char last_host[256];
} mock_dns_t;

static bool mock_dns_resolve(const char *host, geoip_ip_t *out, void *ctx)
{
    mock_dns_t *m = ctx;
    m->calls++;
    snprintf(m->last_host, sizeof m->last_host, "%s", host);
    if (!m->ok || !m->answer_v4) return false;
    out->len = 4;
    return inet_pton(AF_INET, m->answer_v4, out->bytes) == 1;
}

static void geoip_lazy_no_rule_zero_dns(void)
{
    const char *txt = "192.168.0.0/16\n";
    geoip_db_t db = {0};
    TEST_ASSERT_EQUAL(ESP_OK, geoip_parse_text(txt, strlen(txt), &db));

    dns_cache_t cache;
    dns_cache_init(&cache);
    mock_dns_t dns = {.ok = true, .answer_v4 = "192.168.1.5"};
    bool g = false;

    rule_list_t r;
    TEST_ASSERT_EQUAL(ESP_OK, routing_parse("DOMAIN,a.com,PROXY\nMATCH,DIRECT", &r));
    TEST_ASSERT_EQUAL(ROUTE_PROXY, proxy_route_decide(&g, &r, &db, &cache, 1000, mock_dns_resolve, &dns, "a.com", 443));
    TEST_ASSERT_EQUAL(0, dns.calls);
    TEST_ASSERT_EQUAL(ROUTE_DIRECT, proxy_route_decide(&g, &r, &db, &cache, 2000, mock_dns_resolve, &dns, "b.com", 443));
    TEST_ASSERT_EQUAL(0, dns.calls);

    /* With GEOIP rule, gproxy=true still performs zero DNS */
    TEST_ASSERT_EQUAL(ESP_OK, routing_parse("GEOIP,CN,DIRECT\nMATCH,PROXY", &r));
    g = true;
    TEST_ASSERT_EQUAL(ROUTE_PROXY, proxy_route_decide(&g, &r, &db, &cache, 3000, mock_dns_resolve, &dns, "c.cn", 443));
    TEST_ASSERT_EQUAL(0, dns.calls);
    geoip_free(&db);
}

static void geoip_cache_hit_and_normalize(void)
{
    const char *txt = "192.168.0.0/16\n";
    geoip_db_t db = {0};
    TEST_ASSERT_EQUAL(ESP_OK, geoip_parse_text(txt, strlen(txt), &db));

    dns_cache_t cache;
    dns_cache_init(&cache);
    mock_dns_t dns = {.ok = true, .answer_v4 = "192.168.1.5"};
    bool g = false;
    rule_list_t r;
    TEST_ASSERT_EQUAL(ESP_OK, routing_parse("GEOIP,CN,DIRECT\nMATCH,PROXY", &r));

    TEST_ASSERT_EQUAL(ROUTE_DIRECT, proxy_route_decide(&g, &r, &db, &cache, 1000000LL,
                                                       mock_dns_resolve, &dns, "Example.CN", 443));
    TEST_ASSERT_EQUAL(1, dns.calls);

    /* Normalized same host hits cache */
    TEST_ASSERT_EQUAL(ROUTE_DIRECT, proxy_route_decide(&g, &r, &db, &cache, 2000000LL,
                                                       mock_dns_resolve, &dns, "example.cn.", 443));
    TEST_ASSERT_EQUAL(1, dns.calls);
    geoip_free(&db);
}

static void geoip_cache_ttl_expiry(void)
{
    const char *txt = "192.168.0.0/16\n";
    geoip_db_t db = {0};
    TEST_ASSERT_EQUAL(ESP_OK, geoip_parse_text(txt, strlen(txt), &db));

    dns_cache_t cache;
    dns_cache_init(&cache);
    mock_dns_t dns = {.ok = true, .answer_v4 = "192.168.1.5"};
    bool g = false;
    rule_list_t r;
    TEST_ASSERT_EQUAL(ESP_OK, routing_parse("GEOIP,CN,DIRECT\nMATCH,PROXY", &r));

    int64_t t0 = 1000000LL;
    TEST_ASSERT_EQUAL(ROUTE_DIRECT, proxy_route_decide(&g, &r, &db, &cache, t0,
                                                       mock_dns_resolve, &dns, "cn.example", 80));
    TEST_ASSERT_EQUAL(1, dns.calls);

    /* Still valid right before TTL */
    TEST_ASSERT_EQUAL(ROUTE_DIRECT, proxy_route_decide(&g, &r, &db, &cache, t0 + DNS_CACHE_TTL_US - 1,
                                                       mock_dns_resolve, &dns, "cn.example", 80));
    TEST_ASSERT_EQUAL(1, dns.calls);

    /* Expired at t0 + TTL -> re-resolves */
    dns.answer_v4 = "8.8.8.8";
    TEST_ASSERT_EQUAL(ROUTE_PROXY, proxy_route_decide(&g, &r, &db, &cache, t0 + DNS_CACHE_TTL_US,
                                                      mock_dns_resolve, &dns, "cn.example", 80));
    TEST_ASSERT_EQUAL(2, dns.calls);
    geoip_free(&db);
}

static void geoip_literal_v4_and_v6_zero_dns(void)
{
    const char *txt = "192.168.0.0/16\n2001:db8::/32\n";
    geoip_db_t db = {0};
    TEST_ASSERT_EQUAL(ESP_OK, geoip_parse_text(txt, strlen(txt), &db));

    dns_cache_t cache;
    dns_cache_init(&cache);
    mock_dns_t dns = {.ok = true, .answer_v4 = "8.8.8.8"};
    bool g = false;
    rule_list_t r;
    TEST_ASSERT_EQUAL(ESP_OK, routing_parse("GEOIP,CN,DIRECT\nMATCH,PROXY", &r));

    TEST_ASSERT_EQUAL(ROUTE_DIRECT, proxy_route_decide(&g, &r, &db, &cache, 1000, mock_dns_resolve, &dns, "192.168.1.5", 80));
    TEST_ASSERT_EQUAL(ROUTE_PROXY, proxy_route_decide(&g, &r, &db, &cache, 1000, mock_dns_resolve, &dns, "8.8.8.8", 80));
    TEST_ASSERT_EQUAL(ROUTE_DIRECT, proxy_route_decide(&g, &r, &db, &cache, 1000, mock_dns_resolve, &dns, "2001:db8::1", 443));
    TEST_ASSERT_EQUAL(ROUTE_DIRECT, proxy_route_decide(&g, &r, &db, &cache, 1000, mock_dns_resolve, &dns, "[2001:db8::1]", 443));
    TEST_ASSERT_EQUAL(ROUTE_PROXY, proxy_route_decide(&g, &r, &db, &cache, 1000, mock_dns_resolve, &dns, "2001:db9::1", 443));
    TEST_ASSERT_EQUAL(0, dns.calls);
    geoip_free(&db);
}

static void geoip_out_falls_through_to_proxy(void)
{
    const char *txt = "192.168.0.0/16\n";
    geoip_db_t db = {0};
    TEST_ASSERT_EQUAL(ESP_OK, geoip_parse_text(txt, strlen(txt), &db));

    dns_cache_t cache;
    dns_cache_init(&cache);
    mock_dns_t dns = {.ok = true, .answer_v4 = "8.8.8.8"};
    bool g = false;
    rule_list_t r;
    TEST_ASSERT_EQUAL(ESP_OK, routing_parse("GEOIP,CN,DIRECT\nMATCH,PROXY", &r));

    TEST_ASSERT_EQUAL(ROUTE_PROXY, proxy_route_decide(&g, &r, &db, &cache, 1000, mock_dns_resolve, &dns, "google.com", 443));
    TEST_ASSERT_EQUAL(1, dns.calls);
    geoip_free(&db);
}

static void geoip_dns_failure_negative_cache(void)
{
    const char *txt = "192.168.0.0/16\n";
    geoip_db_t db = {0};
    TEST_ASSERT_EQUAL(ESP_OK, geoip_parse_text(txt, strlen(txt), &db));

    dns_cache_t cache;
    dns_cache_init(&cache);
    mock_dns_t dns = {.ok = false};
    bool g = false;
    rule_list_t r;
    TEST_ASSERT_EQUAL(ESP_OK, routing_parse("GEOIP,CN,DIRECT\nMATCH,PROXY", &r));

    int64_t t0 = 5000000LL;
    TEST_ASSERT_EQUAL(ROUTE_PROXY, proxy_route_decide(&g, &r, &db, &cache, t0, mock_dns_resolve, &dns, "bad.host", 443));
    TEST_ASSERT_EQUAL(1, dns.calls);

    /* Within negative TTL: hits negative cache, zero DNS call */
    TEST_ASSERT_EQUAL(ROUTE_PROXY, proxy_route_decide(&g, &r, &db, &cache, t0 + DNS_CACHE_NEG_TTL_US - 1,
                                                      mock_dns_resolve, &dns, "bad.host", 443));
    TEST_ASSERT_EQUAL(1, dns.calls);

    /* After negative TTL: retries DNS and succeeds */
    dns.ok = true;
    dns.answer_v4 = "192.168.1.9";
    TEST_ASSERT_EQUAL(ROUTE_DIRECT, proxy_route_decide(&g, &r, &db, &cache, t0 + DNS_CACHE_NEG_TTL_US,
                                                       mock_dns_resolve, &dns, "bad.host", 443));
    TEST_ASSERT_EQUAL(2, dns.calls);
    geoip_free(&db);
}

static void geoip_cache_lru_eviction(void)
{
    dns_cache_t cache;
    dns_cache_init(&cache);
    geoip_ip_t ip = {.len = 4, .bytes = {192, 168, 1, 1}};
    for (int i = 0; i < DNS_CACHE_CAP + 10; ++i) {
        char host[32];
        snprintf(host, sizeof host, "h%d.example", i);
        dns_cache_put(&cache, host, (int64_t)i * 1000LL, &ip, DNS_CACHE_TTL_US);
    }
    geoip_ip_t out = {0};
    bool ok = false;
    /* Oldest h0..h9 were evicted; newest h64 is cached */
    TEST_ASSERT_FALSE(dns_cache_get(&cache, "h0.example", 100000LL, &out, &ok));
    TEST_ASSERT_TRUE(dns_cache_get(&cache, "h73.example", 100000LL, &out, &ok));
    TEST_ASSERT_TRUE(ok);
}

static int request_fresh(const void *bytes, size_t n, proxy_target_t *out, char *rest, size_t rest_cap, ssize_t *rest_len)
{
    int sp[2];
    TEST_ASSERT_EQUAL(0, socketpair(AF_UNIX, SOCK_STREAM, 0, sp));
    TEST_ASSERT_EQUAL((ssize_t)n, write(sp[0], bytes, n));
    shutdown(sp[0], SHUT_WR);
    int rc = proxy_handshake(sp[1], out);
    if (rest && rest_cap) {
        *rest_len = recv(sp[1], rest, rest_cap - 1, MSG_DONTWAIT);
        if (*rest_len >= 0) rest[*rest_len] = 0;
    }
    close(sp[0]);
    close(sp[1]);
    return rc;
}

static void http_get_default_port_and_replay_preserves_headers(void)
{
    const char *line = "GET http://Example.org/a/b?x=1 HTTP/1.1\r\n";
    const char *headers = "Host: Example.org\r\n\r\n";
    char msg[128];
    snprintf(msg, sizeof msg, "%s%s", line, headers);
    TEST_ASSERT_EQUAL(0, request(msg, strlen(msg)));
    TEST_ASSERT_FALSE(target.socks);
    TEST_ASSERT_TRUE(target.http_plain);
    TEST_ASSERT_EQUAL_STRING("Example.org", target.host);
    TEST_ASSERT_EQUAL(80, target.port);
    TEST_ASSERT_EQUAL(15, target.length);
    TEST_ASSERT_EQUAL_MEMORY("\003\013Example.org\000\120", target.address, 15);
    TEST_ASSERT_EQUAL(strlen(line), target.replay_len);
    TEST_ASSERT_EQUAL_MEMORY(line, target.replay, strlen(line));
    char rest[64] = {0};
    ssize_t n = recv(pair[1], rest, sizeof rest - 1, MSG_DONTWAIT);
    TEST_ASSERT_EQUAL((ssize_t)strlen(headers), n);
    TEST_ASSERT_EQUAL_STRING(headers, rest);
}

static void http_get_explicit_port_methods_and_no_path(void)
{
    proxy_target_t t;
    char rest[64];
    ssize_t rlen = 0;
    const char *post_line = "POST http://192.168.88.2:8010/upload HTTP/1.0\r\n";
    const char *post_rest = "Content-Length: 4\r\n\r\ntest";
    char post_msg[128];
    snprintf(post_msg, sizeof post_msg, "%s%s", post_line, post_rest);
    TEST_ASSERT_EQUAL(0, request_fresh(post_msg, strlen(post_msg), &t, rest, sizeof rest, &rlen));
    TEST_ASSERT_FALSE(t.socks);
    TEST_ASSERT_TRUE(t.http_plain);
    TEST_ASSERT_EQUAL_STRING("192.168.88.2", t.host);
    TEST_ASSERT_EQUAL(8010, t.port);
    TEST_ASSERT_EQUAL(7, t.length);
    TEST_ASSERT_EQUAL(1, t.address[0]);
    TEST_ASSERT_EQUAL_MEMORY("\300\250\130\002\037\112", t.address + 1, 6);
    TEST_ASSERT_EQUAL(strlen(post_line), t.replay_len);
    TEST_ASSERT_EQUAL_MEMORY(post_line, t.replay, strlen(post_line));
    TEST_ASSERT_EQUAL((ssize_t)strlen(post_rest), rlen);
    TEST_ASSERT_EQUAL_STRING(post_rest, rest);

    const char *head_msg = "HEAD HTTP://Example.org HTTP/1.1\r\n\r\n";
    TEST_ASSERT_EQUAL(0, request_fresh(head_msg, strlen(head_msg), &t, rest, sizeof rest, &rlen));
    TEST_ASSERT_FALSE(t.socks);
    TEST_ASSERT_TRUE(t.http_plain);
    TEST_ASSERT_EQUAL_STRING("Example.org", t.host);
    TEST_ASSERT_EQUAL(80, t.port);
    TEST_ASSERT_EQUAL_MEMORY("HEAD HTTP://Example.org HTTP/1.1\r\n", t.replay, t.replay_len);
    TEST_ASSERT_EQUAL(2, rlen);
    TEST_ASSERT_EQUAL_STRING("\r\n", rest);
}

static void http_get_ipv6_literal(void)
{
    proxy_target_t t;
    const char *m1 = "GET http://[2001:db8::1]/p HTTP/1.1\r\n\r\n";
    TEST_ASSERT_EQUAL(0, request_fresh(m1, strlen(m1), &t, NULL, 0, NULL));
    TEST_ASSERT_TRUE(t.http_plain);
    TEST_ASSERT_EQUAL_STRING("2001:db8::1", t.host);
    TEST_ASSERT_EQUAL(80, t.port);
    TEST_ASSERT_EQUAL(19, t.length);
    TEST_ASSERT_EQUAL(4, t.address[0]);

    const char *m2 = "GET http://[2001:db8::1]:8080/p HTTP/1.1\r\n\r\n";
    TEST_ASSERT_EQUAL(0, request_fresh(m2, strlen(m2), &t, NULL, 0, NULL));
    TEST_ASSERT_TRUE(t.http_plain);
    TEST_ASSERT_EQUAL_STRING("2001:db8::1", t.host);
    TEST_ASSERT_EQUAL(8080, t.port);
    TEST_ASSERT_EQUAL(19, t.length);
    TEST_ASSERT_EQUAL(4, t.address[0]);
}

static void http_get_rejects_malformed_requests(void)
{
    static const char *const bad[] = {
        "GET /a HTTP/1.1\r\n\r\n",
        "GET https://a.b/ HTTP/1.1\r\n\r\n",
        "get http://a.b/ HTTP/1.1\r\n\r\n",
        "GET http://a.b/ HTTP/2.0\r\n\r\n",
        "GET http:/// HTTP/1.1\r\n\r\n",
        "GET http://a.b:0/ HTTP/1.1\r\n\r\n",
        "GET http://a.b:65536/ HTTP/1.1\r\n\r\n",
        "GET http://a.b:/ HTTP/1.1\r\n\r\n",
        "GET http://u@a.b/ HTTP/1.1\r\n\r\n",
        "GET http://a\\b/ HTTP/1.1\r\n\r\n",
        "GET http://[a.b]/ HTTP/1.1\r\n\r\n",
        "GET http://a b/ HTTP/1.1\r\n\r\n",
    };
    proxy_target_t t;
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        TEST_ASSERT_NOT_EQUAL(0, request_fresh(bad[i], strlen(bad[i]), &t, NULL, 0, NULL));
    }
    const char nul_req[] = "GET http://a\0b/ HTTP/1.1\r\n\r\n";
    TEST_ASSERT_NOT_EQUAL(0, request_fresh(nul_req, sizeof nul_req - 1, &t, NULL, 0, NULL));

    char huge[PROXY_REPLAY_MAX + 64];
    memcpy(huge, "GET http://a.b/", 15);
    memset(huge + 15, 'x', PROXY_REPLAY_MAX);
    memcpy(huge + 15 + PROXY_REPLAY_MAX, " HTTP/1.1\r\n\r\n", 13);
    TEST_ASSERT_NOT_EQUAL(0, request_fresh(huge, 15 + PROXY_REPLAY_MAX + 13, &t, NULL, 0, NULL));
}

static void direct_via_wifi_keeps_usb_subnet_local(void)
{
    TEST_ASSERT_FALSE(proxy_direct_via_wifi(false, "example.com"));
    TEST_ASSERT_FALSE(proxy_direct_via_wifi(true, "192.168.88.2"));
    TEST_ASSERT_FALSE(proxy_direct_via_wifi(true, "192.168.88.1"));
    TEST_ASSERT_FALSE(proxy_direct_via_wifi(true, NULL));
    TEST_ASSERT_TRUE(proxy_direct_via_wifi(true, "example.com"));
    TEST_ASSERT_TRUE(proxy_direct_via_wifi(true, "10.0.0.2"));
}

static void usb_self_matches_board_ip_only(void)
{
    TEST_ASSERT_TRUE(proxy_usb_self("192.168.88.1"));
    TEST_ASSERT_FALSE(proxy_usb_self("192.168.88.2"));
    TEST_ASSERT_FALSE(proxy_usb_self("192.168.88.3"));
    TEST_ASSERT_FALSE(proxy_usb_self("10.0.0.1"));
    TEST_ASSERT_FALSE(proxy_usb_self("example.com"));
    TEST_ASSERT_FALSE(proxy_usb_self("[::1]"));
    TEST_ASSERT_FALSE(proxy_usb_self(NULL));
    TEST_ASSERT_FALSE(proxy_usb_self(""));
    TEST_ASSERT_TRUE(proxy_usb_local("192.168.88.1"));
    TEST_ASSERT_TRUE(proxy_usb_local("192.168.88.2"));
}

static void local_portal_action_ports_and_self_ip(void)
{
    TEST_ASSERT_EQUAL(PROXY_LOCAL_PORTAL, proxy_local_portal_action("192.168.88.1", 80, "192.168.88.1"));
    TEST_ASSERT_EQUAL(PROXY_LOCAL_PORTAL, proxy_local_portal_action("192.168.88.1", 80, "10.0.0.167"));
    TEST_ASSERT_EQUAL(PROXY_LOCAL_REJECT, proxy_local_portal_action("192.168.88.1", 443, "192.168.88.1"));
    TEST_ASSERT_EQUAL(PROXY_LOCAL_REJECT, proxy_local_portal_action("192.168.88.1", 1080, "192.168.88.1"));
    TEST_ASSERT_EQUAL(PROXY_LOCAL_REJECT, proxy_local_portal_action("192.168.88.1", 8080, NULL));
    TEST_ASSERT_EQUAL(PROXY_LOCAL_PORTAL, proxy_local_portal_action("10.0.0.167", 80, "10.0.0.167"));
    TEST_ASSERT_EQUAL(PROXY_LOCAL_REJECT, proxy_local_portal_action("10.0.0.167", 443, "10.0.0.167"));
    TEST_ASSERT_EQUAL(PROXY_LOCAL_NONE, proxy_local_portal_action("192.168.88.2", 80, "192.168.88.1"));
    TEST_ASSERT_EQUAL(PROXY_LOCAL_NONE, proxy_local_portal_action("192.168.88.2", 8010, "192.168.88.1"));
    TEST_ASSERT_EQUAL(PROXY_LOCAL_NONE, proxy_local_portal_action("10.0.0.2", 80, "192.168.88.1"));
    TEST_ASSERT_EQUAL(PROXY_LOCAL_NONE, proxy_local_portal_action("example.com", 80, "192.168.88.1"));
    TEST_ASSERT_EQUAL(PROXY_LOCAL_NONE, proxy_local_portal_action("2001:db8::1", 80, "192.168.88.1"));
}

static void lan_direct_uses_connected_interface_only(void)
{
    uint32_t sta = inet_addr("10.0.0.167"), mask = inet_addr("255.255.255.0");
    TEST_ASSERT_EQUAL(PROXY_LAN_STA, proxy_lan_path("10.0.0.2", sta, mask));
    TEST_ASSERT_EQUAL(PROXY_LAN_USB, proxy_lan_path("192.168.88.2", sta, mask));
    TEST_ASSERT_EQUAL(PROXY_LAN_USB, proxy_lan_path("192.168.88.2", 0, 0));
    TEST_ASSERT_EQUAL(PROXY_LAN_NONE, proxy_lan_path("10.0.1.2", sta, mask));
    TEST_ASSERT_EQUAL(PROXY_LAN_STA, proxy_lan_path("10.0.1.2", sta, inet_addr("255.255.254.0")));
    TEST_ASSERT_EQUAL(PROXY_LAN_NONE, proxy_lan_path("10.0.0.2", sta, 0));
    TEST_ASSERT_EQUAL(PROXY_LAN_NONE, proxy_lan_path("www.baidu.com", sta, mask));
    TEST_ASSERT_EQUAL(PROXY_LAN_NONE, proxy_lan_path("2001:db8::1", sta, mask));
}

static void relay_pressure_spares_active_and_pending_responses(void)
{
    TEST_ASSERT_FALSE(proxy_relay_can_yield(2999999, true));
    TEST_ASSERT_TRUE(proxy_relay_can_yield(3000000, true));
    TEST_ASSERT_FALSE(proxy_relay_can_yield(3000000, false));
    TEST_ASSERT_FALSE(proxy_relay_can_yield(10000000, false));
}

static void relay_idle_timeout_boundary(void)
{
    TEST_ASSERT_FALSE(proxy_relay_expired(14999999));
    TEST_ASSERT_TRUE(proxy_relay_expired(15000000));
}

static void upload_credit_only_once_on_sta(void)
{
    size_t sent = 0;
    TEST_ASSERT_FALSE(proxy_upload_crossed(&sent, 16384, true));
    TEST_ASSERT_FALSE(proxy_upload_crossed(&sent, 16383, true));
    TEST_ASSERT_TRUE(proxy_upload_crossed(&sent, 1, true));
    TEST_ASSERT_FALSE(proxy_upload_crossed(&sent, 16384, true));
    TEST_ASSERT_EQUAL(32768, sent);
    sent = 0;
    TEST_ASSERT_FALSE(proxy_upload_crossed(&sent, 16384, false));
    TEST_ASSERT_EQUAL(16384, sent);
    TEST_ASSERT_FALSE(proxy_upload_crossed(&sent, 16384, false));
}

static void empty_preconnect_is_inconclusive(void)
{
    TEST_ASSERT_FALSE(proxy_result_known(0, -1));
    TEST_ASSERT_FALSE(proxy_result_known(0, 0));
    TEST_ASSERT_TRUE(proxy_result_known(0, 1));  // server speaks first
    TEST_ASSERT_TRUE(proxy_result_known(1, -1));
    TEST_ASSERT_TRUE(proxy_result_known(512, 0)); // replayed HTTP request
}

static void upload_credit_preserves_outstanding_bytes(void)
{
    TEST_ASSERT_EQUAL(17280, proxy_upload_credit(5760, 5760, 1440));
    TEST_ASSERT_EQUAL(12960, proxy_upload_credit(1440, 5760, 1440));
    TEST_ASSERT_EQUAL(11520, proxy_upload_credit(0, 5760, 1440));
    TEST_ASSERT_EQUAL(65536, proxy_upload_credit(65536, 65536, 1440));
    TEST_ASSERT_EQUAL(12960, proxy_upload_credit(12960, 5760, 1440));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(connect_keeps_tunnel_bytes);
    RUN_TEST(socks_domain);
    RUN_TEST(socks_ip);
    RUN_TEST(invalid_port);
    RUN_TEST(reject_udp);
    RUN_TEST(reject_nul_in_hostname);
    RUN_TEST(rate_idle_and_si_conversion);
    RUN_TEST(rate_ema_and_idle_decay);
    RUN_TEST(rate_independent_directions_and_guards);
    RUN_TEST(gproxy_on_bypasses_rules);
    RUN_TEST(gproxy_off_and_live_toggle);
    RUN_TEST(geoip_lazy_no_rule_zero_dns);
    RUN_TEST(geoip_cache_hit_and_normalize);
    RUN_TEST(geoip_cache_ttl_expiry);
    RUN_TEST(geoip_literal_v4_and_v6_zero_dns);
    RUN_TEST(geoip_out_falls_through_to_proxy);
    RUN_TEST(geoip_dns_failure_negative_cache);
    RUN_TEST(geoip_cache_lru_eviction);
    RUN_TEST(http_get_default_port_and_replay_preserves_headers);
    RUN_TEST(http_get_explicit_port_methods_and_no_path);
    RUN_TEST(http_get_ipv6_literal);
    RUN_TEST(http_get_rejects_malformed_requests);
    RUN_TEST(direct_via_wifi_keeps_usb_subnet_local);
    RUN_TEST(usb_self_matches_board_ip_only);
    RUN_TEST(local_portal_action_ports_and_self_ip);
    RUN_TEST(lan_direct_uses_connected_interface_only);
    RUN_TEST(relay_pressure_spares_active_and_pending_responses);
    RUN_TEST(relay_idle_timeout_boundary);
    RUN_TEST(upload_credit_only_once_on_sta);
    RUN_TEST(upload_credit_preserves_outstanding_bytes);
    RUN_TEST(empty_preconnect_is_inconclusive);
    return UNITY_END();
}
