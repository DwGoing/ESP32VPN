#define _POSIX_C_SOURCE 200809L
#include "unity.h"
#include "portal.h"
#include "ingress.h"
#include <arpa/inet.h>
#include "persist.h"
#include "boot_egress.h"
#include "filter.h"
#include "geoip_ctl.h"
#include "async_ops.h"
#include "local_portal.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

static uint8_t packet[64];
static const uint8_t query[] = {1,2,1,0,0,1,0,0,0,0,0,0,1,'x',3,'c','o','m',0,0,1,0,1};
void setUp(void) { memcpy(packet, query, sizeof query); }
void tearDown(void) {}
static void usb_and_lan_services(void)
{
    const uint32_t usb = inet_addr("192.168.88.1"), host = inet_addr("192.168.88.2");
    const uint32_t sta = inet_addr("10.0.0.17"), mask = inet_addr("255.255.255.0");
    const uint32_t ap = inet_addr("192.168.4.1"), peer = inet_addr("10.0.0.21");
    TEST_ASSERT_TRUE(gateway_accepts(usb, host, usb, host, 0, 0, ap, false));
    TEST_ASSERT_FALSE(gateway_accepts(usb, peer, usb, host, sta, mask, ap, false));
    TEST_ASSERT_TRUE(gateway_accepts(sta, peer, usb, host, sta, mask, ap, false));
    TEST_ASSERT_FALSE(gateway_accepts(sta, host, usb, host, sta, mask, ap, false));
    TEST_ASSERT_FALSE(gateway_accepts(sta, peer, usb, host, 0, 0, ap, true));
    TEST_ASSERT_FALSE(gateway_accepts(ap, peer, usb, host, sta, mask, ap, false));
    TEST_ASSERT_TRUE(gateway_accepts(ap, inet_addr("192.168.4.2"), usb, host, 0, 0, ap, true));
}

static void answer_ap_only(void)
{
    size_t n = portal_answer(packet, sizeof query, sizeof packet);
    TEST_ASSERT_EQUAL(sizeof query + 16, n);
    TEST_ASSERT_EQUAL_MEMORY("\x01\x02", packet, 2);
    TEST_ASSERT_EQUAL(1, packet[7]);
    TEST_ASSERT_EQUAL_MEMORY("\xc0\xa8\x04\x01", packet+n-4, 4);
}
static void malformed_never_answered(void)
{
    for (size_t n = 0; n < sizeof query; n++)
        TEST_ASSERT_EQUAL(0, portal_answer(packet, n, sizeof packet));
    TEST_ASSERT_EQUAL(0, portal_answer(packet, sizeof query, sizeof query));
    packet[12] = 0xc0;
    TEST_ASSERT_EQUAL(0, portal_answer(packet, sizeof query, sizeof packet));
}
static void no_fake_ipv6(void)
{
    packet[20] = 28;
    TEST_ASSERT_EQUAL(sizeof query, portal_answer(packet, sizeof query, sizeof packet));
    TEST_ASSERT_EQUAL(0, packet[7]);
}
static void stage_before_commit(void)
{
    networks_t saved = network_update((networks_t){0}, "first", "old");
    networks_t candidate = network_update(saved, "first", "new");
    TEST_ASSERT_EQUAL_STRING("old", saved.saved[0].password);
    TEST_ASSERT_EQUAL_STRING("new", candidate.saved[0].password);
    TEST_ASSERT_EQUAL(1, candidate.count);
    TEST_ASSERT_TRUE(networks_valid(&saved, sizeof saved));
    TEST_ASSERT_FALSE(networks_valid(&saved, sizeof saved - 1));
    saved.active = 1;
    TEST_ASSERT_FALSE(networks_valid(&saved, sizeof saved));
}

static void keep_previous_uplink(void)
{
    networks_t saved = {0};
    for (char ssid[] = "A"; *ssid <= 'E'; ++*ssid)
        saved = network_update(saved, ssid, "pw");
    TEST_ASSERT_EQUAL(4, saved.count);
    TEST_ASSERT_EQUAL_STRING("E", saved.saved[saved.active].ssid);
    TEST_ASSERT_EQUAL_STRING("D", saved.saved[3].ssid);
}

static void remove_non_active_adjusts_index(void)
{
    networks_t saved = {0};
    saved = network_update(saved, "A", "pw1");
    saved = network_update(saved, "B", "pw2");
    saved = network_update(saved, "C", "pw3");
    TEST_ASSERT_EQUAL(3, saved.count);
    TEST_ASSERT_EQUAL(2, saved.active);

    networks_t res = network_remove(saved, "A");
    TEST_ASSERT_EQUAL(3, saved.count);
    TEST_ASSERT_EQUAL_STRING("A", saved.saved[0].ssid);
    TEST_ASSERT_EQUAL(2, res.count);
    TEST_ASSERT_EQUAL(1, res.active);
    TEST_ASSERT_EQUAL_STRING("B", res.saved[0].ssid);
    TEST_ASSERT_EQUAL_STRING("C", res.saved[1].ssid);
    TEST_ASSERT_EQUAL(0, res.saved[2].ssid[0]);
    TEST_ASSERT_EQUAL(0, res.saved[2].password[0]);
    TEST_ASSERT_TRUE(networks_valid(&res, sizeof res));

    res.active = 0;
    networks_t after_hi = network_remove(res, "C");
    TEST_ASSERT_EQUAL(1, after_hi.count);
    TEST_ASSERT_EQUAL(0, after_hi.active);
    TEST_ASSERT_EQUAL_STRING("B", after_hi.saved[0].ssid);
    TEST_ASSERT_TRUE(networks_valid(&after_hi, sizeof after_hi));
}

static void remove_active_falls_back_to_first(void)
{
    networks_t saved = {0};
    saved = network_update(saved, "A", "pw1");
    saved = network_update(saved, "B", "pw2");
    saved = network_update(saved, "C", "pw3");
    TEST_ASSERT_EQUAL(2, saved.active);

    networks_t res = network_remove(saved, "C");
    TEST_ASSERT_EQUAL(2, res.count);
    TEST_ASSERT_EQUAL(0, res.active);
    TEST_ASSERT_EQUAL_STRING("A", res.saved[0].ssid);
    TEST_ASSERT_EQUAL_STRING("B", res.saved[1].ssid);
    TEST_ASSERT_TRUE(networks_valid(&res, sizeof res));

    networks_t next = network_remove(res, "A");
    TEST_ASSERT_EQUAL(1, next.count);
    TEST_ASSERT_EQUAL(0, next.active);
    TEST_ASSERT_EQUAL_STRING("B", next.saved[0].ssid);
    TEST_ASSERT_TRUE(networks_valid(&next, sizeof next));
}

static void remove_last_becomes_empty(void)
{
    networks_t saved = network_update((networks_t){0}, "A", "pw1");
    networks_t res = network_remove(saved, "A");
    TEST_ASSERT_EQUAL(0, res.count);
    TEST_ASSERT_EQUAL(0, res.active);
    TEST_ASSERT_EQUAL(0, res.saved[0].ssid[0]);
    TEST_ASSERT_EQUAL(0, res.saved[0].password[0]);
    TEST_ASSERT_FALSE(networks_valid(&res, sizeof res));
}

static void remove_missing_is_noop(void)
{
    networks_t saved = {0};
    saved = network_update(saved, "A", "pw1");
    saved = network_update(saved, "B", "pw2");

    networks_t res = network_remove(saved, "Z");
    TEST_ASSERT_EQUAL(2, res.count);
    TEST_ASSERT_EQUAL(1, res.active);
    TEST_ASSERT_EQUAL_STRING("A", res.saved[0].ssid);
    TEST_ASSERT_EQUAL_STRING("B", res.saved[1].ssid);

    networks_t res_null = network_remove(saved, NULL);
    TEST_ASSERT_EQUAL(2, res_null.count);
    TEST_ASSERT_EQUAL(1, res_null.active);
    TEST_ASSERT_EQUAL_STRING("A", res_null.saved[0].ssid);
    TEST_ASSERT_EQUAL_STRING("B", res_null.saved[1].ssid);
}

static void remove_frees_slot_for_update(void)
{
    networks_t saved = {0};
    saved = network_update(saved, "A", "pw1");
    saved = network_update(saved, "B", "pw2");
    saved = network_update(saved, "C", "pw3");
    saved = network_update(saved, "D", "pw4");
    TEST_ASSERT_EQUAL(4, saved.count);
    TEST_ASSERT_EQUAL(3, saved.active);

    networks_t res = network_remove(saved, "B");
    TEST_ASSERT_EQUAL(3, res.count);
    TEST_ASSERT_EQUAL(2, res.active);
    TEST_ASSERT_EQUAL_STRING("A", res.saved[0].ssid);
    TEST_ASSERT_EQUAL_STRING("C", res.saved[1].ssid);
    TEST_ASSERT_EQUAL_STRING("D", res.saved[2].ssid);

    res = network_update(res, "E", "pw5");
    TEST_ASSERT_EQUAL(4, res.count);
    TEST_ASSERT_EQUAL(3, res.active);
    TEST_ASSERT_EQUAL_STRING("A", res.saved[0].ssid);
    TEST_ASSERT_EQUAL_STRING("C", res.saved[1].ssid);
    TEST_ASSERT_EQUAL_STRING("D", res.saved[2].ssid);
    TEST_ASSERT_EQUAL_STRING("E", res.saved[3].ssid);
    TEST_ASSERT_TRUE(networks_valid(&res, sizeof res));

    networks_t empty = network_remove(network_update((networks_t){0}, "Only", "pw0"), "Only");
    TEST_ASSERT_FALSE(networks_valid(&empty, sizeof empty));
    networks_t refilled = network_update(empty, "X", "pw");
    TEST_ASSERT_EQUAL(1, refilled.count);
    TEST_ASSERT_EQUAL(0, refilled.active);
    TEST_ASSERT_EQUAL_STRING("X", refilled.saved[0].ssid);
    TEST_ASSERT_TRUE(networks_valid(&refilled, sizeof refilled));
}

