#include "unity.h"
#include "ui.h"
#include <stdio.h>
#include <string.h>
void setUp(void) {}
void tearDown(void) {}

static void format_mbps_values(void)
{
    char buf[16];
    ui_format_mbps(0.0, buf, sizeof buf);
    TEST_ASSERT_EQUAL_STRING("0.0", buf);
    ui_format_mbps(0.04, buf, sizeof buf);
    TEST_ASSERT_EQUAL_STRING("0.0", buf);
    ui_format_mbps(-2.5, buf, sizeof buf);
    TEST_ASSERT_EQUAL_STRING("0.0", buf);
    ui_format_mbps(0.0 / 0.0, buf, sizeof buf);
    TEST_ASSERT_EQUAL_STRING("0.0", buf);
    ui_format_mbps(3.846, buf, sizeof buf);
    TEST_ASSERT_EQUAL_STRING("3.8", buf);
    ui_format_mbps(12.36, buf, sizeof buf);
    TEST_ASSERT_EQUAL_STRING("12.4", buf);
    ui_format_mbps(1250.0, buf, sizeof buf);
    TEST_ASSERT_EQUAL_STRING("999.9", buf);
}

static void format_uptime_ranges(void)
{
    char buf[16];
    ui_format_uptime(0, buf, sizeof buf);
    TEST_ASSERT_EQUAL_STRING("0s", buf);
    ui_format_uptime(59, buf, sizeof buf);
    TEST_ASSERT_EQUAL_STRING("59s", buf);
    ui_format_uptime(60, buf, sizeof buf);
    TEST_ASSERT_EQUAL_STRING("1m", buf);
    ui_format_uptime(3599, buf, sizeof buf);
    TEST_ASSERT_EQUAL_STRING("59m", buf);
    ui_format_uptime(3661, buf, sizeof buf);
    TEST_ASSERT_EQUAL_STRING("1h01m", buf);
    ui_format_uptime(86400, buf, sizeof buf);
    TEST_ASSERT_EQUAL_STRING("1d00h", buf);
    ui_format_uptime(86400 * 3 + 3600 * 5, buf, sizeof buf);
    TEST_ASSERT_EQUAL_STRING("3d05h", buf);
}

static void format_rtt_and_usb_addr(void)
{
    char buf[32];
    ui_format_rtt(0, buf, sizeof buf);
    TEST_ASSERT_EQUAL_STRING("RTT --", buf);
    ui_format_rtt(494, buf, sizeof buf);
    TEST_ASSERT_EQUAL_STRING("494 ms", buf);
    ui_format_rtt(-1, buf, sizeof buf);
    TEST_ASSERT_EQUAL_STRING("Timeout", buf);
    ui_format_rtt(-2, buf, sizeof buf);
    TEST_ASSERT_EQUAL_STRING("Failed", buf);

    ui_format_usb_addr("192.168.88.1", 1080, buf, sizeof buf);
    TEST_ASSERT_EQUAL_STRING("192.168.88.1:1080", buf);
    ui_format_usb_addr("192.168.88.1", 0, buf, sizeof buf);
    TEST_ASSERT_EQUAL_STRING("192.168.88.1", buf);
    ui_format_usb_addr("", 1080, buf, sizeof buf);
    TEST_ASSERT_EQUAL_STRING("--", buf);
    ui_format_usb_addr(NULL, 1080, buf, sizeof buf);
    TEST_ASSERT_EQUAL_STRING("--", buf);
}

static void format_wifi_status_all_combinations(void)
{
    char buf[24];
    ui_format_wifi_status(true, true, buf, sizeof buf);
    TEST_ASSERT_EQUAL_STRING("AP ON | STA UP", buf);
    ui_format_wifi_status(true, false, buf, sizeof buf);
    TEST_ASSERT_EQUAL_STRING("AP ON | STA OFF", buf);
    ui_format_wifi_status(false, true, buf, sizeof buf);
    TEST_ASSERT_EQUAL_STRING("AP OFF | STA UP", buf);
    ui_format_wifi_status(false, false, buf, sizeof buf);
    TEST_ASSERT_EQUAL_STRING("AP OFF | STA OFF", buf);

    char tiny[8];
    ui_format_wifi_status(true, true, tiny, sizeof tiny);
    TEST_ASSERT_EQUAL_STRING("AP ON |", tiny);

    ui_format_wifi_status(true, true, NULL, 16);
    ui_format_wifi_status(true, true, buf, 0);
}

