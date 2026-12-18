#include "unity.h"
#include "tunnel.h"
#include "ss_aead.h"
#include <arpa/inet.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include <psa/crypto.h>

static int listener, peer;
static node_t n;
static tunnel_t *t;
static const uint8_t dst[] = {1, 127, 0, 0, 1, 0, 80};

void setUp(void)
{
    n = (node_t){
        .host = "127.0.0.1", .password = "abc", .uuid = "00112233-4455-6677-8899-aabbccddeeff"};
    listener = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t len = sizeof a;
    TEST_ASSERT_EQUAL(0, bind(listener, (struct sockaddr *)&a, sizeof a));
    TEST_ASSERT_EQUAL(0, listen(listener, 1));
    TEST_ASSERT_EQUAL(0, getsockname(listener, (struct sockaddr *)&a, &len));
    n.port = ntohs(a.sin_port);
    peer = -1;
    t = NULL;
}
void tearDown(void)
{
    tunnel_close(t);
    if (peer >= 0) close(peer);
    close(listener);
}
static void exchange(node_type_t type)
{
    n.type = type;
    t = tunnel_open(&n, dst, sizeof dst);
    TEST_ASSERT_NOT_NULL(t);
    TEST_ASSERT_GREATER_OR_EQUAL(0, tunnel_fd(t));
    TEST_ASSERT_EQUAL(4, tunnel_write(t, "ping", 4));
    if (type != NODE_ANYTLS) peer = accept(listener, NULL, NULL);
}
static void check_reply(void)
{
    char out[4];
    ssize_t k;
    do
        k = tunnel_read(t, out, 2);
    while (k == TUNNEL_CONTROL);
    TEST_ASSERT_EQUAL(2, k);
    TEST_ASSERT_EQUAL(2, tunnel_read(t, out + 2, 2));
    TEST_ASSERT_EQUAL_MEMORY("pong", out, 4);
}
static void ss(void)
{
    exchange(NODE_SS);
    uint8_t data[16 + 41 + 38], addr[7], salt[16] = {0};
    TEST_ASSERT_EQUAL(sizeof data, recv(peer, data, sizeof data, MSG_WAITALL));
    ss_box_t rx, tx;
    TEST_ASSERT_EQUAL(0, ss_box_init(&rx, SS_AES_128_GCM, "abc", data));
    TEST_ASSERT_EQUAL(7, ss_length(&rx, data + 16));
    TEST_ASSERT_EQUAL(0, ss_decode(&rx, data + 34, 7, addr));
    TEST_ASSERT_EQUAL_MEMORY(dst, addr, sizeof dst);
    TEST_ASSERT_EQUAL(4, ss_length(&rx, data + 57));
    TEST_ASSERT_EQUAL(0, ss_decode(&rx, data + 75, 4, addr));
    TEST_ASSERT_EQUAL_MEMORY("ping", addr, 4);
    ss_box_free(&rx);
    TEST_ASSERT_EQUAL(0, ss_box_init(&tx, SS_AES_128_GCM, "abc", salt));
    TEST_ASSERT_EQUAL(38, ss_encode(&tx, (uint8_t *)"pong", 4, data));
    ss_box_free(&tx);
    write(peer, salt, 16);
    write(peer, data, 38);
    check_reply();
}
static void vless(void)
{
    exchange(NODE_VLESS);
    uint8_t data[30];
    TEST_ASSERT_EQUAL(30, recv(peer, data, sizeof data, MSG_WAITALL));
    TEST_ASSERT_EQUAL_MEMORY("\1\0\x50\1\x7f\0\0\1ping", data + 18, 12);
    write(peer, "\0\0pong", 6);
    check_reply();
}
static void reject_untrusted_tls(void)
{
    n.type = NODE_ANYTLS;
    n.port = atoi(getenv("ANYTLS_PORT"));
    TEST_ASSERT_NULL(tunnel_open(&n, dst, sizeof dst));
}

static void anytls(void)
{
    n.port = atoi(getenv("ANYTLS_PORT"));
    n.insecure = true;
    exchange(NODE_ANYTLS);
    check_reply();
}
static void anytls_resumes_session(void)
{
    n.port = atoi(getenv("ANYTLS_PORT"));
    n.insecure = true;
    exchange(NODE_ANYTLS);
    check_reply();
}
static void reject_untrusted_after_insecure_cache(void)
{
    n.type = NODE_ANYTLS;
    n.port = atoi(getenv("ANYTLS_PORT"));
    n.insecure = false;
    TEST_ASSERT_NULL(tunnel_open(&n, dst, sizeof dst));
}
static void unknown(void)
{
    n.type = (node_type_t)99;
    TEST_ASSERT_NULL(tunnel_open(&n, dst, sizeof dst));
}
int main(void)
{
    psa_crypto_init();
    UNITY_BEGIN();
    RUN_TEST(ss);
    RUN_TEST(vless);
    RUN_TEST(reject_untrusted_tls);
    RUN_TEST(anytls);
    RUN_TEST(anytls_resumes_session);
    RUN_TEST(reject_untrusted_after_insecure_cache);
    RUN_TEST(unknown);
    return UNITY_END();
}