static void idle_action_respects_sta_manual_off(void)
{
    TEST_ASSERT_EQUAL(WIFI_ACTION_JOIN, wifi_idle_action(1, false, false));
    TEST_ASSERT_EQUAL(WIFI_ACTION_JOIN, wifi_idle_action(1, true, false));
    TEST_ASSERT_EQUAL(WIFI_ACTION_NONE, wifi_idle_action(1, false, true));
    TEST_ASSERT_EQUAL(WIFI_ACTION_NONE, wifi_idle_action(2, true, true));
}

static void idle_action_empty_starts_ap_unless_ap_manual_off(void)
{
    TEST_ASSERT_EQUAL(WIFI_ACTION_START_AP, wifi_idle_action(0, false, false));
    TEST_ASSERT_EQUAL(WIFI_ACTION_START_AP, wifi_idle_action(0, false, true));
    TEST_ASSERT_EQUAL(WIFI_ACTION_NONE, wifi_idle_action(0, true, false));
    TEST_ASSERT_EQUAL(WIFI_ACTION_NONE, wifi_idle_action(0, true, true));
}

static void apsta_auto_join_respects_ap_manual_and_failure_latch(void)
{
    TEST_ASSERT_TRUE(wifi_should_auto_join(true, true, false, 1, false));
    TEST_ASSERT_FALSE(wifi_should_auto_join(true, true, true, 1, false));
    TEST_ASSERT_FALSE(wifi_should_auto_join(true, false, false, 1, false));
    TEST_ASSERT_FALSE(wifi_should_auto_join(true, true, false, 1, true));
    TEST_ASSERT_FALSE(wifi_should_auto_join(true, true, false, 0, false));
    TEST_ASSERT_TRUE(wifi_should_auto_join(false, false, false, 1, false));
    TEST_ASSERT_TRUE(wifi_should_auto_join(false, false, true, 1, false));
    TEST_ASSERT_FALSE(wifi_should_auto_join(false, false, false, 1, true));
    TEST_ASSERT_FALSE(wifi_should_auto_join(false, true, false, 0, false));
}

static void clear_connected_ssid_falls_back_on_remove(void)
{
    networks_t n = {0};
    n = network_update(n, "A", "pw1");
    n = network_update(n, "B", "pw2");
    TEST_ASSERT_EQUAL(1, n.active);
    char conn[33] = "B";

    n = network_remove(n, "B");
    clear_removed_ssid(conn, "B");
    TEST_ASSERT_EQUAL(0, conn[0]);
    TEST_ASSERT_EQUAL_STRING("A", active_wifi_ssid(true, conn, &n));
    TEST_ASSERT_EQUAL_STRING("", active_wifi_ssid(false, conn, &n));

    n = network_remove(n, "A");
    clear_removed_ssid(conn, "A");
    TEST_ASSERT_EQUAL_STRING("", active_wifi_ssid(true, conn, &n));
}

static void remove_other_ssid_keeps_connected_ssid(void)
{
    networks_t n = {0};
    n = network_update(n, "A", "pw1");
    n = network_update(n, "B", "pw2");
    TEST_ASSERT_EQUAL(1, n.active);
    char conn[33] = "B";

    n = network_remove(n, "A");
    clear_removed_ssid(conn, "A");
    TEST_ASSERT_EQUAL_STRING("B", conn);
    TEST_ASSERT_EQUAL_STRING("B", active_wifi_ssid(true, conn, &n));
}
static void query_filter(void)
{
    node_filter_t f;
    TEST_ASSERT_TRUE(parse_filter(&f, "/api/nodes?type=anytls&q=%E5%8A%A0%E5%9D%A1+a01&audit=1"));
    TEST_ASSERT_TRUE(f.audit);
    TEST_ASSERT_TRUE(matches_filter(&f, "AnyTLS", "新加坡 A01 电信优化"));
    TEST_ASSERT_FALSE(matches_filter(&f, "VLESS", "新加坡 A01"));
    TEST_ASSERT_FALSE(matches_filter(&f, "AnyTLS", "新加坡 A02"));
    TEST_ASSERT_TRUE(parse_filter(&f, "/api/nodes?type=select"));
    TEST_ASSERT_TRUE(matches_filter(&f, "select", "Direct"));
    TEST_ASSERT_FALSE(parse_filter(&f, "?q=%00"));
    TEST_ASSERT_FALSE(parse_filter(&f, "?q=%f"));
    TEST_ASSERT_TRUE(parse_filter(&f, "/api/nodes"));
    TEST_ASSERT_TRUE(matches_filter(&f, "SS", "USB"));
}
static void egress_is_explicit(void)
{
    bool wifi = false;
    TEST_ASSERT_TRUE(parse_egress("wifi", &wifi));
    TEST_ASSERT_TRUE(wifi);
    TEST_ASSERT_FALSE(parse_egress("auto", &wifi));
    TEST_ASSERT_FALSE(parse_egress("", &wifi));
    TEST_ASSERT_FALSE(parse_egress("Host", &wifi));
    TEST_ASSERT_TRUE(wifi);
    TEST_ASSERT_TRUE(parse_egress("host", &wifi));
    TEST_ASSERT_FALSE(wifi);
}

static void gproxy_persist_default_off(void)
{
    uint8_t zero = 0, one = 1, two[2] = {1, 0};
    TEST_ASSERT_FALSE(gproxy_decode(NULL, 0));
    TEST_ASSERT_FALSE(gproxy_decode(&zero, 1));
    TEST_ASSERT_TRUE(gproxy_decode(&one, 1));
    TEST_ASSERT_FALSE(gproxy_decode(two, 2));
}

typedef struct {
    const char *fetch_text;
    const char *fetch_err;
    bool save_ok;
    int fetch_calls;
    int save_calls;
    int swap_calls;
    char last_fetch_url[1025];
    char last_saved_url[1025];
    geoip_db_t active;
} mock_geoip_ctx_t;

static const char *mock_fetch(const char *url, char **text_out, size_t *len_out, void *arg)
{
    mock_geoip_ctx_t *m = arg;
    m->fetch_calls++;
    snprintf(m->last_fetch_url, sizeof m->last_fetch_url, "%s", url);
    if (m->fetch_err) return m->fetch_err;
    size_t n = strlen(m->fetch_text);
    char *copy = malloc(n + 1);
    TEST_ASSERT_NOT_NULL(copy);
    memcpy(copy, m->fetch_text, n + 1);
    *text_out = copy;
    *len_out = n;
    return NULL;
}

static bool mock_save_url(const char *url, void *arg)
{
    mock_geoip_ctx_t *m = arg;
    m->save_calls++;
    if (!m->save_ok) return false;
    snprintf(m->last_saved_url, sizeof m->last_saved_url, "%s", url);
    return true;
}

static void mock_swap(const geoip_db_t *next, const char *url, void *arg)
{
    mock_geoip_ctx_t *m = arg;
    (void)url;
    m->swap_calls++;
    geoip_free(&m->active);
    m->active = *next;
}

static void geoip_url_default_and_validation(void)
{
    char buf[1025];
    geoip_url_resolve(NULL, buf, sizeof buf);
    TEST_ASSERT_EQUAL_STRING(GEOIP_DEFAULT_URL, buf);
    geoip_url_resolve("", buf, sizeof buf);
    TEST_ASSERT_EQUAL_STRING(GEOIP_DEFAULT_URL, buf);
    geoip_url_resolve("http://192.168.88.2:8000/cn.txt", buf, sizeof buf);
    TEST_ASSERT_EQUAL_STRING("http://192.168.88.2:8000/cn.txt", buf);

    TEST_ASSERT_TRUE(geoip_url_valid("http://192.168.88.2/cn.txt"));
    TEST_ASSERT_TRUE(geoip_url_valid(GEOIP_DEFAULT_URL));
    TEST_ASSERT_FALSE(geoip_url_valid(NULL));
    TEST_ASSERT_FALSE(geoip_url_valid(""));
    TEST_ASSERT_FALSE(geoip_url_valid("ftp://example.com/cn.txt"));
    char too_long[1030];
    memset(too_long, 'a', sizeof too_long - 1);
    memcpy(too_long, "https://", 8);
    too_long[sizeof too_long - 1] = 0;
    TEST_ASSERT_FALSE(geoip_url_valid(too_long));
}

