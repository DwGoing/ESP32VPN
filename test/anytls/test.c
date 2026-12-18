#include "wire.h"
#include "unity.h"
#include <sys/socket.h>
#include <unistd.h>
#include <string.h>
static int f[2];
static tunnel_t t;
void setUp(void)
{
    TEST_ASSERT_EQUAL(0, socketpair(AF_UNIX, SOCK_STREAM, 0, f));
    t = (tunnel_t){.fd = f[0], .type = NODE_ANYTLS};
}
void tearDown(void)
{
    close(f[0]);
    close(f[1]);
}

static void auth_and_open(void)
{
    const uint8_t addr[] = {1, 127, 0, 0, 1, 0, 80};
    const uint8_t hash[] = {0xba, 0x78, 0x16, 0xbf, 0x8f, 1, 0xcf, 0xea, 0x41, 0x41, 0x40, 0xde,
                            0x5d, 0xae, 0x22, 0x23, 0xb0, 3, 0x61, 0xa3, 0x96, 0x17, 0x7a, 0x9c,
                            0xb4, 0x10, 0xff, 0x61, 0xf2, 0, 0x15, 0xad, 0,    30};
    TEST_ASSERT_EQUAL(0, anytls_start(&t, "abc", addr, sizeof addr));
    uint8_t data[512];
    // Settings + SYN + destination can be exactly 159 bytes including auth.
    // The optional WASTE frame is random and may arrive in another read.
    int k = recv(f[1], data, 71, MSG_WAITALL);
    TEST_ASSERT_EQUAL(71, k);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(hash, data, sizeof hash);
    TEST_ASSERT_EQUAL(4, data[64]);
    size_t off = 71 + be16(data + 69);
    TEST_ASSERT_LESS_OR_EQUAL(sizeof data, off + 21);
    size_t remaining = off + 21 - k;
    TEST_ASSERT_EQUAL(remaining, recv(f[1], data + k, remaining, MSG_WAITALL));
    TEST_ASSERT_EQUAL_UINT8_ARRAY("v=2\n", data + 71, 4);
    const uint8_t open[] = {1, 0, 0, 0, 1, 0, 0, 2, 0, 0, 0, 1, 0, 7, 1, 127, 0, 0, 1, 0, 80};
    TEST_ASSERT_EQUAL_UINT8_ARRAY(open, data + off, 21);
}

static void control_and_fragmented_payload(void)
{
    uint8_t frames[] = {10, 0, 0, 0, 0, 0,   3,   'v', '=', '2', 7, 0, 0, 0, 1, 0, 0,
                        8,  0, 0, 0, 0, 0,   0,   0,   0,   0,   0, 0, 0, 1, 0, 2, 0,
                        0,  0, 1, 0, 3, 'a', 'b', 'c', 3,   0,   0, 0, 1, 0, 0};
    TEST_ASSERT_EQUAL(sizeof frames, write(f[1], frames, sizeof frames));
    uint8_t data[8];
    for (int i = 0; i < 4; i++)
        TEST_ASSERT_EQUAL(TUNNEL_CONTROL, tunnel_read(&t, data, 1));
    TEST_ASSERT_EQUAL(7, read(f[1], data, 7));
    TEST_ASSERT_EQUAL(9, data[0]);
    TEST_ASSERT_EQUAL(1, tunnel_read(&t, data, 1));
    TEST_ASSERT_EQUAL(2, tunnel_read(&t, data + 1, 7));
    TEST_ASSERT_EQUAL_UINT8_ARRAY("abc", data, 3);
    TEST_ASSERT_EQUAL(0, tunnel_read(&t, data, 1));
}

static void reject_wrong_stream(void)
{
    uint8_t frame[] = {2, 0, 0, 0, 2, 0, 1, 42};
    write(f[1], frame, sizeof frame);
    TEST_ASSERT_EQUAL(-1, tunnel_read(&t, frame, 1));
}

static void send_payload(void)
{
    uint8_t out[10], want[] = {2, 0, 0, 0, 1, 0, 3, 'a', 'b', 'c'};
    TEST_ASSERT_EQUAL(3, tunnel_write(&t, "abc", 3));
    TEST_ASSERT_EQUAL(10, read(f[1], out, 10));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(want, out, sizeof want);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(auth_and_open);
    RUN_TEST(control_and_fragmented_payload);
    RUN_TEST(reject_wrong_stream);
    RUN_TEST(send_payload);
    return UNITY_END();
}