static void format_node_name_strips_emoji(void)
{
    char out[96];
    ui_format_node_name("🇭🇰 港 D04/D10 Tomorin Network©️ 高松灯中国优化®", out, sizeof out);
    TEST_ASSERT_NULL(strstr(out, "🇭🇰"));
    TEST_ASSERT_NOT_NULL(strstr(out, "港 D04"));
    TEST_ASSERT_NULL(strstr(out, "\xEF\xB8\x8F"));
    TEST_ASSERT_NOT_NULL(strstr(out, "©"));
    TEST_ASSERT_NOT_NULL(strstr(out, "®"));

    const char *raw_hk = "🇭🇰 香港 D04 Tomorin Network©️ 高松灯中国优化®";
    ui_format_node_name(raw_hk, out, sizeof out);
    TEST_ASSERT_EQUAL_STRING("香港 D04 Tomorin Network© 高松灯中国优化®", out);
    TEST_ASSERT_EQUAL(UI_FLAG_HK, ui_node_flag(raw_hk));

    ui_format_node_name("🏴‍☠️ Pirate", out, sizeof out);
    TEST_ASSERT_EQUAL_STRING("Pirate", out);

    const char *raw_pirate = "🏴‍☠️ 1 官网 tcp.bet";
    ui_format_node_name(raw_pirate, out, sizeof out);
    TEST_ASSERT_EQUAL_STRING("1 官网 tcp.bet", out);
    TEST_ASSERT_EQUAL(UI_FLAG_NONE, ui_node_flag(raw_pirate));

    ui_format_node_name("🚀  Fast   Node  ", out, sizeof out);
    TEST_ASSERT_EQUAL_STRING("Fast Node", out);

    ui_format_node_name("🇭🇰", out, sizeof out);
    TEST_ASSERT_EQUAL_STRING("", out);
    ui_format_node_name("", out, sizeof out);
    TEST_ASSERT_EQUAL_STRING("", out);
    ui_format_node_name(NULL, out, sizeof out);
    TEST_ASSERT_EQUAL_STRING("", out);

    char small[5];
    ui_format_node_name("🇭🇰 香港", small, sizeof small);
    TEST_ASSERT_EQUAL_STRING("香", small);
}