static void geoip_post_success_and_fallback_preserve(void)
{
    char tmpl[] = "/tmp/geoip_web_XXXXXX";
    int fd = mkstemp(tmpl);
    TEST_ASSERT_GREATER_OR_EQUAL(0, fd);
    close(fd);
    remove(tmpl);

    mock_geoip_ctx_t ctx = {.save_ok = true};
    TEST_ASSERT_EQUAL(ESP_OK, geoip_load_path(tmpl, &ctx.active));
    TEST_ASSERT_FALSE(ctx.active.from_file);
    uint32_t initial_v4 = ctx.active.v4_count;
    TEST_ASSERT_GREATER_THAN(0, initial_v4);

    /* Invalid scheme rejected before fetch */
    const char *err = geoip_update_run("ftp://bad/url", GEOIP_DEFAULT_URL, tmpl,
                                       mock_fetch, mock_save_url, mock_swap, &ctx);
    TEST_ASSERT_NOT_NULL(err);
    TEST_ASSERT_EQUAL(0, ctx.fetch_calls);

    /* Valid update writes blob, saves url, and swaps DB */
    ctx.fetch_text = "# test\n203.0.113.0/24\n2400:3200::/32\n";
    err = geoip_update_run("http://192.168.88.2:9000/cn.txt", GEOIP_DEFAULT_URL, tmpl,
                           mock_fetch, mock_save_url, mock_swap, &ctx);
    TEST_ASSERT_NULL(err);
    TEST_ASSERT_EQUAL(1, ctx.fetch_calls);
    TEST_ASSERT_EQUAL(1, ctx.save_calls);
    TEST_ASSERT_EQUAL(1, ctx.swap_calls);
    TEST_ASSERT_TRUE(ctx.active.from_file);
    TEST_ASSERT_EQUAL_UINT32(1, ctx.active.v4_count);
    TEST_ASSERT_EQUAL_UINT32(1, ctx.active.v6_count);
    TEST_ASSERT_EQUAL_STRING("http://192.168.88.2:9000/cn.txt", ctx.last_saved_url);
    TEST_ASSERT_TRUE(geoip_blob_valid_path(tmpl));

    geoip_db_t reloaded = {0};
    TEST_ASSERT_EQUAL(ESP_OK, geoip_load_path(tmpl, &reloaded));
    TEST_ASSERT_TRUE(reloaded.from_file);
    TEST_ASSERT_EQUAL_UINT32(1, reloaded.v4_count);
    TEST_ASSERT_EQUAL_UINT32(1, reloaded.v6_count);
    geoip_free(&reloaded);

    /* Empty req_url uses current_url */
    ctx.fetch_text = "114.114.114.0/24\n114.115.0.0/16\n";
    err = geoip_update_run("", "http://192.168.88.2:9000/cn.txt", tmpl,
                           mock_fetch, mock_save_url, mock_swap, &ctx);
    TEST_ASSERT_NULL(err);
    TEST_ASSERT_EQUAL_STRING("http://192.168.88.2:9000/cn.txt", ctx.last_fetch_url);
    TEST_ASSERT_EQUAL_UINT32(2, ctx.active.v4_count);
    TEST_ASSERT_EQUAL_UINT32(0, ctx.active.v6_count);

    /* All-bad content preserves previous active DB and blob */
    ctx.fetch_text = "# nothing valid\ngarbage-line\n";
    err = geoip_update_run("http://192.168.88.2:9000/bad.txt", ctx.last_saved_url, tmpl,
                           mock_fetch, mock_save_url, mock_swap, &ctx);
    TEST_ASSERT_NOT_NULL(err);
    TEST_ASSERT_EQUAL_UINT32(2, ctx.active.v4_count);
    TEST_ASSERT_EQUAL_STRING("http://192.168.88.2:9000/cn.txt", ctx.last_saved_url);

    /* Network failure preserves previous active DB and blob */
    ctx.fetch_err = "network failed";
    err = geoip_update_run("http://192.168.88.2:9000/down.txt", ctx.last_saved_url, tmpl,
                           mock_fetch, mock_save_url, mock_swap, &ctx);
    TEST_ASSERT_EQUAL_STRING("network failed", err);
    TEST_ASSERT_EQUAL_UINT32(2, ctx.active.v4_count);

    TEST_ASSERT_EQUAL(ESP_OK, geoip_load_path(tmpl, &reloaded));
    TEST_ASSERT_TRUE(reloaded.from_file);
    TEST_ASSERT_EQUAL_UINT32(2, reloaded.v4_count);
    geoip_free(&reloaded);
    geoip_free(&ctx.active);
    remove(tmpl);
}

typedef struct {
    uint8_t *data;
    size_t len;
    int load_calls;
    int save_calls;
    int clear_calls;
    bool save_fail;
} mock_geoip_backup_t;

static bool mock_backup_load(uint8_t **buf_out, size_t *len_out, void *ctx)
{
    mock_geoip_backup_t *b = ctx;
    b->load_calls++;
    if (!b->data || !b->len) return false;
    uint8_t *copy = malloc(b->len);
    TEST_ASSERT_NOT_NULL(copy);
    memcpy(copy, b->data, b->len);
    *buf_out = copy;
    *len_out = b->len;
    return true;
}

static bool mock_backup_save(const uint8_t *buf, size_t len, void *ctx)
{
    mock_geoip_backup_t *b = ctx;
    b->save_calls++;
    if (b->save_fail) return false;
    uint8_t *copy = malloc(len);
    TEST_ASSERT_NOT_NULL(copy);
    memcpy(copy, buf, len);
    free(b->data);
    b->data = copy;
    b->len = len;
    return true;
}

static void mock_backup_clear(void *ctx)
{
    mock_geoip_backup_t *b = ctx;
    b->clear_calls++;
    free(b->data);
    b->data = NULL;
    b->len = 0;
}

static void geoip_overlay_recovers_from_embedded_when_missing_or_corrupt(void)
{
    char tmpl[] = "/tmp/geoip_rec_XXXXXX";
    int fd = mkstemp(tmpl);
    TEST_ASSERT_GREATER_OR_EQUAL(0, fd);
    close(fd);
    remove(tmpl);

    mock_geoip_backup_t bk = {0};
    geoip_db_t db = {0};
    geoip_recover_result_t res = GEOIP_RECOVER_EMBEDDED_FALLBACK;

    TEST_ASSERT_EQUAL(ESP_OK, geoip_overlay_recover(tmpl, NULL, NULL, &db, &res));
    TEST_ASSERT_EQUAL(GEOIP_RECOVER_FROM_EMBEDDED, res);
    TEST_ASSERT_EQUAL_STRING("embedded", geoip_recover_result_str(res));
    TEST_ASSERT_TRUE(db.from_file);
    TEST_ASSERT_EQUAL_UINT32(4134, db.v4_count);
    TEST_ASSERT_EQUAL_UINT32(1293, db.v6_count);
    TEST_ASSERT_TRUE(geoip_blob_valid_path(tmpl));
    geoip_free(&db);

    TEST_ASSERT_EQUAL(ESP_OK, geoip_overlay_recover(tmpl, mock_backup_load, &bk, &db, &res));
    TEST_ASSERT_EQUAL(GEOIP_RECOVER_EXISTING, res);
    TEST_ASSERT_EQUAL_STRING("existing", geoip_recover_result_str(res));
    TEST_ASSERT_EQUAL(0, bk.load_calls);
    TEST_ASSERT_TRUE(db.from_file);
    TEST_ASSERT_EQUAL_UINT32(4134, db.v4_count);
    TEST_ASSERT_EQUAL_UINT32(1293, db.v6_count);
    geoip_free(&db);

    FILE *f = fopen(tmpl, "wb");
    TEST_ASSERT_NOT_NULL(f);
    const uint8_t junk[20] = {0xde, 0xad, 0xbe, 0xef, 1, 0, 0, 0, 0, 0, 0, 0};
    TEST_ASSERT_EQUAL(sizeof junk, fwrite(junk, 1, sizeof junk, f));
    fclose(f);

    TEST_ASSERT_EQUAL(ESP_OK, geoip_overlay_recover(tmpl, mock_backup_load, &bk, &db, &res));
    TEST_ASSERT_EQUAL(GEOIP_RECOVER_FROM_EMBEDDED, res);
    TEST_ASSERT_TRUE(db.from_file);
    TEST_ASSERT_EQUAL_UINT32(4134, db.v4_count);
    TEST_ASSERT_EQUAL_UINT32(1293, db.v6_count);
    TEST_ASSERT_TRUE(geoip_blob_valid_path(tmpl));
    geoip_free(&db);
    remove(tmpl);
}

static void geoip_overlay_recovers_custom_db_from_backup_across_storage_reset(void)
{
    char tmpl[] = "/tmp/geoip_bk_XXXXXX";
    int fd = mkstemp(tmpl);
    TEST_ASSERT_GREATER_OR_EQUAL(0, fd);
    close(fd);
    remove(tmpl);

    mock_geoip_ctx_t ctx = {.save_ok = true, .fetch_text = "203.0.113.0/24\n2400:3200::/32\n"};
    const char *err = geoip_update_run_ex("http://192.168.88.2:9000/test.txt",
                                          GEOIP_DEFAULT_URL, true, tmpl,
                                          mock_fetch, mock_save_url, mock_swap, &ctx);
    TEST_ASSERT_NULL(err);
    TEST_ASSERT_EQUAL_STRING("http://192.168.88.2:9000/test.txt", ctx.last_fetch_url);
    TEST_ASSERT_EQUAL_STRING(GEOIP_DEFAULT_URL, ctx.last_saved_url);

    mock_geoip_backup_t bk = {0};
    TEST_ASSERT_TRUE(geoip_overlay_backup_persist(&ctx.active, 256 * 1024,
                                                  mock_backup_save, mock_backup_clear, &bk));
    TEST_ASSERT_EQUAL(1, bk.save_calls);
    TEST_ASSERT_EQUAL(0, bk.clear_calls);
    geoip_free(&ctx.active);

    /* Simulate storage.bin reset wiping /www/geoip.blob */
    remove(tmpl);
    TEST_ASSERT_FALSE(geoip_blob_valid_path(tmpl));

    geoip_db_t recovered = {0};
    geoip_recover_result_t res = GEOIP_RECOVER_EMBEDDED_FALLBACK;
    TEST_ASSERT_EQUAL(ESP_OK, geoip_overlay_recover(tmpl, mock_backup_load, &bk, &recovered, &res));
    TEST_ASSERT_EQUAL(GEOIP_RECOVER_FROM_BACKUP, res);
    TEST_ASSERT_EQUAL_STRING("backup", geoip_recover_result_str(res));
    TEST_ASSERT_TRUE(recovered.from_file);
    TEST_ASSERT_EQUAL_UINT32(1, recovered.v4_count);
    TEST_ASSERT_EQUAL_UINT32(1, recovered.v6_count);

    geoip_ip_t custom4 = {.len = 4};
    geoip_ip_t cn4 = {.len = 4};
    geoip_ip_t custom6 = {.len = 16};
    TEST_ASSERT_EQUAL(1, inet_pton(AF_INET, "203.0.113.5", custom4.bytes));
    TEST_ASSERT_EQUAL(1, inet_pton(AF_INET, "114.114.114.114", cn4.bytes));
    TEST_ASSERT_EQUAL(1, inet_pton(AF_INET6, "2400:3200::1", custom6.bytes));
    TEST_ASSERT_TRUE(geoip_lookup(&recovered, &custom4));
    TEST_ASSERT_TRUE(geoip_lookup(&recovered, &custom6));
    TEST_ASSERT_FALSE(geoip_lookup(&recovered, &cn4));
    geoip_free(&recovered);

    /* Corrupt backup falls through to embedded materialization */
    remove(tmpl);
    bk.data[0] ^= 0xff;
    TEST_ASSERT_EQUAL(ESP_OK, geoip_overlay_recover(tmpl, mock_backup_load, &bk, &recovered, &res));
    TEST_ASSERT_EQUAL(GEOIP_RECOVER_FROM_EMBEDDED, res);
    TEST_ASSERT_TRUE(recovered.from_file);
    TEST_ASSERT_EQUAL_UINT32(4134, recovered.v4_count);
    TEST_ASSERT_EQUAL_UINT32(1293, recovered.v6_count);
    geoip_free(&recovered);

    free(bk.data);
    remove(tmpl);
}

