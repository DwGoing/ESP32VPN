#include "unity.h"
#include "geoip.h"
#include <arpa/inet.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

void setUp(void) {}
void tearDown(void) {}

static geoip_ip_t make_v4(const char *s)
{
    geoip_ip_t ip = {.len = 4};
    TEST_ASSERT_EQUAL(1, inet_pton(AF_INET, s, ip.bytes));
    return ip;
}

static geoip_ip_t make_v6(const char *s)
{
    geoip_ip_t ip = {.len = 16};
    TEST_ASSERT_EQUAL(1, inet_pton(AF_INET6, s, ip.bytes));
    return ip;
}

static void v4_in_out(void)
{
    const char *txt = "192.168.0.0/16\n10.0.0.0/8\n1.2.3.4/32\n";
    geoip_db_t db = {0};
    TEST_ASSERT_EQUAL(ESP_OK, geoip_parse_text(txt, strlen(txt), &db));
    TEST_ASSERT_EQUAL_UINT32(3, db.v4_count);
    TEST_ASSERT_EQUAL_UINT32(0, db.v6_count);

    geoip_ip_t a = make_v4("192.168.0.0");
    geoip_ip_t b = make_v4("192.168.255.255");
    geoip_ip_t c = make_v4("192.167.255.255");
    geoip_ip_t d = make_v4("192.169.0.0");
    geoip_ip_t e = make_v4("10.123.45.67");
    geoip_ip_t f = make_v4("1.2.3.4");
    geoip_ip_t g = make_v4("1.2.3.5");
    geoip_ip_t h = make_v4("8.8.8.8");

    TEST_ASSERT_TRUE(geoip_lookup(&db, &a));
    TEST_ASSERT_TRUE(geoip_lookup(&db, &b));
    TEST_ASSERT_FALSE(geoip_lookup(&db, &c));
    TEST_ASSERT_FALSE(geoip_lookup(&db, &d));
    TEST_ASSERT_TRUE(geoip_lookup(&db, &e));
    TEST_ASSERT_TRUE(geoip_lookup(&db, &f));
    TEST_ASSERT_FALSE(geoip_lookup(&db, &g));
    TEST_ASSERT_FALSE(geoip_lookup(&db, &h));
    geoip_free(&db);

    const char *all0 = "0.0.0.0/0\n";
    TEST_ASSERT_EQUAL(ESP_OK, geoip_parse_text(all0, strlen(all0), &db));
    TEST_ASSERT_TRUE(geoip_lookup(&db, &h));
    geoip_free(&db);
}

static void v6_literal(void)
{
    const char *txt = "2001:db8::/32\n2400:3200::/32\n::1/128\n";
    geoip_db_t db = {0};
    TEST_ASSERT_EQUAL(ESP_OK, geoip_parse_text(txt, strlen(txt), &db));
    TEST_ASSERT_EQUAL_UINT32(0, db.v4_count);
    TEST_ASSERT_EQUAL_UINT32(3, db.v6_count);

    geoip_ip_t a = make_v6("2001:db8::1");
    geoip_ip_t b = make_v6("2001:db9::1");
    geoip_ip_t c = make_v6("2400:3200:ffff::1");
    geoip_ip_t d = make_v6("::1");
    geoip_ip_t e = make_v6("::2");
    geoip_ip_t v4 = make_v4("192.168.1.1");

    TEST_ASSERT_TRUE(geoip_lookup(&db, &a));
    TEST_ASSERT_FALSE(geoip_lookup(&db, &b));
    TEST_ASSERT_TRUE(geoip_lookup(&db, &c));
    TEST_ASSERT_TRUE(geoip_lookup(&db, &d));
    TEST_ASSERT_FALSE(geoip_lookup(&db, &e));
    TEST_ASSERT_FALSE(geoip_lookup(&db, &v4));
    geoip_free(&db);

    const char *v4only = "192.168.0.0/16\n";
    TEST_ASSERT_EQUAL(ESP_OK, geoip_parse_text(v4only, strlen(v4only), &db));
    TEST_ASSERT_FALSE(geoip_lookup(&db, &a));
    geoip_free(&db);
}