static void flag_matches_all_twelve_countries(void)
{
    TEST_ASSERT_EQUAL(UI_FLAG_SG, ui_node_flag("新加坡 A01 电信优化"));
    TEST_ASSERT_EQUAL(UI_FLAG_JP, ui_node_flag("日本 D01 电信优化路由"));
    TEST_ASSERT_EQUAL(UI_FLAG_JP, ui_node_flag("IPv6 日本 D01 移动宽带优化"));
    TEST_ASSERT_EQUAL(UI_FLAG_IN, ui_node_flag("印度 A01 IEPL专线"));
    TEST_ASSERT_EQUAL(UI_FLAG_CA, ui_node_flag("加拿大"));
    TEST_ASSERT_EQUAL(UI_FLAG_CA, ui_node_flag("加拿大 D01"));
    TEST_ASSERT_EQUAL(UI_FLAG_HK, ui_node_flag("香港 D04 Tomorin Network©️ 高松灯中国优化®"));
    TEST_ASSERT_EQUAL(UI_FLAG_TW, ui_node_flag("台湾 D01 高带宽优化"));
    TEST_ASSERT_EQUAL(UI_FLAG_US, ui_node_flag("美国 D01 IPv6双栈 Gemini"));
    TEST_ASSERT_EQUAL(UI_FLAG_US, ui_node_flag("美国东部"));
    TEST_ASSERT_EQUAL(UI_FLAG_US, ui_node_flag("VIP6专属 美国01"));
    TEST_ASSERT_EQUAL(UI_FLAG_KR, ui_node_flag("韩国 A01 移动+联通 BGP低延迟优化"));
    TEST_ASSERT_EQUAL(UI_FLAG_DE, ui_node_flag("德国 D01"));
    TEST_ASSERT_EQUAL(UI_FLAG_FR, ui_node_flag("法国 D01"));
    TEST_ASSERT_EQUAL(UI_FLAG_AU, ui_node_flag("澳大利亚 A01 IEPL专线"));
    TEST_ASSERT_EQUAL(UI_FLAG_GB, ui_node_flag("英国 D01"));

    // Leading 1-char prefixes
    TEST_ASSERT_EQUAL(UI_FLAG_HK, ui_node_flag("港 A01"));
    TEST_ASSERT_EQUAL(UI_FLAG_TW, ui_node_flag("台01"));
    TEST_ASSERT_EQUAL(UI_FLAG_US, ui_node_flag("美-01"));
    TEST_ASSERT_EQUAL(UI_FLAG_KR, ui_node_flag("韩_01"));
    TEST_ASSERT_EQUAL(UI_FLAG_JP, ui_node_flag("[日] 01"));
    TEST_ASSERT_EQUAL(UI_FLAG_SG, ui_node_flag("【新】02"));

    // Unicode regional-indicator emoji flags
    TEST_ASSERT_EQUAL(UI_FLAG_SG, ui_node_flag("🇸🇬 SG-01"));
    TEST_ASSERT_EQUAL(UI_FLAG_JP, ui_node_flag("🇯🇵 Tokyo"));
    TEST_ASSERT_EQUAL(UI_FLAG_US, ui_node_flag("🇺🇸 US East"));

    // English names and standalone uppercase ISO codes
    TEST_ASSERT_EQUAL(UI_FLAG_SG, ui_node_flag("SG01"));
    TEST_ASSERT_EQUAL(UI_FLAG_HK, ui_node_flag("HK-01"));
    TEST_ASSERT_EQUAL(UI_FLAG_US, ui_node_flag("[US] Node"));
    TEST_ASSERT_EQUAL(UI_FLAG_GB, ui_node_flag("UK 02"));
    TEST_ASSERT_EQUAL(UI_FLAG_JP, ui_node_flag("Japan Tokyo"));

    TEST_ASSERT_EQUAL_STRING("", ui_flag_code(UI_FLAG_NONE));
    TEST_ASSERT_EQUAL_STRING("SG", ui_flag_code(UI_FLAG_SG));
    TEST_ASSERT_EQUAL_STRING("JP", ui_flag_code(UI_FLAG_JP));
    TEST_ASSERT_EQUAL_STRING("IN", ui_flag_code(UI_FLAG_IN));
    TEST_ASSERT_EQUAL_STRING("CA", ui_flag_code(UI_FLAG_CA));
    TEST_ASSERT_EQUAL_STRING("HK", ui_flag_code(UI_FLAG_HK));
    TEST_ASSERT_EQUAL_STRING("TW", ui_flag_code(UI_FLAG_TW));
    TEST_ASSERT_EQUAL_STRING("US", ui_flag_code(UI_FLAG_US));
    TEST_ASSERT_EQUAL_STRING("KR", ui_flag_code(UI_FLAG_KR));
    TEST_ASSERT_EQUAL_STRING("DE", ui_flag_code(UI_FLAG_DE));
    TEST_ASSERT_EQUAL_STRING("FR", ui_flag_code(UI_FLAG_FR));
    TEST_ASSERT_EQUAL_STRING("AU", ui_flag_code(UI_FLAG_AU));
    TEST_ASSERT_EQUAL_STRING("GB", ui_flag_code(UI_FLAG_GB));
    TEST_ASSERT_EQUAL_STRING("", ui_flag_code(UI_FLAG_COUNT));
}