static void geoip_overlay_fallback_when_littlefs_unwritable(void)
{
    const char *bad_path = "/nonexistent_geoip_dir_xyz/geoip.blob";
    geoip_db_t db = {0};
    geoip_recover_result_t res = GEOIP_RECOVER_EXISTING;

    TEST_ASSERT_EQUAL(ESP_OK, geoip_overlay_recover(bad_path, NULL, NULL, &db, &res));
    TEST_ASSERT_EQUAL(GEOIP_RECOVER_EMBEDDED_FALLBACK, res);
    TEST_ASSERT_EQUAL_STRING("embedded_fallback", geoip_recover_result_str(res));
    TEST_ASSERT_FALSE(db.from_file);
    TEST_ASSERT_EQUAL_UINT32(4134, db.v4_count);
    TEST_ASSERT_EQUAL_UINT32(1293, db.v6_count);
    geoip_free(&db);

    const char *custom_txt = "203.0.113.0/24\n";
    geoip_db_t custom = {0};
    TEST_ASSERT_EQUAL(ESP_OK, geoip_parse_text(custom_txt, strlen(custom_txt), &custom));
    mock_geoip_backup_t bk = {0};
    TEST_ASSERT_TRUE(geoip_overlay_backup_persist(&custom, 1024,
                                                  mock_backup_save, mock_backup_clear, &bk));
    geoip_free(&custom);

    TEST_ASSERT_EQUAL(ESP_OK, geoip_overlay_recover(bad_path, mock_backup_load, &bk, &db, &res));
    TEST_ASSERT_EQUAL(GEOIP_RECOVER_BACKUP_MEM_ONLY, res);
    TEST_ASSERT_EQUAL_STRING("backup_mem", geoip_recover_result_str(res));
    TEST_ASSERT_FALSE(db.from_file);
    TEST_ASSERT_EQUAL_UINT32(1, db.v4_count);
    TEST_ASSERT_EQUAL_UINT32(0, db.v6_count);
    geoip_ip_t ip = {.len = 4};
    TEST_ASSERT_EQUAL(1, inet_pton(AF_INET, "203.0.113.5", ip.bytes));
    TEST_ASSERT_TRUE(geoip_lookup(&db, &ip));
    geoip_free(&db);
    free(bk.data);
}

typedef struct {
    async_task_fn fn;
    void *arg;
} host_thread_arg_t;

static void *host_thread_entry(void *raw)
{
    host_thread_arg_t *t = raw;
    async_task_fn fn = t->fn;
    void *arg = t->arg;
    free(t);
    fn(arg);
    return NULL;
}

typedef struct {
    pthread_mutex_t mu;
    bool test_running;
    bool spawn_fail;
    bool abort_next_wifi;
    int wifi_delay_ms;
    int sub_delay_ms;
    int geoip_delay_ms;
    const char *wifi_err;
    const char *sub_err;
    const char *geoip_err;
    int wifi_calls;
    int sub_calls;
    int geoip_calls;
    int wifi_done_calls;
    int dl_done_calls;
    bool last_wifi_aborted;
    char last_wifi_done_err[96];
    async_dl_kind_t last_dl_done_kind;
    char last_dl_done_err[96];
    char last_wifi_ssid[33];
    char last_wifi_pw[64];
    bool last_wifi_from_saved;
    char last_sub_url[1025];
    bool last_keep_url;
    char last_geoip_url[1025];
    bool last_geoip_keep_url;
    int geoip_ex_calls;
    int active_workers;
    int max_active_workers;
    pthread_t threads[8];
    int thread_count;
} mock_async_ctx_t;

static int64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void sleep_ms(int ms)
{
    if (ms <= 0) return;
    struct timespec ts = {ms / 1000, (long)(ms % 1000) * 1000000L};
    nanosleep(&ts, NULL);
}

static void mock_async_lock(void *raw)
{
    pthread_mutex_lock(&((mock_async_ctx_t *)raw)->mu);
}

static void mock_async_unlock(void *raw)
{
    pthread_mutex_unlock(&((mock_async_ctx_t *)raw)->mu);
}

static bool mock_async_test_running(void *raw)
{
    return ((mock_async_ctx_t *)raw)->test_running;
}

static bool mock_async_spawn(async_task_fn fn, void *arg, void *raw)
{
    mock_async_ctx_t *m = raw;
    if (m->spawn_fail || m->thread_count >= 8) return false;
    host_thread_arg_t *t = malloc(sizeof *t);
    if (!t) return false;
    t->fn = fn;
    t->arg = arg;
    if (pthread_create(&m->threads[m->thread_count], NULL, host_thread_entry, t) != 0) {
        free(t);
        return false;
    }
    m->thread_count++;
    return true;
}

static const char *mock_async_run_wifi(const char *ssid, const char *password, bool from_saved,
                                       uint32_t gen, bool *aborted, void *raw)
{
    (void)gen;
    mock_async_ctx_t *m = raw;
    pthread_mutex_lock(&m->mu);
    m->wifi_calls++;
    snprintf(m->last_wifi_ssid, sizeof m->last_wifi_ssid, "%s", ssid);
    snprintf(m->last_wifi_pw, sizeof m->last_wifi_pw, "%s", password);
    m->last_wifi_from_saved = from_saved;
    int delay = m->wifi_delay_ms;
    const char *err = m->wifi_err;
    bool abort_flag = m->abort_next_wifi;
    m->active_workers++;
    if (m->active_workers > m->max_active_workers) m->max_active_workers = m->active_workers;
    pthread_mutex_unlock(&m->mu);

    sleep_ms(delay);

    pthread_mutex_lock(&m->mu);
    m->active_workers--;
    pthread_mutex_unlock(&m->mu);

    *aborted = abort_flag;
    return abort_flag ? NULL : err;
}

static void mock_async_on_wifi_done(const char *error, bool aborted, void *raw)
{
    mock_async_ctx_t *m = raw;
    pthread_mutex_lock(&m->mu);
    m->wifi_done_calls++;
    m->last_wifi_aborted = aborted;
    snprintf(m->last_wifi_done_err, sizeof m->last_wifi_done_err, "%s", error ? error : "");
    pthread_mutex_unlock(&m->mu);
}

static const char *mock_async_run_sub(const char *url, bool keep_url, void *raw)
{
    mock_async_ctx_t *m = raw;
    pthread_mutex_lock(&m->mu);
    m->sub_calls++;
    snprintf(m->last_sub_url, sizeof m->last_sub_url, "%s", url);
    m->last_keep_url = keep_url;
    int delay = m->sub_delay_ms;
    const char *err = m->sub_err;
    m->active_workers++;
    if (m->active_workers > m->max_active_workers) m->max_active_workers = m->active_workers;
    pthread_mutex_unlock(&m->mu);

    sleep_ms(delay);

    pthread_mutex_lock(&m->mu);
    m->active_workers--;
    pthread_mutex_unlock(&m->mu);
    return err;
}

static const char *mock_async_run_geoip(const char *url, void *raw)
{
    mock_async_ctx_t *m = raw;
    pthread_mutex_lock(&m->mu);
    m->geoip_calls++;
    snprintf(m->last_geoip_url, sizeof m->last_geoip_url, "%s", url);
    int delay = m->geoip_delay_ms;
    const char *err = m->geoip_err;
    m->active_workers++;
    if (m->active_workers > m->max_active_workers) m->max_active_workers = m->active_workers;
    pthread_mutex_unlock(&m->mu);

    sleep_ms(delay);

    pthread_mutex_lock(&m->mu);
    m->active_workers--;
    pthread_mutex_unlock(&m->mu);
    return err;
}

static void mock_async_on_dl_done(async_dl_kind_t kind, const char *error, void *raw)
{
    mock_async_ctx_t *m = raw;
    pthread_mutex_lock(&m->mu);
    m->dl_done_calls++;
    m->last_dl_done_kind = kind;
    snprintf(m->last_dl_done_err, sizeof m->last_dl_done_err, "%s", error ? error : "");
    pthread_mutex_unlock(&m->mu);
}

static void mock_async_init(mock_async_ctx_t *m, async_ops_t *ops)
{
    memset(m, 0, sizeof *m);
    pthread_mutex_init(&m->mu, NULL);
    async_ops_hooks_t hooks = {
        .ctx = m,
        .lock = mock_async_lock,
        .unlock = mock_async_unlock,
        .test_running = mock_async_test_running,
        .spawn_wifi = mock_async_spawn,
        .spawn_dl = mock_async_spawn,
        .run_wifi = mock_async_run_wifi,
        .on_wifi_done = mock_async_on_wifi_done,
        .run_sub = mock_async_run_sub,
        .run_geoip = mock_async_run_geoip,
        .on_dl_done = mock_async_on_dl_done,
    };
    async_ops_init(ops, &hooks);
}

static void mock_async_cleanup(mock_async_ctx_t *m)
{
    for (int i = 0; i < m->thread_count; i++)
        pthread_join(m->threads[i], NULL);
    pthread_mutex_destroy(&m->mu);
}

static async_wifi_status_t wait_wifi_idle_or_failed(async_ops_t *ops)
{
    for (int i = 0; i < 200; i++) {
        async_wifi_status_t st = async_ops_wifi_status(ops);
        if (st.state != ASYNC_WIFI_CONNECTING) return st;
        sleep_ms(10);
    }
    return async_ops_wifi_status(ops);
}

static async_dl_status_t wait_dl_idle_or_failed(async_ops_t *ops)
{
    for (int i = 0; i < 200; i++) {
        async_dl_status_t st = async_ops_dl_status(ops);
        if (st.state != ASYNC_DL_DOWNLOADING) return st;
        sleep_ms(10);
    }
    return async_ops_dl_status(ops);
}