static void lenient_parse(void)
{
    const char *mixed =
        "# comment line\r\n"
        "\n"
        "   \t  \r\n"
        "not-a-cidr\n"
        "999.0.0.1/24\n"
        "1.2.3.4/33\n"
        "::1/129\n"
        "1.2.3.4/\n"
        "/24\n"
        "  223.5.5.0/24  # alidns\r\n"
        "  2400:3200::/32 # alidns v6\n";
    geoip_db_t db = {0};
    TEST_ASSERT_EQUAL(ESP_OK, geoip_parse_text(mixed, strlen(mixed), &db));
    TEST_ASSERT_EQUAL_UINT32(1, db.v4_count);
    TEST_ASSERT_EQUAL_UINT32(1, db.v6_count);

    geoip_ip_t v4in = make_v4("223.5.5.5");
    geoip_ip_t v6in = make_v6("2400:3200::1");
    TEST_ASSERT_TRUE(geoip_lookup(&db, &v4in));
    TEST_ASSERT_TRUE(geoip_lookup(&db, &v6in));
    geoip_free(&db);

    const char *all_bad = "# only comments\nnot-a-cidr\n1.2.3.4/99\n";
    TEST_ASSERT_EQUAL(ESP_OK, geoip_parse_text(all_bad, strlen(all_bad), &db));
    TEST_ASSERT_EQUAL_UINT32(0, db.v4_count);
    TEST_ASSERT_EQUAL_UINT32(0, db.v6_count);
    TEST_ASSERT_FALSE(geoip_lookup(&db, &v4in));
    geoip_free(&db);

    TEST_ASSERT_EQUAL(ESP_OK, geoip_parse_text("", 0, &db));
    TEST_ASSERT_EQUAL_UINT32(0, db.v4_count);
    TEST_ASSERT_EQUAL_UINT32(0, db.v6_count);
    geoip_free(&db);
}

static void dedup_sort_and_nested(void)
{
    const char *txt =
        "2001:db8:1::/48\n"
        "192.168.5.5/16\n"
        "10.1.0.0/16\n"
        "10.0.0.0/8\n"
        "192.168.0.0/16\n"
        "2001:db8::/32\n"
        "2001:db8::/32\n";
    geoip_db_t db = {0};
    TEST_ASSERT_EQUAL(ESP_OK, geoip_parse_text(txt, strlen(txt), &db));
    TEST_ASSERT_EQUAL_UINT32(2, db.v4_count);
    TEST_ASSERT_EQUAL_UINT32(1, db.v6_count);

    geoip_ip_t a = make_v4("10.2.0.1");
    geoip_ip_t b = make_v4("10.1.9.9");
    geoip_ip_t c = make_v4("192.168.99.1");
    geoip_ip_t d = make_v6("2001:db8:ffff::1");
    geoip_ip_t e = make_v6("2001:db8:1::5");
    geoip_ip_t out4 = make_v4("11.0.0.1");
    TEST_ASSERT_TRUE(geoip_lookup(&db, &a));
    TEST_ASSERT_TRUE(geoip_lookup(&db, &b));
    TEST_ASSERT_TRUE(geoip_lookup(&db, &c));
    TEST_ASSERT_TRUE(geoip_lookup(&db, &d));
    TEST_ASSERT_TRUE(geoip_lookup(&db, &e));
    TEST_ASSERT_FALSE(geoip_lookup(&db, &out4));
    geoip_free(&db);
}

