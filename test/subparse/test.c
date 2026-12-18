#include "unity.h"
#include "subparse.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static node_list_t nodes;
void setUp(void) { nodes.count = 7; }
void tearDown(void) { free(nodes.items); nodes = (node_list_t){0}; }

static void parse_file(const char *name)
{
    char data[4096];
    FILE *f = fopen(name, "rb");
    TEST_ASSERT_NOT_NULL(f);
    size_t n = fread(data, 1, sizeof data-1, f);
    fclose(f);
    data[n] = 0;
    TEST_ASSERT_EQUAL(ESP_OK, subparse(data, &nodes));
}
static void clash_mixed(void)
{
    parse_file("tests/fixtures/sub_clash.yaml");
    TEST_ASSERT_EQUAL(2, nodes.count);
    TEST_ASSERT_EQUAL_STRING("USB, A", nodes.items[0].name);
    TEST_ASSERT_EQUAL_STRING("192.168.88.2", nodes.items[0].host);
    TEST_ASSERT_EQUAL(18388, nodes.items[0].port);
    TEST_ASSERT_EQUAL(SS_AES_256_GCM, nodes.items[0].cipher);
    TEST_ASSERT_EQUAL_STRING("bench:b#2", nodes.items[1].password);
}
static void clash_all_splits(void)
{
    char data[4096];
    FILE *f = fopen("tests/fixtures/sub_clash.yaml", "rb");
    TEST_ASSERT_NOT_NULL(f);
    size_t n = fread(data, 1, sizeof data, f);
    fclose(f);
    TEST_ASSERT_TRUE(n > 0 && n < sizeof data);
    for (size_t i = 0; i <= n; ++i) {
        sub_reader_t *r = sub_reader_new(&nodes);
        TEST_ASSERT_NOT_NULL(r);
        TEST_ASSERT_EQUAL(ESP_OK, sub_reader_feed(r, data, i));
        TEST_ASSERT_EQUAL(ESP_OK, sub_reader_feed(r, data+i, n-i));
        TEST_ASSERT_EQUAL(ESP_OK, sub_reader_finish(r));
        TEST_ASSERT_EQUAL(2, nodes.count);
    }
}
static void wrapped_uris(void)
{
    parse_file("tests/fixtures/sub_base64.txt");
    TEST_ASSERT_EQUAL(2, nodes.count);
    TEST_ASSERT_EQUAL_STRING("HK 1", nodes.items[0].name);
    TEST_ASSERT_EQUAL_STRING("abc:def", nodes.items[0].password);
    TEST_ASSERT_EQUAL(SS_CHACHA20_POLY1305, nodes.items[1].cipher);
    TEST_ASSERT_EQUAL(8389, nodes.items[1].port);
}
static void incompatible_is_empty(void)
{
    parse_file("tests/fixtures/sub_no_ss.yaml");
    TEST_ASSERT_EQUAL(0, nodes.count);
}
static void wrapped_yaml(void)
{
    TEST_ASSERT_EQUAL(ESP_OK, subparse("cHJveGllczoKICAtIHtuYW1lOiBYLCB0eXBlOiBzcywgc2VydmVyOiBhLCBwb3J0OiA4MCwgY2lwaGVyOiBhZXMtMTI4LWdjbSwgcGFzc3dvcmQ6IHB9Cg==", &nodes));
    TEST_ASSERT_EQUAL(1, nodes.count);
    TEST_ASSERT_EQUAL_STRING("X", nodes.items[0].name);
}
static void invalid_fields(void)
{
    const char *s = "proxies:\n - {name: x, type: ss, server: a, port: 65536, cipher: aes-128-gcm, password: p}\n"
                    " - {name: x, type: ss, server: a, port: 80, cipher: aes-128-gcm}\n";
    TEST_ASSERT_EQUAL(ESP_OK, subparse(s, &nodes));
    TEST_ASSERT_EQUAL(0, nodes.count);
    TEST_ASSERT_NOT_EQUAL(ESP_OK, subparse("not valid %%%", &nodes));
    TEST_ASSERT_EQUAL(0, nodes.count);
}
static void bytewise_and_capacity(void)
{
    sub_reader_t *r = sub_reader_new(&nodes);
    TEST_ASSERT_NOT_NULL(r);
    char line[200];
    for (int i = 0; i < 172; i++) {
        snprintf(line, sizeof line, "ss://aes-128-gcm:pw@demo.invalid:8888#node%d\r\n", i);
        for (char *c = line; *c; c++)
            TEST_ASSERT_EQUAL(ESP_OK, sub_reader_feed(r, c, 1));
    }
    TEST_ASSERT_EQUAL(ESP_OK, sub_reader_finish(r));
    TEST_ASSERT_EQUAL(172, nodes.count);
    TEST_ASSERT_EQUAL_STRING("node171", nodes.items[171].name);
}