static void async_wifi_returns_immediately_and_converges_idle(void)
{
    mock_async_ctx_t m;
    async_ops_t ops;
    mock_async_init(&m, &ops);
    m.wifi_delay_ms = 120;

    int64_t t0 = now_ms();
    async_start_result_t r = async_ops_start_wifi(&ops, "Home24", "secret123", false);
    int64_t dt = now_ms() - t0;

    TEST_ASSERT_EQUAL(202, r.http_status);
    TEST_ASSERT_NULL(r.error);
    TEST_ASSERT_LESS_OR_EQUAL(200, dt);

    async_wifi_status_t st = async_ops_wifi_status(&ops);
    TEST_ASSERT_EQUAL(ASYNC_WIFI_CONNECTING, st.state);
    TEST_ASSERT_EQUAL_STRING("connecting", async_wifi_state_str(st.state));
    TEST_ASSERT_EQUAL_STRING("Home24", st.ssid);
    TEST_ASSERT_EQUAL_STRING("", st.error);
    TEST_ASSERT_TRUE(async_ops_wifi_busy(&ops));

    async_start_result_t dup = async_ops_start_wifi(&ops, "Other", "pw", false);
    TEST_ASSERT_EQUAL(409, dup.http_status);
    TEST_ASSERT_NOT_NULL(dup.error);

    st = wait_wifi_idle_or_failed(&ops);
    TEST_ASSERT_EQUAL(ASYNC_WIFI_IDLE, st.state);
    TEST_ASSERT_EQUAL_STRING("idle", async_wifi_state_str(st.state));
    TEST_ASSERT_EQUAL_STRING("", st.ssid);
    TEST_ASSERT_EQUAL_STRING("", st.error);
    TEST_ASSERT_FALSE(async_ops_wifi_busy(&ops));
    TEST_ASSERT_EQUAL(1, m.wifi_calls);
    TEST_ASSERT_EQUAL(1, m.wifi_done_calls);
    TEST_ASSERT_FALSE(m.last_wifi_aborted);
    TEST_ASSERT_EQUAL_STRING("", m.last_wifi_done_err);
    mock_async_cleanup(&m);
}

static void async_wifi_failure_validation_and_cancel(void)
{
    mock_async_ctx_t m;
    async_ops_t ops;
    mock_async_init(&m, &ops);

    async_start_result_t bad = async_ops_start_wifi(&ops, "", "pw", false);
    TEST_ASSERT_EQUAL(422, bad.http_status);
    TEST_ASSERT_NOT_NULL(bad.error);
    TEST_ASSERT_EQUAL(0, m.wifi_calls);

    char long_ssid[35];
    memset(long_ssid, 'x', 33);
    long_ssid[33] = 0;
    bad = async_ops_start_wifi(&ops, long_ssid, "pw", false);
    TEST_ASSERT_EQUAL(422, bad.http_status);
    TEST_ASSERT_EQUAL(0, m.wifi_calls);

    m.wifi_delay_ms = 80;
    m.wifi_err = "Wi-Fi 连接失败，请检查网络名称和密码";
    async_start_result_t r = async_ops_start_wifi(&ops, "BadNet", "wrongpw", false);
    TEST_ASSERT_EQUAL(202, r.http_status);
    async_wifi_status_t st = wait_wifi_idle_or_failed(&ops);
    TEST_ASSERT_EQUAL(ASYNC_WIFI_FAILED, st.state);
    TEST_ASSERT_EQUAL_STRING("failed", async_wifi_state_str(st.state));
    TEST_ASSERT_EQUAL_STRING("BadNet", st.ssid);
    TEST_ASSERT_EQUAL_STRING("Wi-Fi 连接失败，请检查网络名称和密码", st.error);
    TEST_ASSERT_EQUAL(1, m.wifi_done_calls);
    TEST_ASSERT_EQUAL_STRING("Wi-Fi 连接失败，请检查网络名称和密码", m.last_wifi_done_err);

    /* Cancel while connecting must reset to idle and prevent stale failure overwrite */
    m.wifi_delay_ms = 120;
    r = async_ops_start_wifi(&ops, "CancelNet", "pw", true);
    TEST_ASSERT_EQUAL(202, r.http_status);
    async_ops_wifi_cancel(&ops);
    st = async_ops_wifi_status(&ops);
    TEST_ASSERT_EQUAL(ASYNC_WIFI_IDLE, st.state);
    TEST_ASSERT_EQUAL_STRING("", st.ssid);
    TEST_ASSERT_EQUAL_STRING("", st.error);
    mock_async_cleanup(&m);
    st = async_ops_wifi_status(&ops);
    TEST_ASSERT_EQUAL(ASYNC_WIFI_IDLE, st.state);
    TEST_ASSERT_EQUAL_STRING("", st.error);
}

static void async_sub_returns_immediately_and_converges(void)
{
    mock_async_ctx_t m;
    async_ops_t ops;
    mock_async_init(&m, &ops);
    m.sub_delay_ms = 120;

    /* Invalid URL rejected synchronously with 422 */
    async_start_result_t bad = async_ops_start_sub(&ops, "ftp://bad.example/sub", "https://saved/sub", false);
    TEST_ASSERT_EQUAL(422, bad.http_status);
    TEST_ASSERT_NOT_NULL(bad.error);
    TEST_ASSERT_EQUAL(0, m.sub_calls);

    /* Probe running blocks sub with 409 */
    m.test_running = true;
    async_start_result_t busy = async_ops_start_sub(&ops, "", "https://saved/sub", false);
    TEST_ASSERT_EQUAL(409, busy.http_status);
    m.test_running = false;

    /* Empty req_url falls back to saved current_url (/save {}) and returns 202 <= 200ms */
    int64_t t0 = now_ms();
    async_start_result_t r = async_ops_start_sub(&ops, "", "https://saved/sub", false);
    int64_t dt = now_ms() - t0;
    TEST_ASSERT_EQUAL(202, r.http_status);
    TEST_ASSERT_LESS_OR_EQUAL(200, dt);

    async_dl_status_t st = async_ops_dl_status(&ops);
    TEST_ASSERT_EQUAL(ASYNC_DL_SUB, st.kind);
    TEST_ASSERT_EQUAL(ASYNC_DL_DOWNLOADING, st.state);
    TEST_ASSERT_EQUAL_STRING("sub", async_dl_kind_str(st.kind));
    TEST_ASSERT_EQUAL_STRING("downloading", async_dl_state_str(st.state));
    TEST_ASSERT_TRUE(async_ops_dl_busy(&ops));

    /* GeoIP / second sub while downloading rejected with 409 */
    TEST_ASSERT_EQUAL(409, async_ops_start_geoip(&ops, "https://example.com/cn.txt", "").http_status);
    TEST_ASSERT_EQUAL(409, async_ops_start_sub(&ops, "https://other/sub", "", false).http_status);

    st = wait_dl_idle_or_failed(&ops);
    TEST_ASSERT_EQUAL(ASYNC_DL_NONE, st.kind);
    TEST_ASSERT_NULL(async_dl_kind_str(st.kind));
    TEST_ASSERT_EQUAL(ASYNC_DL_IDLE, st.state);
    TEST_ASSERT_EQUAL_STRING("", st.error);
    TEST_ASSERT_EQUAL_STRING("https://saved/sub", m.last_sub_url);
    TEST_ASSERT_FALSE(m.last_keep_url);
    TEST_ASSERT_EQUAL(1, m.dl_done_calls);
    TEST_ASSERT_EQUAL(ASYNC_DL_SUB, m.last_dl_done_kind);

    /* Failure path sets dl.kind=sub, dl.state=failed, dl.error */
    m.sub_delay_ms = 60;
    m.sub_err = "订阅服务器连接失败，请检查地址和网络";
    r = async_ops_start_sub(&ops, "https://one.time/sub", "https://saved/sub", true);
    TEST_ASSERT_EQUAL(202, r.http_status);
    st = wait_dl_idle_or_failed(&ops);
    TEST_ASSERT_EQUAL(ASYNC_DL_SUB, st.kind);
    TEST_ASSERT_EQUAL(ASYNC_DL_FAILED, st.state);
    TEST_ASSERT_EQUAL_STRING("订阅服务器连接失败，请检查地址和网络", st.error);
    TEST_ASSERT_TRUE(m.last_keep_url);
    mock_async_cleanup(&m);
}

static void async_geoip_returns_immediately_and_converges(void)
{
    mock_async_ctx_t m;
    async_ops_t ops;
    mock_async_init(&m, &ops);
    m.geoip_delay_ms = 120;

    TEST_ASSERT_EQUAL(422, async_ops_start_geoip(&ops, "ftp://bad/cn.txt", GEOIP_DEFAULT_URL).http_status);
    m.test_running = true;
    TEST_ASSERT_EQUAL(409, async_ops_start_geoip(&ops, "", GEOIP_DEFAULT_URL).http_status);
    m.test_running = false;

    int64_t t0 = now_ms();
    async_start_result_t r = async_ops_start_geoip(&ops, "", "http://192.168.88.2:9000/cn.txt");
    int64_t dt = now_ms() - t0;
    TEST_ASSERT_EQUAL(202, r.http_status);
    TEST_ASSERT_LESS_OR_EQUAL(200, dt);

    async_dl_status_t st = async_ops_dl_status(&ops);
    TEST_ASSERT_EQUAL(ASYNC_DL_GEOIP, st.kind);
    TEST_ASSERT_EQUAL(ASYNC_DL_DOWNLOADING, st.state);
    TEST_ASSERT_EQUAL_STRING("geoip", async_dl_kind_str(st.kind));

    st = wait_dl_idle_or_failed(&ops);
    TEST_ASSERT_EQUAL(ASYNC_DL_NONE, st.kind);
    TEST_ASSERT_EQUAL(ASYNC_DL_IDLE, st.state);
    TEST_ASSERT_EQUAL_STRING("", st.error);
    TEST_ASSERT_EQUAL_STRING("http://192.168.88.2:9000/cn.txt", m.last_geoip_url);

    m.geoip_delay_ms = 60;
    m.geoip_err = "GEOIP 内容空或格式错误";
    r = async_ops_start_geoip(&ops, "https://example.com/bad.txt", "http://192.168.88.2:9000/cn.txt");
    TEST_ASSERT_EQUAL(202, r.http_status);
    st = wait_dl_idle_or_failed(&ops);
    TEST_ASSERT_EQUAL(ASYNC_DL_GEOIP, st.kind);
    TEST_ASSERT_EQUAL(ASYNC_DL_FAILED, st.state);
    TEST_ASSERT_EQUAL_STRING("GEOIP 内容空或格式错误", st.error);
    TEST_ASSERT_EQUAL(2, m.dl_done_calls);
    TEST_ASSERT_EQUAL(ASYNC_DL_GEOIP, m.last_dl_done_kind);
    mock_async_cleanup(&m);
}