static void embedded_blob_matches_text(void)
{
    FILE *f = fopen("tools/geoip-cn.txt", "rb");
    TEST_ASSERT_NOT_NULL(f);
    TEST_ASSERT_EQUAL(0, fseek(f, 0, SEEK_END));
    long sz = ftell(f);
    TEST_ASSERT_GREATER_THAN(0, sz);
    rewind(f);
    char *txt = malloc((size_t)sz + 1);
    TEST_ASSERT_NOT_NULL(txt);
    TEST_ASSERT_EQUAL((size_t)sz, fread(txt, 1, (size_t)sz, f));
    txt[sz] = 0;
    fclose(f);

    geoip_db_t parsed = {0};
    TEST_ASSERT_EQUAL(ESP_OK, geoip_parse_text(txt, (size_t)sz, &parsed));
    free(txt);

    size_t expected_len = GEOIP_HEADER_SIZE +
                          (size_t)parsed.v4_count * GEOIP_V4_ENTRY +
                          (size_t)parsed.v6_count * GEOIP_V6_ENTRY;
    TEST_ASSERT_EQUAL_UINT(geoip_embedded_blob_len, expected_len);
    TEST_ASSERT_NOT_NULL(parsed.owned);
    TEST_ASSERT_EQUAL_MEMORY(geoip_embedded_blob, parsed.owned, expected_len);

    geoip_ip_t cn1 = make_v4("114.114.114.114");
    geoip_ip_t cn2 = make_v4("223.5.5.5");
    geoip_ip_t cn6 = make_v6("2400:3200::1");
    geoip_ip_t us1 = make_v4("8.8.8.8");
    geoip_ip_t us2 = make_v4("1.1.1.1");
    geoip_ip_t us6 = make_v6("2001:4860:4860::8888");
    TEST_ASSERT_TRUE(geoip_lookup(&parsed, &cn1));
    TEST_ASSERT_TRUE(geoip_lookup(&parsed, &cn2));
    TEST_ASSERT_TRUE(geoip_lookup(&parsed, &cn6));
    TEST_ASSERT_FALSE(geoip_lookup(&parsed, &us1));
    TEST_ASSERT_FALSE(geoip_lookup(&parsed, &us2));
    TEST_ASSERT_FALSE(geoip_lookup(&parsed, &us6));

    geoip_free(&parsed);
}

static void write_raw_file(const char *path, const void *data, size_t len)
{
    FILE *f = fopen(path, "wb");
    TEST_ASSERT_NOT_NULL(f);
    TEST_ASSERT_EQUAL(len, fwrite(data, 1, len, f));
    fclose(f);
}

