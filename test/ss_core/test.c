#include <stdio.h>
#include "unity.h"
#include "ss_aead.h"
#include "sta_dns.h"
#include "egress.h"
#include <string.h>
#include "vectors.h"

static uint8_t salt[32];
void setUp(void) { for (int i = 0; i < 32; i++) salt[i] = i; }
void tearDown(void) {}

static void cipher_whitelist(void)
{
    ss_cipher_t cipher;
    TEST_ASSERT_NOT_EQUAL(ESP_OK, ss_cipher_parse("aes-128-cfb", &cipher));
    TEST_ASSERT_NOT_EQUAL(ESP_OK, ss_cipher_parse("2022-blake3-aes-128-gcm", &cipher));
    const char *names[] = {"aes-128-gcm", "aes-256-gcm", "chacha20-ietf-poly1305"};
    for (int i = 0; i < 3; ++i) {
        TEST_ASSERT_EQUAL(ESP_OK, ss_cipher_parse(names[i], &cipher));
        TEST_ASSERT_EQUAL(i, cipher);
    }
    TEST_ASSERT_EQUAL(ESP_OK, ss_cipher_parse("chacha20-poly1305", &cipher));
    TEST_ASSERT_EQUAL(SS_CHACHA20_POLY1305, cipher);
}

static void header_then_payload(void)
{
    for (int i = 0; i < 3; i++) {
        ss_box_t b;
        uint8_t frame[37];
        char hex[75];
        TEST_ASSERT_EQUAL(0, ss_box_init(&b, i, "fixture", salt));
        TEST_ASSERT_EQUAL(37, ss_encode(&b, (const uint8_t *)"abc", 3, frame));
        for (int j = 0; j < 37; j++) sprintf(hex + j*2, "%02x", frame[j]);
        TEST_ASSERT_EQUAL_STRING(vectors[i], hex);
        ss_box_free(&b);
    }
}

static void authenticate_both_records(void)
{
    for (int i = 0; i < 3; i++) {
        ss_box_t tx, rx;
        uint8_t frame[37], plain[3];
        TEST_ASSERT_EQUAL(0, ss_box_init(&tx, i, "fixture", salt));
        TEST_ASSERT_EQUAL(0, ss_box_init(&rx, i, "fixture", salt));
        TEST_ASSERT_LESS_THAN(0, ss_encode(&tx, plain, 16384, frame));
        for (int j = 0; j < 130; j++) {
            TEST_ASSERT_EQUAL(37, ss_encode(&tx, (const uint8_t *)"abc", 3, frame));
            TEST_ASSERT_EQUAL(3, ss_length(&rx, frame));
            TEST_ASSERT_EQUAL(0, ss_decode(&rx, frame + 18, 3, plain));
            TEST_ASSERT_EQUAL_MEMORY("abc", plain, 3);
        }
        ss_encode(&tx, plain, 3, frame);
        frame[36] ^= 1;
        TEST_ASSERT_EQUAL(3, ss_length(&rx, frame));
        TEST_ASSERT_NOT_EQUAL(0, ss_decode(&rx, frame + 18, 3, plain));
        ss_box_free(&rx);
        ss_box_free(&tx);
        TEST_ASSERT_EQUAL(0, ss_box_init(&rx, i, "fixture", salt));
        TEST_ASSERT_LESS_THAN(0, ss_length(&rx, frame));
        ss_box_free(&rx);
    }
}

static void reject_invalid_stream_before_connect(void)
{
    ss_stream_t *s = NULL;
    ss_cfg_t cfg = {"127.0.0.1", 8388, "fixture", SS_2022_RESERVED};
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, ss_stream_open(&cfg, &s));
    TEST_ASSERT_NULL(s);
    cfg.cipher = SS_AES_256_GCM;
    cfg.port = 0;
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, ss_stream_open(&cfg, &s));
    ss_stream_close(s);
}