static void flag_rejects_unmatched_and_false_positives(void)
{
    TEST_ASSERT_EQUAL(UI_FLAG_NONE, ui_node_flag(NULL));
    TEST_ASSERT_EQUAL(UI_FLAG_NONE, ui_node_flag(""));
    TEST_ASSERT_EQUAL(UI_FLAG_NONE, ui_node_flag("1 官网 tcp.bet"));
    TEST_ASSERT_EQUAL(UI_FLAG_NONE, ui_node_flag("国泰航空机上Wifi免认证"));
    TEST_ASSERT_EQUAL(UI_FLAG_NONE, ui_node_flag("VIP6专属 无端口限制 A01 联通优化"));
    TEST_ASSERT_EQUAL(UI_FLAG_NONE, ui_node_flag("USB, A"));
    TEST_ASSERT_EQUAL(UI_FLAG_NONE, ui_node_flag("vless0"));
    TEST_ASSERT_EQUAL(UI_FLAG_NONE, ui_node_flag("anytls0"));
    TEST_ASSERT_EQUAL(UI_FLAG_NONE, ui_node_flag("剩余流量 500GB"));
    TEST_ASSERT_EQUAL(UI_FLAG_NONE, ui_node_flag("新节点 01"));
    TEST_ASSERT_EQUAL(UI_FLAG_NONE, ui_node_flag("平台 A01"));
    TEST_ASSERT_EQUAL(UI_FLAG_NONE, ui_node_flag("Tomorin Network"));
}

static void flag_covers_cnix_full_fixture(void)
{
    FILE *f = fopen("test/fixtures/sub_cnix_full.yaml", "rb");
    if (!f) { printf("  skip: fixture absent (public clone)\n"); return; }

    int counts[UI_FLAG_COUNT] = {0};
    int total = 0;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        if (strncmp(line, "proxy-groups:", 13) == 0) break;
        if (strncmp(line, "- name:", 7) != 0) continue;
        const char *name = line + 7;
        while (*name == ' ' || *name == '\t') ++name;
        size_t len = strlen(name);
        while (len > 0 && (name[len - 1] == '\n' || name[len - 1] == '\r' ||
                           name[len - 1] == ' ' || name[len - 1] == '\t')) {
            --len;
        }
        char buf[256];
        TEST_ASSERT_TRUE(len < sizeof buf);
        memcpy(buf, name, len);
        buf[len] = '\0';
        ui_flag_t flag = ui_node_flag(buf);
        TEST_ASSERT_TRUE(flag >= UI_FLAG_NONE && flag < UI_FLAG_COUNT);
        counts[flag]++;
        total++;
    }
    fclose(f);

    TEST_ASSERT_EQUAL(161, total);
    TEST_ASSERT_EQUAL(11, counts[UI_FLAG_NONE]);
    TEST_ASSERT_EQUAL(13, counts[UI_FLAG_SG]);
    TEST_ASSERT_EQUAL(21, counts[UI_FLAG_JP]);
    TEST_ASSERT_EQUAL(5, counts[UI_FLAG_IN]);
    TEST_ASSERT_EQUAL(11, counts[UI_FLAG_CA]);
    TEST_ASSERT_EQUAL(10, counts[UI_FLAG_HK]);
    TEST_ASSERT_EQUAL(21, counts[UI_FLAG_TW]);
    TEST_ASSERT_EQUAL(27, counts[UI_FLAG_US]);
    TEST_ASSERT_EQUAL(6, counts[UI_FLAG_KR]);
    TEST_ASSERT_EQUAL(10, counts[UI_FLAG_DE]);
    TEST_ASSERT_EQUAL(10, counts[UI_FLAG_FR]);
    TEST_ASSERT_EQUAL(6, counts[UI_FLAG_AU]);
    TEST_ASSERT_EQUAL(10, counts[UI_FLAG_GB]);
}