static void load_overlay_priority_and_fallback(void)
{
    char tmpl[] = "/tmp/geoip_test_XXXXXX";
    int fd = mkstemp(tmpl);
    TEST_ASSERT_GREATER_OR_EQUAL(0, fd);
    close(fd);
    remove(tmpl);

    geoip_ip_t cn = make_v4("114.114.114.114");
    geoip_ip_t test_net = make_v4("203.0.113.5");

    /* Missing file -> falls back to embedded */
    geoip_db_t db = {0};
    TEST_ASSERT_EQUAL(ESP_OK, geoip_load_path(tmpl, &db));
    TEST_ASSERT_FALSE(db.from_file);
    TEST_ASSERT_GREATER_THAN(0, db.v4_count);
    TEST_ASSERT_TRUE(geoip_lookup(&db, &cn));
    TEST_ASSERT_FALSE(geoip_lookup(&db, &test_net));
    TEST_ASSERT_FALSE(geoip_blob_valid_path(tmpl));
    geoip_free(&db);

    /* Bad magic -> falls back to embedded */
    uint8_t bad_magic[20] = {0xde, 0xad, 0xbe, 0xef, 1, 0, 0, 0, 0, 0, 0, 0};
    write_raw_file(tmpl, bad_magic, sizeof bad_magic);
    TEST_ASSERT_FALSE(geoip_blob_valid_path(tmpl));
    TEST_ASSERT_EQUAL(ESP_OK, geoip_load_path(tmpl, &db));
    TEST_ASSERT_FALSE(db.from_file);
    TEST_ASSERT_TRUE(geoip_lookup(&db, &cn));
    geoip_free(&db);

    /* Truncated length -> falls back to embedded */
    uint8_t trunc[16] = {0x31, 0x4f, 0x45, 0x47, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    write_raw_file(tmpl, trunc, sizeof trunc);
    TEST_ASSERT_FALSE(geoip_blob_valid_path(tmpl));
    TEST_ASSERT_EQUAL(ESP_OK, geoip_load_path(tmpl, &db));
    TEST_ASSERT_FALSE(db.from_file);
    geoip_free(&db);

    /* Empty 0+0 blob -> falls back to embedded */
    uint8_t empty_blob[12] = {0x31, 0x4f, 0x45, 0x47, 0, 0, 0, 0, 0, 0, 0, 0};
    write_raw_file(tmpl, empty_blob, sizeof empty_blob);
    TEST_ASSERT_FALSE(geoip_blob_valid_path(tmpl));
    TEST_ASSERT_EQUAL(ESP_OK, geoip_load_path(tmpl, &db));
    TEST_ASSERT_FALSE(db.from_file);
    geoip_free(&db);

    /* Invalid prefix (>32) -> falls back to embedded */
    uint8_t bad_pfx[20] = {0x31, 0x4f, 0x45, 0x47, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 10, 33, 0, 0, 0};
    write_raw_file(tmpl, bad_pfx, sizeof bad_pfx);
    TEST_ASSERT_FALSE(geoip_blob_valid_path(tmpl));
    TEST_ASSERT_EQUAL(ESP_OK, geoip_load_path(tmpl, &db));
    TEST_ASSERT_FALSE(db.from_file);
    geoip_free(&db);

    /* Valid overlay -> takes priority over embedded */
    const char *overlay_txt = "203.0.113.0/24\n";
    geoip_db_t overlay = {0};
    TEST_ASSERT_EQUAL(ESP_OK, geoip_parse_text(overlay_txt, strlen(overlay_txt), &overlay));
    TEST_ASSERT_EQUAL(ESP_OK, geoip_blob_write_path(tmpl, &overlay));
    geoip_free(&overlay);

    TEST_ASSERT_TRUE(geoip_blob_valid_path(tmpl));
    TEST_ASSERT_EQUAL(ESP_OK, geoip_load_path(tmpl, &db));
    TEST_ASSERT_TRUE(db.from_file);
    TEST_ASSERT_EQUAL_UINT32(1, db.v4_count);
    TEST_ASSERT_EQUAL_UINT32(0, db.v6_count);
    TEST_ASSERT_TRUE(geoip_lookup(&db, &test_net));
    TEST_ASSERT_FALSE(geoip_lookup(&db, &cn));
    geoip_free(&db);

    remove(tmpl);
}

static void blob_validate_serialize_and_load_from_blob(void)
{
    uint32_t v4 = 0, v6 = 0;
    TEST_ASSERT_EQUAL_UINT(64116, geoip_embedded_blob_len);
    TEST_ASSERT_TRUE(geoip_blob_validate(geoip_embedded_blob, geoip_embedded_blob_len, &v4, &v6));
    TEST_ASSERT_EQUAL_UINT32(4134, v4);
    TEST_ASSERT_EQUAL_UINT32(1293, v6);
    TEST_ASSERT_TRUE(geoip_blob_validate(geoip_embedded_blob, geoip_embedded_blob_len, NULL, NULL));

    uint8_t bad_magic[20] = {0xde, 0xad, 0xbe, 0xef, 1, 0, 0, 0, 0, 0, 0, 0};
    uint8_t empty_blob[12] = {0x31, 0x4f, 0x45, 0x47, 0, 0, 0, 0, 0, 0, 0, 0};
    TEST_ASSERT_FALSE(geoip_blob_validate(NULL, 0, NULL, NULL));
    TEST_ASSERT_FALSE(geoip_blob_validate(geoip_embedded_blob, 11, NULL, NULL));
    TEST_ASSERT_FALSE(geoip_blob_validate(geoip_embedded_blob, geoip_embedded_blob_len - 1, NULL, NULL));
    TEST_ASSERT_FALSE(geoip_blob_validate(bad_magic, sizeof bad_magic, NULL, NULL));
    TEST_ASSERT_FALSE(geoip_blob_validate(empty_blob, sizeof empty_blob, NULL, NULL));

    geoip_db_t db = {0};
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                      geoip_load_from_blob(bad_magic, sizeof bad_magic, true, &db));
    TEST_ASSERT_EQUAL(ESP_OK,
                      geoip_load_from_blob(geoip_embedded_blob, geoip_embedded_blob_len, false, &db));
    TEST_ASSERT_FALSE(db.from_file);
    TEST_ASSERT_NOT_NULL(db.owned);
    TEST_ASSERT_EQUAL_UINT32(4134, db.v4_count);
    TEST_ASSERT_EQUAL_UINT32(1293, db.v6_count);
    TEST_ASSERT_EQUAL_UINT(64116, geoip_blob_size(&db));
    TEST_ASSERT_EQUAL_UINT(0, geoip_blob_size(NULL));

    uint8_t small[16] = {0};
    size_t written = 0;
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_SIZE, geoip_blob_serialize(&db, small, sizeof small, &written));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, geoip_blob_serialize(NULL, small, sizeof small, &written));

    uint8_t *buf = malloc(geoip_embedded_blob_len);
    TEST_ASSERT_NOT_NULL(buf);
    TEST_ASSERT_EQUAL(ESP_OK, geoip_blob_serialize(&db, buf, geoip_embedded_blob_len, &written));
    TEST_ASSERT_EQUAL_UINT(geoip_embedded_blob_len, written);
    TEST_ASSERT_EQUAL_MEMORY(geoip_embedded_blob, buf, geoip_embedded_blob_len);
    geoip_free(&db);

    geoip_db_t copy = {0};
    TEST_ASSERT_EQUAL(ESP_OK, geoip_load_from_blob(buf, written, true, &copy));
    free(buf);
    TEST_ASSERT_TRUE(copy.from_file);
    TEST_ASSERT_EQUAL_UINT32(4134, copy.v4_count);
    TEST_ASSERT_EQUAL_UINT32(1293, copy.v6_count);

    geoip_ip_t cn4 = make_v4("114.114.114.114");
    geoip_ip_t cn6 = make_v6("2400:3200::1");
    geoip_ip_t us4 = make_v4("8.8.8.8");
    geoip_ip_t us6 = make_v6("2001:4860:4860::8888");
    TEST_ASSERT_TRUE(geoip_lookup(&copy, &cn4));
    TEST_ASSERT_TRUE(geoip_lookup(&copy, &cn6));
    TEST_ASSERT_FALSE(geoip_lookup(&copy, &us4));
    TEST_ASSERT_FALSE(geoip_lookup(&copy, &us6));
    geoip_free(&copy);
}