static void sta_resolver(void)
{
    uint8_t q[STA_DNS_QUERY], answer[512];
    TEST_ASSERT_EQUAL(0, sta_dns_query(q, 1, ""));
    TEST_ASSERT_EQUAL(0, sta_dns_query(q, 1, "a..b"));
    TEST_ASSERT_EQUAL(0, sta_dns_query(q, 1, "0123456789012345678901234567890123456789012345678901234567890123"));
    size_t len = sta_dns_query(q, 0x1234, "node.test.");
    const uint8_t question[] = {0x12,0x34,1,0,0,1,0,0,0,0,0,0,4,'n','o','d','e',4,'t','e','s','t',0,0,1,0,1};
    TEST_ASSERT_EQUAL(sizeof question, len);
    TEST_ASSERT_EQUAL_MEMORY(question, q, len);
    const uint8_t records[] = {
        0xc0,12,0,5,0,1,0,0,0,1,0,4,1,'a',0xc0,17,
        0xc0,39,0,1,0,1,0,0,0,1,0,4,192,0,2,1
    };
    memcpy(answer, q, len);
    answer[2] = 0x81;
    answer[7] = 2;
    memcpy(answer+len, records, sizeof records);
    size_t total = len+sizeof records;
    uint32_t ip = sta_dns_answer(q, len, answer, total);
    TEST_ASSERT_EQUAL_MEMORY(answer+total-4, &ip, 4);
    for (size_t i = 0; i < total; i++)
        TEST_ASSERT_EQUAL(0, sta_dns_answer(q, len, answer, i));
    const size_t corrupt[] = {0, 2, 13, len+1, len+13+2, len+17, total-5};
    for (unsigned i = 0; i < sizeof corrupt/sizeof *corrupt; ++i) {
        answer[corrupt[i]] ^= 2;
        TEST_ASSERT_EQUAL(0, sta_dns_answer(q, len, answer, total));
        answer[corrupt[i]] ^= 2;
    }
}

static void sta_ntp_reply_parser(void)
{
    /* Unix 1766146800 -> NTP 3975135600 (0xECEED170) */
    const uint32_t expected_unix = 1766146800u;
    const uint32_t ntp_sec = expected_unix + 2208988800u;
    uint8_t pkt[48] = {0};
    pkt[0] = (0u << 6) | (4u << 3) | 4u; /* LI=0, VN=4, Mode=4 (server) */
    pkt[1] = 2;                          /* Stratum=2 */
    pkt[40] = (uint8_t)(ntp_sec >> 24);
    pkt[41] = (uint8_t)(ntp_sec >> 16);
    pkt[42] = (uint8_t)(ntp_sec >> 8);
    pkt[43] = (uint8_t)ntp_sec;

    uint32_t out = 0;
    TEST_ASSERT_TRUE(sta_ntp_parse(pkt, sizeof pkt, &out));
    TEST_ASSERT_EQUAL_UINT32(expected_unix, out);

    TEST_ASSERT_FALSE(sta_ntp_parse(NULL, sizeof pkt, &out));
    TEST_ASSERT_FALSE(sta_ntp_parse(pkt, sizeof pkt, NULL));
    TEST_ASSERT_FALSE(sta_ntp_parse(pkt, 47, &out));

    /* LI=3 (unsynchronized) */
    pkt[0] = (3u << 6) | (4u << 3) | 4u;
    TEST_ASSERT_FALSE(sta_ntp_parse(pkt, sizeof pkt, &out));

    /* Mode=3 (client, not server) */
    pkt[0] = (0u << 6) | (4u << 3) | 3u;
    TEST_ASSERT_FALSE(sta_ntp_parse(pkt, sizeof pkt, &out));

    /* Stratum=0 (kiss-o'-death) */
    pkt[0] = (0u << 6) | (4u << 3) | 4u;
    pkt[1] = 0;
    TEST_ASSERT_FALSE(sta_ntp_parse(pkt, sizeof pkt, &out));

    /* Pre-1700000000 timestamp */
    pkt[1] = 2;
    uint32_t old_ntp = 1699999999u + 2208988800u;
    pkt[40] = (uint8_t)(old_ntp >> 24);
    pkt[41] = (uint8_t)(old_ntp >> 16);
    pkt[42] = (uint8_t)(old_ntp >> 8);
    pkt[43] = (uint8_t)old_ntp;
    TEST_ASSERT_FALSE(sta_ntp_parse(pkt, sizeof pkt, &out));
}

static void egress_mode_and_usb_exceptions(void)
{
    egress_state_t s = {0};
    TEST_ASSERT_EQUAL(HOST_FIRST, egress_path(s, false, false, true));
    TEST_ASSERT_EQUAL(USB_ONLY, egress_path(s, false, false, false));
    TEST_ASSERT_EQUAL(STA_ONLY, egress_path(s, true, false, false));
    TEST_ASSERT_EQUAL(USB_ONLY, egress_path(s, true, true, true));
    s = egress_fallback(s, 0, true, 1);
    TEST_ASSERT_EQUAL(USB_ONLY, egress_path(s, false, true, true));
    TEST_ASSERT_EQUAL(STA_ONLY, egress_path(s, false, false, true));
    TEST_ASSERT_EQUAL(USB_ONLY, egress_path(s, false, false, false));
}

static void egress_requires_working_sta(void)
{
    egress_state_t s = egress_fallback((egress_state_t){0}, 0, false, 10);
    TEST_ASSERT_EQUAL(HOST_FIRST, egress_path(s, false, false, true));
    TEST_ASSERT_FALSE(egress_due(s, 100000000));
    s = egress_fallback(s, 0, true, 20);
    s = egress_fallback(s, 0, true, 1000);
    TEST_ASSERT_FALSE(egress_due(s, 60000019));
    TEST_ASSERT_TRUE(egress_due(s, 60000020));
}