static uint32_t utf8_next(const char **p)
{
    const unsigned char *s = (const unsigned char *)*p;
    uint32_t cp = 0;
    if (s[0] < 0x80) {
        cp = s[0];
        *p += 1;
    } else if ((s[0] & 0xE0) == 0xC0 && (s[1] & 0xC0) == 0x80) {
        cp = ((uint32_t)(s[0] & 0x1F) << 6) | (s[1] & 0x3F);
        *p += 2;
    } else if ((s[0] & 0xF0) == 0xE0 && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80) {
        cp = ((uint32_t)(s[0] & 0x0F) << 12) | ((uint32_t)(s[1] & 0x3F) << 6) | (s[2] & 0x3F);
        *p += 3;
    } else if ((s[0] & 0xF8) == 0xF0 && (s[1] & 0xC0) == 0x80 &&
               (s[2] & 0xC0) == 0x80 && (s[3] & 0xC0) == 0x80) {
        cp = ((uint32_t)(s[0] & 0x07) << 18) | ((uint32_t)(s[1] & 0x3F) << 12) |
             ((uint32_t)(s[2] & 0x3F) << 6) | (s[3] & 0x3F);
        *p += 4;
    } else {
        TEST_FAIL_MESSAGE("Invalid UTF-8 byte sequence");
    }
    return cp;
}

static void assert_utf8_covered(const char *s, const char *ctx)
{
    const char *p = s;
    while (*p) {
        uint32_t cp = utf8_next(&p);
        if (cp >= 0x20 && cp <= 0xFFFF) {
            char msg[160];
            snprintf(msg, sizeof msg, "Missing glyph U+%04X in %s", (unsigned)cp, ctx);
            TEST_ASSERT_TRUE_MESSAGE(ui_font_has_codepoint(cp), msg);
        }
    }
}

static int assert_c_file_strings_covered(const char *path)
{
    FILE *f = fopen(path, "rb");
    TEST_ASSERT_NOT_NULL(f);
    int non_ascii_literals = 0;
    char line[1024];
    while (fgets(line, sizeof line, f)) {
        const char *p = line;
        while (*p) {
            if (*p != '"') {
                ++p;
                continue;
            }
            ++p;
            char lit[512];
            size_t len = 0;
            bool has_non_ascii = false;
            while (*p && *p != '"' && *p != '\n' && *p != '\r') {
                if (*p == '\\' && p[1]) {
                    p += 2;
                    continue;
                }
                if ((unsigned char)*p >= 0x80) has_non_ascii = true;
                if (len + 1 < sizeof lit) lit[len++] = *p;
                ++p;
            }
            if (*p == '"') ++p;
            lit[len] = '\0';
            if (has_non_ascii) {
                assert_utf8_covered(lit, path);
                non_ascii_literals++;
            }
        }
    }
    fclose(f);
    return non_ascii_literals;
}

static void font_covers_all_displayed_strings(void)
{
    FILE *f = fopen("test/fixtures/sub_cnix_full.yaml", "rb");
    if (!f) { printf("  skip: fixture absent (public clone)\n"); return; }
    int proxy_count = 0, group_count = 0;
    bool in_groups = false;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        if (strncmp(line, "rules:", 6) == 0) break;
        if (strncmp(line, "proxy-groups:", 13) == 0) {
            in_groups = true;
            continue;
        }
        if (strncmp(line, "- name:", 7) != 0) continue;
        const char *name = line + 7;
        while (*name == ' ' || *name == '\t') ++name;
        size_t len = strlen(name);
        while (len > 0 && (name[len - 1] == '\n' || name[len - 1] == '\r' ||
                           name[len - 1] == ' ' || name[len - 1] == '\t')) {
            --len;
        }
        char buf[256];
        TEST_ASSERT_TRUE(len < sizeof buf);
        memcpy(buf, name, len);
        buf[len] = '\0';
        assert_utf8_covered(buf, in_groups ? "proxy-group" : "proxy-node");
        if (in_groups) group_count++;
        else proxy_count++;
    }
    fclose(f);
    TEST_ASSERT_EQUAL(161, proxy_count);
    TEST_ASSERT_EQUAL(11, group_count);

    TEST_ASSERT_TRUE(assert_c_file_strings_covered("components/config_web/config_web.c") >= 35);
    TEST_ASSERT_TRUE(assert_c_file_strings_covered("components/ui/ui_flag.c") >= 40);
    assert_c_file_strings_covered("components/ui/ui.c");
    assert_c_file_strings_covered("main/main.c");

    static const char *const ui_labels[] = {
        "ONLINE", "READY", "OFFLINE", "DN Mbps", "UP Mbps",
        "NODE", "AnyTLS", "VLESS", "SS", "EGRESS", "HOST", "WI-FI",
        "PROXY", "ON",
        "USB VPN GW", "UP", "DOWN", "STA UP", "AP ON", "OFF",
        "AP OFF", "STA OFF", "AP ON | STA OFF", "KEY",
        "Disconnected", "Open setup", "Select a node",
        "Timeout", "Failed", "RTT --",
        "Proxy connection failed",
        "新加坡", "日本", "印度", "加拿大", "香港", "台湾",
        "美国", "韩国", "德国", "法国", "澳大利亚", "英国",
    };
    for (size_t i = 0; i < sizeof ui_labels / sizeof *ui_labels; ++i) {
        assert_utf8_covered(ui_labels[i], "ui_labels");
    }
}

