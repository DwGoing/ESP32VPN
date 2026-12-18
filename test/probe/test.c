#include "unity.h"
#include "probe.h"
#include "tunnel.h"
#include "stream_io.h"
#include <string.h>
static int64_t clock_us, limit;
static int reads;
static node_t node;
void setUp(void) { clock_us = 0; reads = 0; node = (node_t){.port=1}; }
void tearDown(void) { TEST_ASSERT_EQUAL(0, limit); }
static int64_t now(void) { return clock_us; }
void stream_deadline(int64_t end) { limit = end; }
tunnel_t *tunnel_open(const node_t *n, const uint8_t *addr, size_t size)
{
    TEST_ASSERT_EQUAL(19, size);
    TEST_ASSERT_EQUAL_MEMORY("\x03\x0f" "www.gstatic.com" "\x00\x50", addr, size);
    clock_us += 55000;
    return n->port ? (tunnel_t *)&node : NULL;
}
ssize_t tunnel_write(tunnel_t *t, const void *p, size_t n)
{
    TEST_ASSERT_NOT_NULL(t);
    TEST_ASSERT_NOT_NULL(strstr(p, "GET /generate_204 HTTP/1.1\r\n"));
    return n;
}
ssize_t tunnel_read(tunnel_t *t, void *p, size_t n)
{
    TEST_ASSERT_NOT_NULL(t);
    clock_us += node.port == 2 ? 1100000 : 10000;
    if (!reads++) return TUNNEL_CONTROL;
    const char *s = reads == 2 ? "HTTP/1." : node.port == 3 ? "1 200 OK\r\n" : "1 204 No Content\r\n";
    TEST_ASSERT_TRUE(n >= strlen(s));
    memcpy(p, s, strlen(s));
    return strlen(s);
}
void tunnel_close(tunnel_t *t) { (void)t; }
static void ok(void) { TEST_ASSERT_EQUAL(85, probe_node(&node, now)); }
static void timeout(void) { node.port = 2; TEST_ASSERT_EQUAL(PROBE_TIMEOUT, probe_node(&node, now)); }
static void bad_node(void) { node.port = 0; TEST_ASSERT_EQUAL(PROBE_FAILED, probe_node(&node, now)); }
static void not_204(void) { node.port = 3; TEST_ASSERT_EQUAL(PROBE_FAILED, probe_node(&node, now)); }
static void cache_by_identity(void)
{
    latency_t old[] = {{1, PROBE_TIMEOUT}, {3, 42}, {2, PROBE_FAILED}, {4, 3001}};
    TEST_ASSERT_EQUAL(42, cached_latency(3, old, 4));
    TEST_ASSERT_EQUAL(PROBE_TIMEOUT, cached_latency(1, old, 4));
    TEST_ASSERT_EQUAL(PROBE_FAILED, cached_latency(2, old, 4));
    TEST_ASSERT_EQUAL(PROBE_UNKNOWN, cached_latency(4, old, 4));
    TEST_ASSERT_EQUAL(PROBE_UNKNOWN, cached_latency(5, old, 4));
}
int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(cache_by_identity);
    RUN_TEST(ok);
    RUN_TEST(timeout);
    RUN_TEST(bad_node);
    RUN_TEST(not_204);
    return UNITY_END();
}