static void egress_recovery_requires_consecutive_probes(void)
{
    egress_state_t s = egress_fallback((egress_state_t){0}, 0, true, 0);
    s = egress_probed(s, s.generation, true, 59999999);
    TEST_ASSERT_FALSE(s.confirming);
    s = egress_probed(s, s.generation, true, 60000000);
    TEST_ASSERT_TRUE(s.confirming);
    TEST_ASSERT_FALSE(egress_due(s, 61999999));
    s = egress_probed(s, s.generation, false, 62000000);
    TEST_ASSERT_FALSE(s.confirming);
    TEST_ASSERT_FALSE(egress_due(s, 121999999));
    s = egress_probed(s, s.generation, true, 122000000);
    TEST_ASSERT_EQUAL(STA_ONLY, egress_path(s, false, false, true));
    s = egress_probed(s, s.generation, true, 124000000);
    TEST_ASSERT_EQUAL(HOST_FIRST, egress_path(s, false, false, true));
    TEST_ASSERT_FALSE(egress_due(s, 200000000));
    s = egress_fallback(s, 0, true, 200000001);
    TEST_ASSERT_EQUAL(HOST_FIRST, egress_path(s, false, false, true));
}

static void egress_manual_change_discards_old_results(void)
{
    egress_state_t s = egress_fallback((egress_state_t){0}, 0, true, 1);
    uint32_t old = s.generation;
    s = egress_reset(s);
    s = egress_fallback(s, old, true, 2);
    TEST_ASSERT_EQUAL(HOST_FIRST, egress_path(s, false, false, true));
    s = egress_fallback(s, s.generation, true, 3);
    s = egress_probed(s, old, true, 70000000);
    TEST_ASSERT_FALSE(s.confirming);
    TEST_ASSERT_TRUE(egress_due(s, 70000000));
}

static void egress_rtt_tolerance_and_sampling(void)
{
    egress_state_t s = {0};
    TEST_ASSERT_TRUE(egress_sample_due(s, 0));
    s = egress_sample(s, 0, 59, 10, true, 0);
    TEST_ASSERT_EQUAL_STRING("tolerance", s.reason);
    TEST_ASSERT_FALSE(egress_sample_due(s, 59999999));
    TEST_ASSERT_EQUAL(0, s.switches);
    s = egress_sample(s, 0, 60, 10, true, 60000000);
    TEST_ASSERT_EQUAL_STRING("sta_faster", s.reason);
    TEST_ASSERT_EQUAL(STA_ONLY, egress_path(s, false, false, true));
    TEST_ASSERT_EQUAL(1, s.switches);
    s = egress_sample(s, 1, 10, 59, true, s.probe_at);
    TEST_ASSERT_FALSE(s.confirming);
    TEST_ASSERT_EQUAL_STRING("tolerance", s.reason);
    TEST_ASSERT_EQUAL(1, s.switches);
    s = egress_sample(s, 1, 10, 60, true, s.probe_at);
    TEST_ASSERT_TRUE(s.confirming);
    TEST_ASSERT_EQUAL(1, s.switches);
    s = egress_sample(s, 1, 10, 60, true, s.probe_at);
    TEST_ASSERT_EQUAL_STRING("host_faster", s.reason);
    TEST_ASSERT_EQUAL(10, s.host_ms);
    TEST_ASSERT_EQUAL(60, s.sta_ms);
    TEST_ASSERT_EQUAL(2, s.switches);
    TEST_ASSERT_EQUAL(HOST_FIRST, egress_path(s, false, false, true));
}

static void egress_probe_failures_and_recovery(void)
{
    egress_state_t s = egress_sample((egress_state_t){0}, 0, -1, 1, false, 0);
    TEST_ASSERT_FALSE(s.probe_at);
    s = egress_sample(s, 0, 120, -1, true, s.sample_at);
    TEST_ASSERT_FALSE(s.probe_at);
    s = egress_sample(s, 0, -1, -1, false, s.sample_at);
    TEST_ASSERT_FALSE(s.switches);
    s = egress_fallback(s, 0, true, s.sample_at);
    TEST_ASSERT_EQUAL_STRING("dial_fallback", s.reason);
    s = egress_sample(s, 1, 100, 10, true, s.probe_at);
    TEST_ASSERT_FALSE(s.confirming);
    s = egress_sample(s, 1, 12, 10, true, s.probe_at);
    TEST_ASSERT_TRUE(s.confirming);
    s = egress_sample(s, 1, 12, 10, false, s.probe_at);
    TEST_ASSERT_FALSE(s.confirming);
    TEST_ASSERT_EQUAL_STRING("node_unreachable", s.reason);
    s = egress_sample(s, 1, 12, 10, true, s.probe_at);
    TEST_ASSERT_TRUE(s.confirming);
    s = egress_sample(s, 1, 12, 10, true, s.probe_at);
    TEST_ASSERT_EQUAL_STRING("host_recovered", s.reason);
    TEST_ASSERT_EQUAL(2, s.switches);
}