static void reject_partial_uri_and_plugin(void)
{
    const char *bad = "ss://aes-256-gcm:abc@host:8388?plugin=bad#X\n"
                      "ss://aes-256-gcm:abc@host:8388#%00bad\n";
    TEST_ASSERT_EQUAL(ESP_OK, subparse(bad, &nodes));
    TEST_ASSERT_EQUAL(0, nodes.count);
}

static void errors_clear_stale_output(void)
{
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, subparse(NULL, &nodes));
    TEST_ASSERT_EQUAL(0, nodes.count);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, subparse("", &nodes));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, subparse("cHJ%bad", &nodes));
    char long_line[2100];
    memset(long_line, 'a', sizeof long_line);
    memcpy(long_line, "proxies:\n - ", 12);
    long_line[sizeof long_line - 1] = 0;
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_SIZE, subparse(long_line, &nodes));
    TEST_ASSERT_EQUAL(0, nodes.count);
}

static void cnix(void)
{
    parse_file("test/fixtures/sub_cnix.yaml");
    TEST_ASSERT_EQUAL(7, nodes.count);
    TEST_ASSERT_EQUAL_STRING("VLESS", node_label(nodes.items[0].type));
    TEST_ASSERT_EQUAL_STRING("AnyTLS", node_label(nodes.items[3].type));
    TEST_ASSERT_EQUAL_STRING("SS", node_label(nodes.items[6].type));
    TEST_ASSERT_EQUAL(NODE_VLESS, nodes.items[0].type);
    TEST_ASSERT_EQUAL_STRING("00112233-4455-6677-8899-aabbccddeeff", nodes.items[0].uuid);
    TEST_ASSERT_EQUAL_STRING("xtls-rprx-vision", nodes.items[0].flow);
    TEST_ASSERT_EQUAL_STRING("site.invalid", nodes.items[0].sni);
    TEST_ASSERT_EQUAL_STRING("chrome", nodes.items[0].fingerprint);
    TEST_ASSERT_TRUE(nodes.items[0].tls);
    TEST_ASSERT_EQUAL_STRING("00112233", nodes.items[0].short_id);
    TEST_ASSERT_EQUAL(43, strlen(nodes.items[0].public_key));
    TEST_ASSERT_EQUAL(NODE_ANYTLS, nodes.items[3].type);
    TEST_ASSERT_FALSE(nodes.items[3].insecure);
    TEST_ASSERT_EQUAL_STRING("tls.invalid", nodes.items[3].sni);
    TEST_ASSERT_EQUAL_STRING("lab-only", nodes.items[3].password);
    TEST_ASSERT_EQUAL(NODE_SS, nodes.items[6].type);
}

static void mixed_inline(void)
{
    const char *s = "proxies:\n"
        "- {type: vless, name: v, server: host, port: 123, uuid: 00112233-4455-6677-8899-aabbccddeeff, reality-opts: {public-key: pk, short-id: aa}}\n"
        "- {type: anytls, name: a, server: a, port: 80, server-name: abc, insecure: true, password: p}\n"
        "- {type: vless, name: bad, server: a, port: 80, uuid: abc}\n"
        "proxy-groups:\n- {type: select, name: g, proxies: [a, v]}\n";
    TEST_ASSERT_EQUAL(ESP_OK, subparse(s, &nodes));
    TEST_ASSERT_EQUAL(2, nodes.count);
    TEST_ASSERT_EQUAL_STRING("pk", nodes.items[0].public_key);
    TEST_ASSERT_TRUE(nodes.items[1].insecure);
    TEST_ASSERT_EQUAL_STRING("abc", nodes.items[1].sni);
}

static void grow_and_reload(void)
{
    sub_reader_t *r = sub_reader_new(&nodes);
    char line[128];
    for (int i = 0; i < 340; i++) {
        snprintf(line, sizeof line, "ss://aes-128-gcm:p@host:1#n%d\n", i);
        sub_reader_feed(r, line, strlen(line));
    }
    TEST_ASSERT_EQUAL(ESP_OK, sub_reader_finish(r));
    TEST_ASSERT_EQUAL(340, nodes.count);
    const char *long_utf8 = "🇭🇰 香港 D04 Tomorin Network©️ 高松灯中国优化®";
    TEST_ASSERT_EQUAL(64, strlen(long_utf8));
    strcpy(nodes.items[0].name, long_utf8);
    size_t len;
    void *packed = node_list_pack(&nodes, &len);
    TEST_ASSERT_NOT_NULL(packed);
    uint32_t magic = 0;
    memcpy(&magic, packed, sizeof magic);
    TEST_ASSERT_EQUAL_HEX32(0x4E4F4445u, magic);
    node_list_t restored = {0};
    TEST_ASSERT_FALSE(node_list_unpack(&restored, packed, len-1));
    TEST_ASSERT_TRUE(node_list_unpack(&restored, packed, len));
    TEST_ASSERT_EQUAL(340, restored.count);
    TEST_ASSERT_EQUAL_STRING(long_utf8, restored.items[0].name);
    TEST_ASSERT_EQUAL_STRING("n339", restored.items[339].name);
    free(restored.items);
    free(packed);
}

