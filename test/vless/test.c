#include "unity.h"
#include "tunnel.h"
#include "wire.h"
#include <unistd.h>
#include <sys/socket.h>
#include <string.h>

void setUp(void) {}
void tearDown(void) {}
static const node_t node = {.type = NODE_VLESS, .uuid = "00112233-4455-6677-8899-aabbccddeeff"};
static const uint8_t dest[] = {3, 3, 'a', '.', 'b', 1, 187};

static void tcp_header(void)
{
    uint8_t out[320];
    const uint8_t expected[] = {0,   0,   17,  34,  51, 68, 85, 102, 119, 136, 153, 170, 187,
                                204, 221, 238, 255, 0,  1,  1,  187, 2,   3,   'a', '.', 'b'};
    TEST_ASSERT_EQUAL(sizeof expected, vless_header(&node, dest, sizeof dest, out));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, out, sizeof expected);
    TEST_ASSERT_EQUAL(-1, vless_header(&node, dest, sizeof dest - 1, out));
    node_t n = node;
    n.uuid[1] = 'z';
    TEST_ASSERT_EQUAL(-1, vless_header(&n, dest, sizeof dest, out));
}

static void vision(void)
{
    node_t n = node;
    strcpy(n.flow, "xtls-rprx-vision");
    n.tls = true;
    uint8_t out[320];
    TEST_ASSERT_EQUAL(44, vless_header(&n, dest, sizeof dest, out));
    TEST_ASSERT_EQUAL_UINT8_ARRAY("\x12\x0a\x10xtls-rprx-vision", out + 17, 19);
    int f[2];
    TEST_ASSERT_EQUAL(0, socketpair(AF_UNIX, SOCK_STREAM, 0, f));
    tunnel_t t = {.fd = f[0]};
    TEST_ASSERT_EQUAL(0, vless_start(&t, &n, dest, sizeof dest));
    uint8_t data[64] = {0, 1, 0xff};
    memcpy(data + 3, out + 1, 16);
    uint8_t blocks[] = {0, 0, 2, 0, 1, 'a', 'b', 0, 1, 0, 1, 0, 0, 'c', 'd'};
    memcpy(data + 19, blocks, sizeof blocks);
    TEST_ASSERT_EQUAL(34, write(f[1], data, 34));
    for (int i = 0; i < 4; i++) {
        int k;
        do k = vless_read(&t, out, 1); while (k == TUNNEL_CONTROL);
        TEST_ASSERT_EQUAL(1, k);
        TEST_ASSERT_EQUAL('a' + i, out[0]);
    }
    close(f[0]);
    close(f[1]);
}

static void yield_after_padding(void)
{
    int f[2];
    TEST_ASSERT_EQUAL(0, socketpair(AF_UNIX, SOCK_STREAM, 0, f));
    tunnel_t t = {.fd=f[0], .vision=true, .padding=2};
    write(f[1],"xx",2);
    shutdown(f[1],SHUT_WR);
    uint8_t c;
    TEST_ASSERT_EQUAL(TUNNEL_CONTROL, vless_read(&t,&c,1));
    close(f[0]); close(f[1]);
}

static void empty_vision_block(void)
{
    int f[2];
    TEST_ASSERT_EQUAL(0, socketpair(AF_UNIX, SOCK_STREAM, 0, f));
    tunnel_t t = {.fd=f[0], .vision=true};
    write(f[1],"\0\0\0\0\0",5);
    shutdown(f[1],SHUT_WR);
    uint8_t c;
    TEST_ASSERT_EQUAL(TUNNEL_CONTROL, vless_read(&t,&c,1));
    close(f[0]); close(f[1]);
}

static void reject_wrong_response(void)
{
    int f[2];
    TEST_ASSERT_EQUAL(0, socketpair(AF_UNIX, SOCK_STREAM, 0, f));
    tunnel_t t = {.fd = f[0]};
    TEST_ASSERT_EQUAL(0, vless_start(&t, &node, dest, sizeof dest));
    TEST_ASSERT_EQUAL(3, write(f[1], "\1\0x", 3));
    uint8_t b;
    TEST_ASSERT_EQUAL(-1, vless_read(&t, &b, 1));
    close(f[0]);
    close(f[1]);
}

static void reality_auth(void)
{
    uint8_t secret[32], auth[32], hello[71] = {0};
    const uint8_t want[] = {0x76, 0x0b, 0x01, 0x0d, 0xad, 0xcb, 0xac, 0xba, 0x50, 0x6b, 0x55,
                            0x76, 0x89, 0x45, 0x5e, 0x05, 0x9b, 0x44, 0x40, 0x83, 0xc7, 0x49,
                            0x14, 0xb7, 0x5a, 0x2e, 0x79, 0xf3, 0x1f, 0xe8, 0x37, 0xf3};
    node_t n = {.public_key = "AQIDBAUGBwgJCgsMDQ4PEBESExQVFhcYGRobHB0eHyA", .short_id = "00112233"};
    for (int i = 0; i < 32; i++)
        secret[i] = hello[6 + i] = i;
    hello[38] = 32;
    TEST_ASSERT_EQUAL(0, reality_seal(&n, secret, 0x66000000, hello, sizeof hello, auth));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(want, hello + 39, 32);
    strcpy(n.short_id, "123");
    TEST_ASSERT_NOT_EQUAL(0, reality_seal(&n, secret, 0x66000000, hello, sizeof hello, auth));
    n.short_id[0] = 0;
    strcpy(n.public_key, "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA");
    TEST_ASSERT_NOT_EQUAL(0, reality_seal(&n, secret, 0x66000000, hello, sizeof hello, auth));
}

static void reject_fallback_server(void)
{
    int f[2];
    TEST_ASSERT_EQUAL(0, socketpair(AF_UNIX, SOCK_STREAM, 0, f));
    node_t n = {.tls = true,
                .sni = "test.invalid",
                .public_key = "AQIDBAUGBwgJCgsMDQ4PEBESExQVFhcYGRobHB0eHyA"};
    tunnel_t t = {.fd = f[0]};
    uint8_t alert[] = {21, 3, 3, 0, 2, 2, 40};
    TEST_ASSERT_EQUAL(7, write(f[1], alert, 7));
    shutdown(f[1], SHUT_WR);
    TEST_ASSERT_NOT_EQUAL(0, reality_open(&t, &n));
    uint8_t hello[512];
    TEST_ASSERT_GREATER_THAN(100, read(f[1], hello, sizeof hello));
    TEST_ASSERT_EQUAL(22, hello[0]);
    TEST_ASSERT_EQUAL(1, hello[5]);
    TEST_ASSERT_EQUAL(32, hello[43]);
    reality_free(t.reality);
    close(f[0]);
    close(f[1]);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(tcp_header);
    RUN_TEST(reality_auth);
    RUN_TEST(reject_fallback_server);
    RUN_TEST(vision);
    RUN_TEST(yield_after_padding);
    RUN_TEST(empty_vision_block);
    RUN_TEST(reject_wrong_response);
    return UNITY_END();
}