static void blob_write_raw_path_validates_before_writing(void)
{
    char tmpl[] = "/tmp/geoip_raw_XXXXXX";
    int fd = mkstemp(tmpl);
    TEST_ASSERT_GREATER_OR_EQUAL(0, fd);
    close(fd);
    remove(tmpl);

    uint8_t bad_magic[20] = {0xde, 0xad, 0xbe, 0xef, 1, 0, 0, 0, 0, 0, 0, 0};
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                      geoip_blob_write_raw_path(tmpl, bad_magic, sizeof bad_magic));
    TEST_ASSERT_NULL(fopen(tmpl, "rb"));

    TEST_ASSERT_EQUAL(ESP_OK,
                      geoip_blob_write_raw_path(tmpl, geoip_embedded_blob, geoip_embedded_blob_len));
    geoip_db_t db = {0};
    TEST_ASSERT_EQUAL(ESP_OK, geoip_load_path(tmpl, &db));
    TEST_ASSERT_TRUE(db.from_file);
    TEST_ASSERT_EQUAL_UINT32(4134, db.v4_count);
    TEST_ASSERT_EQUAL_UINT32(1293, db.v6_count);

    geoip_ip_t cn = make_v4("223.5.5.5");
    geoip_ip_t us = make_v4("1.1.1.1");
    TEST_ASSERT_TRUE(geoip_lookup(&db, &cn));
    TEST_ASSERT_FALSE(geoip_lookup(&db, &us));
    geoip_free(&db);
    remove(tmpl);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(v4_in_out);
    RUN_TEST(v6_literal);
    RUN_TEST(lenient_parse);
    RUN_TEST(dedup_sort_and_nested);
    RUN_TEST(embedded_blob_matches_text);
    RUN_TEST(load_overlay_priority_and_fallback);
    RUN_TEST(blob_validate_serialize_and_load_from_blob);
    RUN_TEST(blob_write_raw_path_validates_before_writing);
    return UNITY_END();
}