static void unpack_legacy_nodes_v2_blob(void)
{
    typedef struct {
        char name[64], host[256], password[256];
        char uuid[37], flow[32], sni[256], fingerprint[32];
        char public_key[45], short_id[17];
        uint16_t port;
        ss_cipher_t cipher;
        node_type_t type;
        bool tls, insecure;
    } old_node_t;
    _Static_assert(sizeof(old_node_t) == sizeof(node_t) - 32, "old_node_t layout mismatch");

    enum { LEGACY_PREFIX = 4104 };
    size_t total = LEGACY_PREFIX + 2 * sizeof(old_node_t);
    unsigned char *blob = calloc(1, total);
    TEST_ASSERT_NOT_NULL(blob);
    int counts[2] = {2, 1};
    memcpy(blob, counts, sizeof counts);
    strcpy((char *)blob + sizeof counts, "legacy-select-group");

    old_node_t old_items[2] = {0};
    strcpy(old_items[0].name, "legacy-ss-node");
    strcpy(old_items[0].host, "ss.example.invalid");
    strcpy(old_items[0].password, "pw-ss");
    old_items[0].port = 18388;
    old_items[0].cipher = SS_AES_256_GCM;
    old_items[0].type = NODE_SS;

    memset(old_items[1].name, 'x', 63);
    old_items[1].name[63] = 0;
    strcpy(old_items[1].host, "vless.example.invalid");
    strcpy(old_items[1].uuid, "00112233-4455-6677-8899-aabbccddeeff");
    strcpy(old_items[1].flow, "xtls-rprx-vision");
    strcpy(old_items[1].sni, "site.invalid");
    strcpy(old_items[1].fingerprint, "chrome");
    strcpy(old_items[1].public_key, "AQIDBAUGBwgJCgsMDQ4PEBESExQVFhcYGRobHB0eHyA");
    strcpy(old_items[1].short_id, "00112233");
    old_items[1].port = 443;
    old_items[1].type = NODE_VLESS;
    old_items[1].tls = true;
    old_items[1].insecure = true;

    memcpy(blob + LEGACY_PREFIX, old_items, sizeof old_items);

    node_list_t restored = {0};
    TEST_ASSERT_FALSE(node_list_unpack(&restored, blob, total - 1));
    TEST_ASSERT_TRUE(node_list_unpack(&restored, blob, total));
    TEST_ASSERT_EQUAL(2, restored.count);
    TEST_ASSERT_EQUAL_STRING("legacy-ss-node", restored.items[0].name);
    TEST_ASSERT_EQUAL_STRING("ss.example.invalid", restored.items[0].host);
    TEST_ASSERT_EQUAL_STRING("pw-ss", restored.items[0].password);
    TEST_ASSERT_EQUAL(18388, restored.items[0].port);
    TEST_ASSERT_EQUAL(SS_AES_256_GCM, restored.items[0].cipher);
    TEST_ASSERT_EQUAL(NODE_SS, restored.items[0].type);

    TEST_ASSERT_EQUAL_STRING(old_items[1].name, restored.items[1].name);
    TEST_ASSERT_EQUAL_STRING("vless.example.invalid", restored.items[1].host);
    TEST_ASSERT_EQUAL_STRING("00112233-4455-6677-8899-aabbccddeeff", restored.items[1].uuid);
    TEST_ASSERT_EQUAL_STRING("xtls-rprx-vision", restored.items[1].flow);
    TEST_ASSERT_EQUAL_STRING("site.invalid", restored.items[1].sni);
    TEST_ASSERT_EQUAL_STRING("chrome", restored.items[1].fingerprint);
    TEST_ASSERT_EQUAL_STRING("AQIDBAUGBwgJCgsMDQ4PEBESExQVFhcYGRobHB0eHyA", restored.items[1].public_key);
    TEST_ASSERT_EQUAL_STRING("00112233", restored.items[1].short_id);
    TEST_ASSERT_EQUAL(443, restored.items[1].port);
    TEST_ASSERT_EQUAL(NODE_VLESS, restored.items[1].type);
    TEST_ASSERT_TRUE(restored.items[1].tls);
    TEST_ASSERT_TRUE(restored.items[1].insecure);

    free(restored.items);
    free(blob);
}