static void async_wifi_and_dl_run_concurrently(void)
{
    mock_async_ctx_t m;
    async_ops_t ops;
    mock_async_init(&m, &ops);
    m.wifi_delay_ms = 120;
    m.sub_delay_ms = 120;

    async_start_result_t rw = async_ops_start_wifi(&ops, "Home24", "pw123", false);
    async_start_result_t rd = async_ops_start_sub(&ops, "https://example.com/sub", "", false);
    TEST_ASSERT_EQUAL(202, rw.http_status);
    TEST_ASSERT_EQUAL(202, rd.http_status);

    TEST_ASSERT_EQUAL(ASYNC_WIFI_CONNECTING, async_ops_wifi_status(&ops).state);
    TEST_ASSERT_EQUAL(ASYNC_DL_DOWNLOADING, async_ops_dl_status(&ops).state);

    async_wifi_status_t wst = wait_wifi_idle_or_failed(&ops);
    async_dl_status_t dst = wait_dl_idle_or_failed(&ops);
    TEST_ASSERT_EQUAL(ASYNC_WIFI_IDLE, wst.state);
    TEST_ASSERT_EQUAL(ASYNC_DL_IDLE, dst.state);
    TEST_ASSERT_EQUAL(2, m.max_active_workers);
    mock_async_cleanup(&m);
}

typedef struct {
    char value[16];
    int commits;
    bool fail;
} mock_ap_nvs_t;

static bool mock_ap_key_save(const char *key, void *ctx)
{
    mock_ap_nvs_t *nvs = ctx;
    if (nvs->fail) return false;
    snprintf(nvs->value, sizeof nvs->value, "%s", key);
    nvs->commits++;
    return true;
}

static void ap_key_rotate_overwrites_nvs_every_boot(void)
{
    /*
     * config_web_start() relies on ESP-IDF Wi-Fi/NVS target APIs and cannot run
     * directly on host; walkthrough confirms load_config() resets ap_key/ap_key_set
     * without reading NVS "ap_key", and config_web_start() calls
     * ap_key_rotate(ap_key, esp_random(), persist_ap_key, NULL) unconditionally.
     */
    mock_ap_nvs_t nvs = {.value = "12345678"};

    char key1[16] = {0};
    bool set1 = ap_key_rotate(key1, 42u, mock_ap_key_save, &nvs);
    TEST_ASSERT_TRUE(set1);
    TEST_ASSERT_TRUE(ap_key_valid(key1));
    TEST_ASSERT_EQUAL_STRING("00000042", key1);
    TEST_ASSERT_EQUAL_STRING(key1, nvs.value);
    TEST_ASSERT_EQUAL(1, nvs.commits);

    char key2[16] = {0};
    bool set2 = ap_key_rotate(key2, 100000099u, mock_ap_key_save, &nvs);
    TEST_ASSERT_TRUE(set2);
    TEST_ASSERT_TRUE(ap_key_valid(key2));
    TEST_ASSERT_EQUAL_STRING("00000099", key2);
    TEST_ASSERT_NOT_EQUAL(0, strcmp(key1, key2));
    TEST_ASSERT_EQUAL_STRING(key2, nvs.value);
    TEST_ASSERT_EQUAL(2, nvs.commits);
}

static void ap_key_rotate_failure_marks_unpersisted_and_validates_format(void)
{
    mock_ap_nvs_t nvs = {.value = "11111111", .fail = true};
    char key[16] = {0};
    bool set = ap_key_rotate(key, 87654321u, mock_ap_key_save, &nvs);
    TEST_ASSERT_FALSE(set);
    TEST_ASSERT_TRUE(ap_key_valid(key));
    TEST_ASSERT_EQUAL_STRING("87654321", key);
    TEST_ASSERT_EQUAL_STRING("11111111", nvs.value);
    TEST_ASSERT_EQUAL(0, nvs.commits);

    TEST_ASSERT_FALSE(ap_key_valid(NULL));
    TEST_ASSERT_FALSE(ap_key_valid(""));
    TEST_ASSERT_FALSE(ap_key_valid("1234567"));
    TEST_ASSERT_FALSE(ap_key_valid("123456789"));
    TEST_ASSERT_FALSE(ap_key_valid("1234abcd"));
    TEST_ASSERT_TRUE(ap_key_valid("00000000"));
    TEST_ASSERT_TRUE(ap_key_valid("99999999"));
}

static void boot_egress_first_probe_ok_selects_host(void)
{
    boot_egress_decision_t empty = boot_egress_decide(NULL, 0, 1000);
    TEST_ASSERT_EQUAL(BOOT_EGRESS_PENDING, empty.action);
    TEST_ASSERT_EQUAL_STRING("pending", boot_egress_action_str(empty.action));

    const boot_egress_probe_t p[] = {{.usb_link = true, .host_ok = true}};
    boot_egress_decision_t dec = boot_egress_decide(p, 1, 5000);
    TEST_ASSERT_EQUAL(BOOT_EGRESS_HOST, dec.action);
    TEST_ASSERT_FALSE(dec.wifi_egress);
    TEST_ASSERT_EQUAL_INT64(0, dec.next_retry_ms);
    TEST_ASSERT_EQUAL_STRING("host", boot_egress_action_str(dec.action));
}

static void boot_egress_first_fail_then_retry_ok_selects_host(void)
{
    const boot_egress_probe_t p1[] = {{.usb_link = true, .host_ok = false}};
    boot_egress_decision_t d1 = boot_egress_decide(p1, 1, 1234);
    TEST_ASSERT_EQUAL(BOOT_EGRESS_RETRY, d1.action);
    TEST_ASSERT_EQUAL_INT64(1234 + BOOT_EGRESS_RETRY_DELAY_MS, d1.next_retry_ms);
    TEST_ASSERT_EQUAL_STRING("retrying", boot_egress_action_str(d1.action));

    const boot_egress_probe_t p2[] = {
        {.usb_link = true, .host_ok = false},
        {.usb_link = true, .host_ok = true},
    };
    boot_egress_decision_t d2 = boot_egress_decide(p2, 2, 31234);
    TEST_ASSERT_EQUAL(BOOT_EGRESS_HOST, d2.action);
    TEST_ASSERT_FALSE(d2.wifi_egress);
    TEST_ASSERT_EQUAL_INT64(0, d2.next_retry_ms);
}

static void boot_egress_double_fail_selects_wifi(void)
{
    const boot_egress_probe_t p[] = {
        {.usb_link = true, .host_ok = false},
        {.usb_link = true, .host_ok = false},
    };
    boot_egress_decision_t dec = boot_egress_decide(p, 2, 40000);
    TEST_ASSERT_EQUAL(BOOT_EGRESS_WIFI, dec.action);
    TEST_ASSERT_TRUE(dec.wifi_egress);
    TEST_ASSERT_EQUAL_INT64(0, dec.next_retry_ms);
    TEST_ASSERT_EQUAL_STRING("wifi", boot_egress_action_str(dec.action));
}

static void boot_egress_dead_usb_link_cannot_pass_and_falls_to_wifi(void)
{
    const boot_egress_probe_t dead_once[] = {{.usb_link = false, .host_ok = true}};
    boot_egress_decision_t d1 = boot_egress_decide(dead_once, 1, 2000);
    TEST_ASSERT_EQUAL(BOOT_EGRESS_RETRY, d1.action);
    TEST_ASSERT_EQUAL_INT64(32000, d1.next_retry_ms);

    const boot_egress_probe_t dead_twice[] = {
        {.usb_link = false, .host_ok = true},
        {.usb_link = false, .host_ok = true},
    };
    boot_egress_decision_t d2 = boot_egress_decide(dead_twice, 2, 32000);
    TEST_ASSERT_EQUAL(BOOT_EGRESS_WIFI, d2.action);
    TEST_ASSERT_TRUE(d2.wifi_egress);
    TEST_ASSERT_EQUAL_INT64(0, d2.next_retry_ms);

    const boot_egress_probe_t recovered[] = {
        {.usb_link = false, .host_ok = true},
        {.usb_link = true, .host_ok = true},
    };
    boot_egress_decision_t d3 = boot_egress_decide(recovered, 2, 32000);
    TEST_ASSERT_EQUAL(BOOT_EGRESS_HOST, d3.action);
    TEST_ASSERT_FALSE(d3.wifi_egress);
    TEST_ASSERT_EQUAL_INT64(0, d3.next_retry_ms);
}

static const char *mock_async_run_geoip_ex(const char *url, bool keep_url, void *raw)
{
    mock_async_ctx_t *m = raw;
    pthread_mutex_lock(&m->mu);
    m->geoip_ex_calls++;
    snprintf(m->last_geoip_url, sizeof m->last_geoip_url, "%s", url);
    m->last_geoip_keep_url = keep_url;
    int delay = m->geoip_delay_ms;
    const char *err = m->geoip_err;
    pthread_mutex_unlock(&m->mu);

    sleep_ms(delay);
    return err;
}