static void substore_names_and_flags_covered(void)
{
    FILE *f = fopen("test/fixtures/sub_substore.yaml", "rb");
    if (!f) { printf("  skip: fixture absent (public clone)\n"); return; }
    int counts[UI_FLAG_COUNT] = {0};
    int total = 0;
    bool in_proxies = false;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        if (strncmp(line, "proxies:", 8) == 0) {
            in_proxies = true;
            continue;
        }
        if (in_proxies && line[0] != ' ' && line[0] != '\t' && line[0] != '#' &&
            line[0] != '\r' && line[0] != '\n') {
            break;
        }
        if (!in_proxies) continue;
        const char *p = line;
        while (*p == ' ' || *p == '\t') ++p;
        if (strncmp(p, "- name:", 7) != 0) continue;
        const char *name = p + 7;
        while (*name == ' ' || *name == '\t') ++name;
        size_t len = strlen(name);
        while (len > 0 && (name[len - 1] == '\n' || name[len - 1] == '\r' ||
                           name[len - 1] == ' ' || name[len - 1] == '\t')) {
            --len;
        }
        char raw[256], stripped[96];
        TEST_ASSERT_TRUE(len < sizeof raw);
        memcpy(raw, name, len);
        raw[len] = '\0';

        ui_flag_t flag = ui_node_flag(raw);
        TEST_ASSERT_TRUE(flag >= UI_FLAG_NONE && flag < UI_FLAG_COUNT);
        counts[flag]++;

        ui_format_node_name(raw, stripped, sizeof stripped);
        TEST_ASSERT_TRUE(stripped[0] != '\0');
        const char *q = stripped;
        while (*q) {
            uint32_t cp = utf8_next(&q);
            TEST_ASSERT_TRUE(cp >= 0x20 && cp <= 0xFFFF);
            TEST_ASSERT_TRUE(ui_font_has_codepoint(cp));
        }
        total++;
    }
    fclose(f);
    TEST_ASSERT_EQUAL(161, total);
    TEST_ASSERT_EQUAL(11, counts[UI_FLAG_NONE]);
}

static void font_glyph_count_and_boundaries(void)
{
    TEST_ASSERT_TRUE(ui_font_glyph_count() >= 300);
    TEST_ASSERT_TRUE(ui_font_has_codepoint(' '));
    TEST_ASSERT_TRUE(ui_font_has_codepoint('~'));
    TEST_ASSERT_TRUE(ui_font_has_codepoint(0xFE0F));
    TEST_ASSERT_FALSE(ui_font_has_codepoint(0x1F));
    TEST_ASSERT_FALSE(ui_font_has_codepoint(0x7F));
    TEST_ASSERT_FALSE(ui_font_has_codepoint(0x9FA5));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(format_mbps_values);
    RUN_TEST(format_uptime_ranges);
    RUN_TEST(format_rtt_and_usb_addr);
    RUN_TEST(format_wifi_status_all_combinations);
    RUN_TEST(format_node_name_strips_emoji);
    RUN_TEST(flag_matches_all_twelve_countries);
    RUN_TEST(flag_rejects_unmatched_and_false_positives);
    RUN_TEST(flag_covers_cnix_full_fixture);
    RUN_TEST(font_covers_all_displayed_strings);
    RUN_TEST(substore_names_and_flags_covered);
    RUN_TEST(font_glyph_count_and_boundaries);
    return UNITY_END();
}