static void egress_rtt_sta_failure(void)
{
    egress_state_t s = egress_sample((egress_state_t){0}, 0, 90, 10, true, 0);
    s = egress_sample(s, 1, -1, -1, false, s.probe_at);
    TEST_ASSERT_FALSE(s.confirming);
    s = egress_sample(s, 1, 90, -1, true, s.probe_at);
    TEST_ASSERT_TRUE(s.confirming);
    s = egress_sample(s, 1, 90, 10, true, s.probe_at);
    TEST_ASSERT_FALSE(s.confirming);
    TEST_ASSERT_EQUAL(1, s.switches);
    s = egress_sample(s, 1, 90, -1, true, s.probe_at);
    s = egress_sample(s, 1, 90, -1, true, s.probe_at);
    TEST_ASSERT_EQUAL(2, s.switches);
    TEST_ASSERT_FALSE(s.probe_at);
}

static void egress_interrupt_only_on_switch(void)
{
    egress_state_t s = egress_fallback((egress_state_t){0}, 0, false, 0);
    TEST_ASSERT_FALSE(egress_interrupt(0, s.switches, false));
    s = egress_fallback(s, 0, true, 10);
    TEST_ASSERT_TRUE(egress_interrupt(0, s.switches, false));
    TEST_ASSERT_FALSE(egress_interrupt(0, s.switches, true));
    s = egress_fallback(s, 0, true, 20);
    TEST_ASSERT_FALSE(egress_interrupt(1, s.switches, false));
    s = egress_mode_changed(s, true); // auto STA -> pinned STA
    TEST_ASSERT_FALSE(egress_interrupt(1, s.switches, false));
    TEST_ASSERT_EQUAL(2, s.generation);
    s = egress_sample(s, 1, 100, 1, true, 70000000);
    TEST_ASSERT_EQUAL(-1, s.host_ms);
    TEST_ASSERT_EQUAL(-1, s.sta_ms);
    TEST_ASSERT_FALSE(s.probe_at);
    s = egress_mode_changed(s, false);
    TEST_ASSERT_TRUE(egress_interrupt(1, s.switches, false));
    s = egress_mode_changed(s, true);
    TEST_ASSERT_TRUE(egress_interrupt(2, s.switches, false));
}

static void egress_literal_probe_budget_split(void)
{
    TEST_ASSERT_EQUAL(1500, egress_probe_primary_ms(3000));
    TEST_ASSERT_EQUAL(1, egress_probe_primary_ms(1));
    TEST_ASSERT_EQUAL(0, egress_probe_primary_ms(0));
    TEST_ASSERT_EQUAL(0, egress_probe_primary_ms(-50));

    TEST_ASSERT_EQUAL(2900, egress_probe_remaining_ms(1000000, 1100000, 3000));
    TEST_ASSERT_EQUAL(1500, egress_probe_remaining_ms(1000000, 2500000, 3000));
    TEST_ASSERT_EQUAL(0, egress_probe_remaining_ms(1000000, 4000000, 3000));
    TEST_ASSERT_EQUAL(0, egress_probe_remaining_ms(1000000, 5000000, 3000));
    TEST_ASSERT_EQUAL(3000, egress_probe_remaining_ms(2000000, 1000000, 3000));
    TEST_ASSERT_EQUAL(0, egress_probe_remaining_ms(1000000, 1000000, 0));
    TEST_ASSERT_EQUAL(0, egress_probe_remaining_ms(1000000, 1000000, -10));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(egress_mode_and_usb_exceptions);
    RUN_TEST(egress_requires_working_sta);
    RUN_TEST(egress_recovery_requires_consecutive_probes);
    RUN_TEST(egress_manual_change_discards_old_results);
    RUN_TEST(egress_literal_probe_budget_split);
    RUN_TEST(egress_rtt_tolerance_and_sampling);
    RUN_TEST(egress_probe_failures_and_recovery);
    RUN_TEST(egress_rtt_sta_failure);
    RUN_TEST(egress_interrupt_only_on_switch);
    RUN_TEST(sta_resolver);
    RUN_TEST(sta_ntp_reply_parser);
    RUN_TEST(header_then_payload);
    RUN_TEST(cipher_whitelist);
    RUN_TEST(authenticate_both_records);
    RUN_TEST(reject_invalid_stream_before_connect);
    return UNITY_END();
}