static void geoip_backup_persist_cap_and_failure_clears_stale(void)
{
    const char *txt = "203.0.113.0/24\n";
    geoip_db_t db = {0};
    TEST_ASSERT_EQUAL(ESP_OK, geoip_parse_text(txt, strlen(txt), &db));
    TEST_ASSERT_EQUAL_UINT(20, geoip_blob_size(&db));

    mock_geoip_backup_t bk = {0};
    TEST_ASSERT_TRUE(geoip_overlay_backup_persist(&db, 20, mock_backup_save, mock_backup_clear, &bk));
    TEST_ASSERT_EQUAL(1, bk.save_calls);
    TEST_ASSERT_EQUAL(0, bk.clear_calls);
    TEST_ASSERT_NOT_NULL(bk.data);

    TEST_ASSERT_FALSE(geoip_overlay_backup_persist(&db, 19, mock_backup_save, mock_backup_clear, &bk));
    TEST_ASSERT_EQUAL(1, bk.save_calls);
    TEST_ASSERT_EQUAL(1, bk.clear_calls);
    TEST_ASSERT_NULL(bk.data);

    bk.save_fail = true;
    TEST_ASSERT_FALSE(geoip_overlay_backup_persist(&db, 1024, mock_backup_save, mock_backup_clear, &bk));
    TEST_ASSERT_EQUAL(2, bk.save_calls);
    TEST_ASSERT_EQUAL(2, bk.clear_calls);
    geoip_free(&db);

    mock_async_ctx_t m;
    async_ops_t ops;
    mock_async_init(&m, &ops);
    ops.hooks.run_geoip_ex = mock_async_run_geoip_ex;
    async_start_result_t r = async_ops_start_geoip_ex(&ops, "http://192.168.88.2:9000/cn.txt",
                                                      GEOIP_DEFAULT_URL, true);
    TEST_ASSERT_EQUAL(202, r.http_status);
    async_dl_status_t st = wait_dl_idle_or_failed(&ops);
    TEST_ASSERT_EQUAL(ASYNC_DL_IDLE, st.state);
    TEST_ASSERT_EQUAL(1, m.geoip_ex_calls);
    TEST_ASSERT_EQUAL(0, m.geoip_calls);
    TEST_ASSERT_EQUAL_STRING("http://192.168.88.2:9000/cn.txt", m.last_geoip_url);
    TEST_ASSERT_TRUE(m.last_geoip_keep_url);
    mock_async_cleanup(&m);
}

static void local_portal_request_line_normalizes_absolute_and_origin(void)
{
    local_portal_req_t req;

    const char *l1 = "GET http://192.168.88.1/ HTTP/1.1\r\n";
    TEST_ASSERT_EQUAL(0, local_portal_parse_request_line(l1, strlen(l1), &req));
    TEST_ASSERT_EQUAL_STRING("GET", req.method);
    TEST_ASSERT_EQUAL_STRING("/", req.uri);
    TEST_ASSERT_EQUAL_STRING("/", req.path);
    TEST_ASSERT_FALSE(req.head_only);

    const char *l2 = "GET http://192.168.88.1 HTTP/1.1";
    TEST_ASSERT_EQUAL(0, local_portal_parse_request_line(l2, strlen(l2), &req));
    TEST_ASSERT_EQUAL_STRING("/", req.uri);
    TEST_ASSERT_EQUAL_STRING("/", req.path);

    const char *l3 = "GET http://192.168.88.1:80/api/nodes?type=ss&audit=1 HTTP/1.1\r\n";
    TEST_ASSERT_EQUAL(0, local_portal_parse_request_line(l3, strlen(l3), &req));
    TEST_ASSERT_EQUAL_STRING("/api/nodes?type=ss&audit=1", req.uri);
    TEST_ASSERT_EQUAL_STRING("/api/nodes", req.path);

    const char *l4 = "GET http://192.168.88.1?lang=en HTTP/1.1\r\n";
    TEST_ASSERT_EQUAL(0, local_portal_parse_request_line(l4, strlen(l4), &req));
    TEST_ASSERT_EQUAL_STRING("/?lang=en", req.uri);
    TEST_ASSERT_EQUAL_STRING("/", req.path);

    const char *l5 = "HEAD HTTP://192.168.88.1/app.js#top HTTP/1.1\r\n";
    TEST_ASSERT_EQUAL(0, local_portal_parse_request_line(l5, strlen(l5), &req));
    TEST_ASSERT_EQUAL_STRING("HEAD", req.method);
    TEST_ASSERT_EQUAL_STRING("/app.js", req.uri);
    TEST_ASSERT_EQUAL_STRING("/app.js", req.path);
    TEST_ASSERT_TRUE(req.head_only);

    const char *l6 = "GET /api/status?audit=1 HTTP/1.0\r\n";
    TEST_ASSERT_EQUAL(0, local_portal_parse_request_line(l6, strlen(l6), &req));
    TEST_ASSERT_EQUAL_STRING("/api/status?audit=1", req.uri);
    TEST_ASSERT_EQUAL_STRING("/api/status", req.path);

    const char *bad1 = "GET https://192.168.88.1/ HTTP/1.1\r\n";
    TEST_ASSERT_EQUAL(400, local_portal_parse_request_line(bad1, strlen(bad1), &req));
    const char *bad2 = "GET http:/// HTTP/1.1\r\n";
    TEST_ASSERT_EQUAL(400, local_portal_parse_request_line(bad2, strlen(bad2), &req));
    const char *bad3 = "GET http://192.168.88.1/ HTTP/2.0\r\n";
    TEST_ASSERT_EQUAL(400, local_portal_parse_request_line(bad3, strlen(bad3), &req));
    const char bad_nul[] = "GET /a\0b HTTP/1.1\r\n";
    TEST_ASSERT_EQUAL(400, local_portal_parse_request_line(bad_nul, sizeof bad_nul - 1, &req));

    char long_line[LOCAL_PORTAL_MAX_URI + 64];
    memcpy(long_line, "GET /", 5);
    memset(long_line + 5, 'a', LOCAL_PORTAL_MAX_URI);
    memcpy(long_line + 5 + LOCAL_PORTAL_MAX_URI, " HTTP/1.1\r\n", 11);
    TEST_ASSERT_EQUAL(414, local_portal_parse_request_line(long_line, 5 + LOCAL_PORTAL_MAX_URI + 11, &req));
}

static void local_portal_headers_parse_and_reject(void)
{
    local_portal_req_t req;
    memset(&req, 0, sizeof req);
    const char *ok = "Host: 192.168.88.1\r\ncontent-type: application/json \r\nContent-Length: 15\r\nExpect: 100-Continue\r\n";
    TEST_ASSERT_EQUAL(0, local_portal_parse_headers(ok, strlen(ok), &req));
    TEST_ASSERT_EQUAL_STRING("application/json", req.content_type);
    TEST_ASSERT_TRUE(req.has_content_length);
    TEST_ASSERT_EQUAL_UINT(15, req.content_length);
    TEST_ASSERT_TRUE(req.expect_continue);

    memset(&req, 0, sizeof req);
    const char *te = "Transfer-Encoding: chunked\r\n";
    TEST_ASSERT_EQUAL(400, local_portal_parse_headers(te, strlen(te), &req));

    memset(&req, 0, sizeof req);
    const char *dup = "Content-Length: 5\r\nContent-Length: 6\r\n";
    TEST_ASSERT_EQUAL(400, local_portal_parse_headers(dup, strlen(dup), &req));

    memset(&req, 0, sizeof req);
    const char *big = "Content-Length: 36865\r\n";
    TEST_ASSERT_EQUAL(413, local_portal_parse_headers(big, strlen(big), &req));
}

static void local_portal_route_matching(void)
{
    TEST_ASSERT_EQUAL(LOCAL_ROUTE_INDEX, local_portal_match_route("GET", "/"));
    TEST_ASSERT_EQUAL(LOCAL_ROUTE_INDEX, local_portal_match_route("HEAD", "/"));
    TEST_ASSERT_EQUAL(LOCAL_ROUTE_APP_JS, local_portal_match_route("GET", "/app.js"));
    TEST_ASSERT_EQUAL(LOCAL_ROUTE_APP_JS, local_portal_match_route("HEAD", "/app.js"));
    TEST_ASSERT_EQUAL(LOCAL_ROUTE_STATUS, local_portal_match_route("GET", "/api/nodes"));
    TEST_ASSERT_EQUAL(LOCAL_ROUTE_STATUS, local_portal_match_route("HEAD", "/api/nodes"));
    TEST_ASSERT_EQUAL(LOCAL_ROUTE_STATUS, local_portal_match_route("GET", "/api/status"));
    TEST_ASSERT_EQUAL(LOCAL_ROUTE_STATUS, local_portal_match_route("HEAD", "/api/status"));
    TEST_ASSERT_EQUAL(LOCAL_ROUTE_EGRESS_PROBE, local_portal_match_route("GET", "/api/egress/probe"));
    TEST_ASSERT_EQUAL(LOCAL_ROUTE_METHOD_NOT_ALLOWED, local_portal_match_route("HEAD", "/api/egress/probe"));

    static const char *const post_routes[] = {
        "/save", "/api/test", "/api/select", "/api/egress", "/api/gproxy",
        "/api/ap", "/api/geoip", "/api/sta", "/api/sta_disc", "/api/wifi_del",
    };
    for (size_t i = 0; i < sizeof post_routes / sizeof post_routes[0]; i++) {
        TEST_ASSERT_EQUAL(LOCAL_ROUTE_POST_API, local_portal_match_route("POST", post_routes[i]));
    }

    TEST_ASSERT_EQUAL(LOCAL_ROUTE_NOT_FOUND, local_portal_match_route("GET", "/favicon.ico"));
    TEST_ASSERT_EQUAL(LOCAL_ROUTE_NOT_FOUND, local_portal_match_route("GET", "/unknown"));
    TEST_ASSERT_EQUAL(LOCAL_ROUTE_METHOD_NOT_ALLOWED, local_portal_match_route("DELETE", "/"));
    TEST_ASSERT_EQUAL(LOCAL_ROUTE_METHOD_NOT_ALLOWED, local_portal_match_route("GET", "/api/egress"));
    TEST_ASSERT_EQUAL(LOCAL_ROUTE_METHOD_NOT_ALLOWED, local_portal_match_route("POST", "/"));
}

typedef struct {
    int fd;
    const char *body;
    bool got_continue;
    char reply[64];
    ssize_t reply_len;
} continue_client_t;

static void *continue_client_thread(void *arg)
{
    continue_client_t *c = arg;
    const char *expected = "HTTP/1.1 100 Continue\r\n\r\n";
    size_t need = strlen(expected);
    size_t got = 0;
    while (got < need) {
        ssize_t n = recv(c->fd, c->reply + got, need - got, 0);
        if (n <= 0) return NULL;
        got += (size_t)n;
    }
    c->reply[got] = '\0';
    c->reply_len = (ssize_t)got;
    c->got_continue = strcmp(c->reply, expected) == 0;
    if (c->got_continue && c->body) {
        size_t blen = strlen(c->body);
        (void)write(c->fd, c->body, blen);
    }
    shutdown(c->fd, SHUT_WR);
    return NULL;
}