static void full_subscription(void)
{
    FILE *f = fopen("test/fixtures/sub_cnix_full.yaml", "rb");
    sub_reader_t *r = sub_reader_new(&nodes);
    TEST_ASSERT_NOT_NULL(r);
    char buf[131];
    if (f) {
        size_t n;
        while ((n = fread(buf, 1, sizeof buf, f)))
            TEST_ASSERT_EQUAL(ESP_OK, sub_reader_feed(r, buf, n));
        TEST_ASSERT_FALSE(ferror(f));
        fclose(f);
    } else {
        // CI has no private subscription. Exercise the same shape with reserved hosts.
        for (int i = 0; i < 174; i++) {
            if (i == 0) strcpy(buf, "proxies:\n");
            else if (i <= 83) snprintf(buf, sizeof buf, "- {name: v%d, type: vless, server: x.invalid, port: 443, uuid: 00112233-4455-6677-8899-aabbccddeeff}\n", i);
            else if (i <= 161) snprintf(buf, sizeof buf, "- {name: a%d, type: anytls, server: x.invalid, port: 443, password: p}\n", i);
            else if (i == 162) strcpy(buf, "proxy-groups:\n");
            else snprintf(buf, sizeof buf, "- {name: g%d, type: select, proxies: [v1]}\n", i);
            TEST_ASSERT_EQUAL(ESP_OK, sub_reader_feed(r, buf, strlen(buf)));
        }
    }
    TEST_ASSERT_EQUAL(ESP_OK, sub_reader_finish(r));
    int counts[3] = {0};
    for (int i = 0; i < nodes.count; i++) counts[nodes.items[i].type]++;
    TEST_ASSERT_EQUAL(83, counts[NODE_VLESS]);
    TEST_ASSERT_EQUAL(78, counts[NODE_ANYTLS]);
    TEST_ASSERT_EQUAL(161, nodes.count);
}

static void substore_emoji_names_all_kept(void)
{
    FILE *f = fopen("test/fixtures/sub_substore.yaml", "rb");
    if (!f) { printf("  skip: fixture absent (public clone)\n"); return; }
    sub_reader_t *r = sub_reader_new(&nodes);
    TEST_ASSERT_NOT_NULL(r);
    char buf[131];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)))
        TEST_ASSERT_EQUAL(ESP_OK, sub_reader_feed(r, buf, n));
    TEST_ASSERT_FALSE(ferror(f));
    fclose(f);
    TEST_ASSERT_EQUAL(ESP_OK, sub_reader_finish(r));
    TEST_ASSERT_EQUAL(161, nodes.count);
    int counts[3] = {0};
    bool has_d04 = false, has_d10 = false, has_pirate = false, has_group = false;
    for (int i = 0; i < nodes.count; i++) {
        counts[nodes.items[i].type]++;
        if (!strcmp(nodes.items[i].name, "🇭🇰 香港 D04 Tomorin Network©️ 高松灯中国优化®")) has_d04 = true;
        if (!strcmp(nodes.items[i].name, "🇭🇰 香港 D10 Tomorin Network©️ 高松灯中国优化®")) has_d10 = true;
        if (!strcmp(nodes.items[i].name, "🏴‍☠️ 1 官网 tcp.bet")) has_pirate = true;
        if (!strcmp(nodes.items[i].name, "🚀 节点选择")) has_group = true;
    }
    TEST_ASSERT_EQUAL(75, counts[NODE_VLESS]);
    TEST_ASSERT_EQUAL(86, counts[NODE_ANYTLS]);
    TEST_ASSERT_TRUE(has_d04);
    TEST_ASSERT_TRUE(has_d10);
    TEST_ASSERT_TRUE(has_pirate);
    TEST_ASSERT_FALSE(has_group);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(cnix);
    RUN_TEST(full_subscription);
    RUN_TEST(substore_emoji_names_all_kept);
    RUN_TEST(mixed_inline);
    RUN_TEST(grow_and_reload);
    RUN_TEST(unpack_legacy_nodes_v2_blob);
    RUN_TEST(clash_mixed);
    RUN_TEST(clash_all_splits);
    RUN_TEST(wrapped_uris);
    RUN_TEST(incompatible_is_empty);
    RUN_TEST(wrapped_yaml);
    RUN_TEST(invalid_fields);
    RUN_TEST(bytewise_and_capacity);
    RUN_TEST(reject_partial_uri_and_plugin);
    RUN_TEST(errors_clear_stale_output);
    return UNITY_END();
}