static void local_portal_socket_read_plain_empty_headers_and_post_pipelined(void)
{
    int sp[2];
    local_portal_req_t req;
    char *body = NULL;
    size_t body_len = 0;

    /* (a) pre-parsed first_line + empty header terminator "\r\n" */
    TEST_ASSERT_EQUAL(0, socketpair(AF_UNIX, SOCK_STREAM, 0, sp));
    const char *fl_a = "GET http://192.168.88.1/ HTTP/1.1\r\n";
    TEST_ASSERT_EQUAL(2, write(sp[0], "\r\n", 2));
    shutdown(sp[0], SHUT_WR);
    TEST_ASSERT_EQUAL(0, local_portal_read_request(sp[1], (const uint8_t *)fl_a, strlen(fl_a),
                                                   &req, &body, &body_len, NULL));
    TEST_ASSERT_EQUAL_STRING("GET", req.method);
    TEST_ASSERT_EQUAL_STRING("/", req.uri);
    TEST_ASSERT_NULL(body);
    TEST_ASSERT_EQUAL_UINT(0, body_len);
    close(sp[0]);
    close(sp[1]);

    /* (b) pre-parsed POST first_line + headers + pipelined JSON body in one write */
    TEST_ASSERT_EQUAL(0, socketpair(AF_UNIX, SOCK_STREAM, 0, sp));
    const char *fl_b = "POST http://192.168.88.1/api/gproxy HTTP/1.1\r\n";
    const char *payload_b = "Host: 192.168.88.1\r\nContent-Type: application/json\r\nContent-Length: 15\r\n\r\n{\"gproxy\":true}";
    TEST_ASSERT_EQUAL((ssize_t)strlen(payload_b), write(sp[0], payload_b, strlen(payload_b)));
    shutdown(sp[0], SHUT_WR);
    TEST_ASSERT_EQUAL(0, local_portal_read_request(sp[1], (const uint8_t *)fl_b, strlen(fl_b),
                                                   &req, &body, &body_len, NULL));
    TEST_ASSERT_EQUAL_STRING("POST", req.method);
    TEST_ASSERT_EQUAL_STRING("/api/gproxy", req.path);
    TEST_ASSERT_EQUAL_STRING("application/json", req.content_type);
    TEST_ASSERT_EQUAL_UINT(15, body_len);
    TEST_ASSERT_NOT_NULL(body);
    TEST_ASSERT_EQUAL_STRING("{\"gproxy\":true}", body);
    free(body);
    body = NULL;
    close(sp[0]);
    close(sp[1]);

    /* (c) first_line == NULL (SOCKS5 / CONNECT style) */
    TEST_ASSERT_EQUAL(0, socketpair(AF_UNIX, SOCK_STREAM, 0, sp));
    const char *raw_c = "GET / HTTP/1.1\r\nHost: 192.168.88.1\r\n\r\n";
    TEST_ASSERT_EQUAL((ssize_t)strlen(raw_c), write(sp[0], raw_c, strlen(raw_c)));
    shutdown(sp[0], SHUT_WR);
    TEST_ASSERT_EQUAL(0, local_portal_read_request(sp[1], NULL, 0,
                                                   &req, &body, &body_len, NULL));
    TEST_ASSERT_EQUAL_STRING("GET", req.method);
    TEST_ASSERT_EQUAL_STRING("/", req.uri);
    TEST_ASSERT_NULL(body);
    close(sp[0]);
    close(sp[1]);

    /* (d) Expect: 100-continue emits 100 Continue before client sends body */
    TEST_ASSERT_EQUAL(0, socketpair(AF_UNIX, SOCK_STREAM, 0, sp));
    const char *hdr_d = "POST /api/gproxy HTTP/1.1\r\nContent-Type: application/json\r\nContent-Length: 16\r\nExpect: 100-continue\r\n\r\n";
    const char *body_d = "{\"gproxy\":false}";
    continue_client_t cc = {.fd = sp[0], .body = body_d};
    pthread_t th;
    TEST_ASSERT_EQUAL((ssize_t)strlen(hdr_d), write(sp[0], hdr_d, strlen(hdr_d)));
    TEST_ASSERT_EQUAL(0, pthread_create(&th, NULL, continue_client_thread, &cc));
    TEST_ASSERT_EQUAL(0, local_portal_read_request(sp[1], NULL, 0,
                                                   &req, &body, &body_len, NULL));
    pthread_join(th, NULL);
    TEST_ASSERT_TRUE(cc.got_continue);
    TEST_ASSERT_EQUAL_STRING("HTTP/1.1 100 Continue\r\n\r\n", cc.reply);
    TEST_ASSERT_EQUAL_UINT(16, body_len);
    TEST_ASSERT_EQUAL_STRING("{\"gproxy\":false}", body);
    free(body);
    body = NULL;
    close(sp[0]);
    close(sp[1]);

    /* (e) oversized Content-Length returns 413 */
    TEST_ASSERT_EQUAL(0, socketpair(AF_UNIX, SOCK_STREAM, 0, sp));
    const char *raw_e = "POST /save HTTP/1.1\r\nContent-Type: application/json\r\nContent-Length: 40000\r\n\r\n";
    TEST_ASSERT_EQUAL((ssize_t)strlen(raw_e), write(sp[0], raw_e, strlen(raw_e)));
    shutdown(sp[0], SHUT_WR);
    TEST_ASSERT_EQUAL(413, local_portal_read_request(sp[1], NULL, 0,
                                                     &req, &body, &body_len, NULL));
    TEST_ASSERT_NULL(body);
    close(sp[0]);
    close(sp[1]);
}

static void local_portal_response_write_get_and_head(void)
{
    int sp[2];
    const char *payload = "<h1>portal</h1>";
    const char *expected_get =
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: text/html; charset=utf-8\r\n"
        "Content-Length: 15\r\n"
        "Cache-Control: no-store\r\n"
        "X-Frame-Options: DENY\r\n"
        "Connection: close\r\n\r\n"
        "<h1>portal</h1>";

    TEST_ASSERT_EQUAL(0, socketpair(AF_UNIX, SOCK_STREAM, 0, sp));
    TEST_ASSERT_EQUAL(0, local_portal_write_response(sp[1], "200 OK", "text/html; charset=utf-8",
                                                     payload, strlen(payload), true, true, false));
    shutdown(sp[1], SHUT_WR);
    char buf[512] = {0};
    ssize_t n = read(sp[0], buf, sizeof buf - 1);
    TEST_ASSERT_EQUAL((ssize_t)strlen(expected_get), n);
    TEST_ASSERT_EQUAL_STRING(expected_get, buf);
    close(sp[0]);
    close(sp[1]);

    const char *expected_head =
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: text/html; charset=utf-8\r\n"
        "Content-Length: 15\r\n"
        "Cache-Control: no-store\r\n"
        "X-Frame-Options: DENY\r\n"
        "Connection: close\r\n\r\n";
    TEST_ASSERT_EQUAL(0, socketpair(AF_UNIX, SOCK_STREAM, 0, sp));
    TEST_ASSERT_EQUAL(0, local_portal_write_response(sp[1], "200 OK", "text/html; charset=utf-8",
                                                     NULL, strlen(payload), true, true, true));
    shutdown(sp[1], SHUT_WR);
    memset(buf, 0, sizeof buf);
    n = read(sp[0], buf, sizeof buf - 1);
    TEST_ASSERT_EQUAL((ssize_t)strlen(expected_head), n);
    TEST_ASSERT_EQUAL_STRING(expected_head, buf);
    close(sp[0]);
    close(sp[1]);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(egress_is_explicit);
    RUN_TEST(gproxy_persist_default_off);
    RUN_TEST(usb_and_lan_services);
    RUN_TEST(query_filter);
    RUN_TEST(stage_before_commit);
    RUN_TEST(keep_previous_uplink);
    RUN_TEST(remove_non_active_adjusts_index);
    RUN_TEST(remove_active_falls_back_to_first);
    RUN_TEST(remove_last_becomes_empty);
    RUN_TEST(remove_missing_is_noop);
    RUN_TEST(remove_frees_slot_for_update);
    RUN_TEST(idle_action_respects_sta_manual_off);
    RUN_TEST(idle_action_empty_starts_ap_unless_ap_manual_off);
    RUN_TEST(apsta_auto_join_respects_ap_manual_and_failure_latch);
    RUN_TEST(clear_connected_ssid_falls_back_on_remove);
    RUN_TEST(remove_other_ssid_keeps_connected_ssid);
    RUN_TEST(answer_ap_only);
    RUN_TEST(malformed_never_answered);
    RUN_TEST(no_fake_ipv6);
    RUN_TEST(geoip_url_default_and_validation);
    RUN_TEST(geoip_post_success_and_fallback_preserve);
    RUN_TEST(geoip_overlay_recovers_from_embedded_when_missing_or_corrupt);
    RUN_TEST(geoip_overlay_recovers_custom_db_from_backup_across_storage_reset);
    RUN_TEST(geoip_overlay_fallback_when_littlefs_unwritable);
    RUN_TEST(geoip_backup_persist_cap_and_failure_clears_stale);
    RUN_TEST(async_wifi_returns_immediately_and_converges_idle);
    RUN_TEST(async_wifi_failure_validation_and_cancel);
    RUN_TEST(async_sub_returns_immediately_and_converges);
    RUN_TEST(async_geoip_returns_immediately_and_converges);
    RUN_TEST(async_wifi_and_dl_run_concurrently);
    RUN_TEST(ap_key_rotate_overwrites_nvs_every_boot);
    RUN_TEST(ap_key_rotate_failure_marks_unpersisted_and_validates_format);
    RUN_TEST(boot_egress_first_probe_ok_selects_host);
    RUN_TEST(boot_egress_first_fail_then_retry_ok_selects_host);
    RUN_TEST(boot_egress_double_fail_selects_wifi);
    RUN_TEST(boot_egress_dead_usb_link_cannot_pass_and_falls_to_wifi);
    RUN_TEST(local_portal_request_line_normalizes_absolute_and_origin);
    RUN_TEST(local_portal_headers_parse_and_reject);
    RUN_TEST(local_portal_route_matching);
    RUN_TEST(local_portal_socket_read_plain_empty_headers_and_post_pipelined);
    RUN_TEST(local_portal_response_write_get_and_head);
    return UNITY_END();
}
