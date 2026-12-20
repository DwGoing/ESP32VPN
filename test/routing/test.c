#include "unity.h"
#include "routing.h"
#include <arpa/inet.h>
#include <string.h>

static rule_list_t rules;
void setUp(void) { memset(&rules, 0, sizeof rules); }
void tearDown(void) {}

static void first_matching_rule(void)
{
    TEST_ASSERT_EQUAL(ESP_OK, routing_parse(
        " # exceptions\r\n DOMAIN, A.Example.Net, PROXY\r\n"
        "DOMAIN-SUFFIX,example.net,DIRECT\nDOMAIN-KEYWORD,Media,DIRECT\nMATCH,PROXY", &rules));
    TEST_ASSERT_EQUAL(3, rules.count);
    TEST_ASSERT_EQUAL(ROUTE_PROXY, routing_eval(&rules, "a.example.net.", 443, NULL, NULL));
    TEST_ASSERT_EQUAL(ROUTE_DIRECT, routing_eval(&rules, "B.a.Example.NET", 443, NULL, NULL));
    TEST_ASSERT_EQUAL(ROUTE_DIRECT, routing_eval(&rules, "example.net", 443, NULL, NULL));
    TEST_ASSERT_EQUAL(ROUTE_PROXY, routing_eval(&rules, "notexample.net", 443, NULL, NULL));
    TEST_ASSERT_EQUAL(ROUTE_DIRECT, routing_eval(&rules, "testMEDIA.org", 443, NULL, NULL));
    TEST_ASSERT_EQUAL(ROUTE_PROXY, routing_eval(&rules, "unrelated.net", 443, NULL, NULL));
}

static void fallback(void)
{
    TEST_ASSERT_EQUAL(ESP_OK, routing_parse("DOMAIN,example.com,PROXY\nMATCH,DIRECT", &rules));
    TEST_ASSERT_EQUAL(ROUTE_DIRECT, routing_eval(&rules, "x.example.com", 443, NULL, NULL));
    TEST_ASSERT_EQUAL(ESP_OK, routing_parse("MATCH,DIRECT", &rules));
    TEST_ASSERT_EQUAL(ROUTE_DIRECT, routing_eval(&rules, "x.example.com", 443, NULL, NULL));
    TEST_ASSERT_EQUAL(ESP_OK, routing_parse("MATCH,PROXY", &rules));
    TEST_ASSERT_EQUAL(ROUTE_PROXY, routing_eval(&rules, "x.example.com", 443, NULL, NULL));
    TEST_ASSERT_EQUAL(ESP_OK, routing_parse("", &rules));
    TEST_ASSERT_EQUAL(ROUTE_DIRECT, routing_eval(&rules, "localhost", 80, NULL, NULL));
    TEST_ASSERT_EQUAL(ROUTE_DIRECT, routing_eval(NULL, "localhost", 80, NULL, NULL));
}

static void malformed_rules(void)
{
    const char *bad[] = {
        "DOMAIN,,DIRECT", "HOST,b,DIRECT", "DOMAIN,a,INVALID",
        "MATCH,DIRECT,PROXY", "MATCH,PROXY\nDOMAIN,a,DIRECT",
        "DOMAIN,a,PROXY,extra", "DOMAIN_SUFFIX,b,PROXY\nDOMAIN,b",
        "IP-CIDR,999.0.0.1/24,DIRECT", "IP-CIDR,1.2.3.4/33,DIRECT", "IP-CIDR,1.2.3.4,DIRECT",
        "IP-CIDR6,zzzz/64,DIRECT", "IP-CIDR6,::1/129,DIRECT",
        "DST-PORT,0,DIRECT", "DST-PORT,70000,DIRECT", "DST-PORT,abc,DIRECT",
        "DST-PORT,443-80,DIRECT", "DOMAIN,a,DIRECT,no-resolve,extra",
        "GEOIP,,DIRECT", "GEOIP,US,PROXY",
    };
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++)
        TEST_ASSERT_NOT_EQUAL(ESP_OK, routing_parse(bad[i], &rules));
}

static void capacity(void)
{
    char text[8192] = "";
    for (int i = 0; i < ROUTING_MAX_RULES; ++i) strcat(text, "DOMAIN,a,PROXY\n");
    TEST_ASSERT_EQUAL(ESP_OK, routing_parse(text, &rules));
    TEST_ASSERT_EQUAL(ROUTING_MAX_RULES, rules.count);
    strcat(text, "DOMAIN,b,PROXY\n");
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_SIZE, routing_parse(text, &rules));
}

static void parse_ip_cidr(void)
{
    TEST_ASSERT_EQUAL(ESP_OK, routing_parse("IP-CIDR,192.168.0.0/16,DIRECT\nMATCH,PROXY", &rules));
    TEST_ASSERT_EQUAL(1, rules.count);
    TEST_ASSERT_EQUAL_STRING("IP-CIDR", rules.rules[0].type);
    TEST_ASSERT_EQUAL_STRING("192.168.0.0/16", rules.rules[0].value);
    TEST_ASSERT_EQUAL_STRING("DIRECT", rules.rules[0].action);
    TEST_ASSERT_EQUAL_STRING("PROXY", rules.final_action);
}

static void parse_ipv6_and_dst_port(void)
{
    TEST_ASSERT_EQUAL(ESP_OK, routing_parse("IP-CIDR6,2001:db8::/32,PROXY\nDST-PORT,53,DIRECT", &rules));
    TEST_ASSERT_EQUAL(2, rules.count);
    TEST_ASSERT_EQUAL_STRING("IP-CIDR6", rules.rules[0].type);
    TEST_ASSERT_EQUAL_STRING("2001:db8::/32", rules.rules[0].value);
    TEST_ASSERT_EQUAL_STRING("DST-PORT", rules.rules[1].type);
    TEST_ASSERT_EQUAL_STRING("53", rules.rules[1].value);
}

static void parse_lenient(void)
{
    TEST_ASSERT_EQUAL(ESP_OK, routing_parse("- \"Domain-Keyword\", bilibili, proxy  # 注释\nMATCH,PROXY", &rules));
    TEST_ASSERT_EQUAL(1, rules.count);
    TEST_ASSERT_EQUAL_STRING("DOMAIN_KEYWORD", rules.rules[0].type);
    TEST_ASSERT_EQUAL_STRING("bilibili", rules.rules[0].value);
    TEST_ASSERT_EQUAL_STRING("PROXY", rules.rules[0].action);
    TEST_ASSERT_EQUAL_STRING("PROXY", rules.final_action);

    TEST_ASSERT_EQUAL(ESP_OK, routing_parse(
        "- \"IP-CIDR,10.0.0.0/8,direct,no-resolve\" # whole-line quoted\n"
        "- 'IP-CIDR6,::1/128,Direct,NO-RESOLVE'\n"
        "DOMAIN,\"\\U0001F680.example.com\",Proxy\n"
        "DST-PORT,\"80, 443\",direct\n", &rules));
    TEST_ASSERT_EQUAL(4, rules.count);
    TEST_ASSERT_EQUAL_STRING("IP-CIDR", rules.rules[0].type);
    TEST_ASSERT_EQUAL_STRING("10.0.0.0/8", rules.rules[0].value);
    TEST_ASSERT_EQUAL_STRING("DIRECT", rules.rules[0].action);
    TEST_ASSERT_EQUAL_STRING("IP-CIDR6", rules.rules[1].type);
    TEST_ASSERT_EQUAL_STRING("::1/128", rules.rules[1].value);
    TEST_ASSERT_EQUAL_STRING("DIRECT", rules.rules[1].action);
    TEST_ASSERT_EQUAL_STRING("DOMAIN", rules.rules[2].type);
    TEST_ASSERT_EQUAL_STRING("🚀.example.com", rules.rules[2].value);
    TEST_ASSERT_EQUAL_STRING("PROXY", rules.rules[2].action);
    TEST_ASSERT_EQUAL_STRING("DST-PORT", rules.rules[3].type);
    TEST_ASSERT_EQUAL_STRING("80,443", rules.rules[3].value);
    TEST_ASSERT_EQUAL_STRING("DIRECT", rules.rules[3].action);
    TEST_ASSERT_EQUAL_STRING("DIRECT", rules.final_action);
}

static void eval_empty_is_direct(void)
{
    TEST_ASSERT_EQUAL(ESP_OK, routing_parse("", &rules));
    TEST_ASSERT_EQUAL(ROUTE_DIRECT, routing_eval(&rules, "x.com", 443, NULL, NULL));
    rule_list_t zero = {0};
    TEST_ASSERT_EQUAL(ROUTE_DIRECT, routing_eval(&zero, "x.com", 443, NULL, NULL));
    TEST_ASSERT_EQUAL(ROUTE_DIRECT, routing_eval(NULL, "x.com", 443, NULL, NULL));
}

static void eval_ip_cidr_v4_v6(void)
{
    TEST_ASSERT_EQUAL(ESP_OK, routing_parse(
        "IP-CIDR,192.168.0.0/16,DIRECT,no-resolve\n"
        "IP-CIDR,172.16.0.0/12,DIRECT\n"
        "IP-CIDR6,2001:db8::/32,PROXY\n"
        "IP-CIDR6,::1/128,DIRECT\n"
        "MATCH,PROXY", &rules));
    TEST_ASSERT_EQUAL(ROUTE_DIRECT, routing_eval(&rules, "192.168.1.5", 80, NULL, NULL));
    TEST_ASSERT_EQUAL(ROUTE_DIRECT, routing_eval(&rules, "172.31.255.1", 443, NULL, NULL));
    TEST_ASSERT_EQUAL(ROUTE_PROXY, routing_eval(&rules, "8.8.8.8", 80, NULL, NULL));
    TEST_ASSERT_EQUAL(ROUTE_PROXY, routing_eval(&rules, "example.com", 443, NULL, NULL));
    TEST_ASSERT_EQUAL(ROUTE_PROXY, routing_eval(&rules, "2001:db8::1", 443, NULL, NULL));
    TEST_ASSERT_EQUAL(ROUTE_DIRECT, routing_eval(&rules, "::1", 443, NULL, NULL));
    TEST_ASSERT_EQUAL(ROUTE_DIRECT, routing_eval(&rules, "[::1]", 443, NULL, NULL));

    TEST_ASSERT_EQUAL(ESP_OK, routing_parse("IP-CIDR,1.2.3.4/32,PROXY\nMATCH,DIRECT", &rules));
    TEST_ASSERT_EQUAL(ROUTE_PROXY, routing_eval(&rules, "1.2.3.4", 80, NULL, NULL));
    TEST_ASSERT_EQUAL(ROUTE_DIRECT, routing_eval(&rules, "1.2.3.5", 80, NULL, NULL));
    TEST_ASSERT_EQUAL(ROUTE_DIRECT, routing_eval(&rules, "not-an-ip.example", 80, NULL, NULL));
}

static void eval_dst_port(void)
{
    TEST_ASSERT_EQUAL(ESP_OK, routing_parse("DST-PORT,\"80, 443\",DIRECT\nMATCH,PROXY", &rules));
    TEST_ASSERT_EQUAL(ROUTE_DIRECT, routing_eval(&rules, "a.com", 443, NULL, NULL));
    TEST_ASSERT_EQUAL(ROUTE_DIRECT, routing_eval(&rules, "a.com", 80, NULL, NULL));
    TEST_ASSERT_EQUAL(ROUTE_PROXY, routing_eval(&rules, "a.com", 8443, NULL, NULL));
    TEST_ASSERT_EQUAL(ROUTE_PROXY, routing_eval(&rules, "a.com", 0, NULL, NULL));
}

static void eval_first_match_wins(void)
{
    TEST_ASSERT_EQUAL(ESP_OK, routing_parse(
        "DST-PORT,443,DIRECT\n"
        "DOMAIN-SUFFIX,a.com,PROXY\n"
        "MATCH,PROXY", &rules));
    TEST_ASSERT_EQUAL(ROUTE_DIRECT, routing_eval(&rules, "www.a.com", 443, NULL, NULL));
    TEST_ASSERT_EQUAL(ROUTE_PROXY, routing_eval(&rules, "www.a.com", 80, NULL, NULL));
}

static void parse_geoip(void)
{
    TEST_ASSERT_EQUAL(ESP_OK, routing_parse("GEOIP,CN,DIRECT\nMATCH,PROXY", &rules));
    TEST_ASSERT_EQUAL(1, rules.count);
    TEST_ASSERT_EQUAL_STRING("GEOIP", rules.rules[0].type);
    TEST_ASSERT_EQUAL_STRING("CN", rules.rules[0].value);
    TEST_ASSERT_EQUAL_STRING("DIRECT", rules.rules[0].action);
    TEST_ASSERT_EQUAL_STRING("PROXY", rules.final_action);

    TEST_ASSERT_EQUAL(ESP_OK, routing_parse("- \"geoip, cn, proxy, no-resolve\" # comment\n", &rules));
    TEST_ASSERT_EQUAL(1, rules.count);
    TEST_ASSERT_EQUAL_STRING("GEOIP", rules.rules[0].type);
    TEST_ASSERT_EQUAL_STRING("CN", rules.rules[0].value);
    TEST_ASSERT_EQUAL_STRING("PROXY", rules.rules[0].action);
}

static void eval_geoip_in_direct(void)
{
    const char *txt = "192.168.0.0/16\n";
    geoip_db_t db = {0};
    TEST_ASSERT_EQUAL(ESP_OK, geoip_parse_text(txt, strlen(txt), &db));
    TEST_ASSERT_EQUAL(ESP_OK, routing_parse("GEOIP,CN,DIRECT\nMATCH,PROXY", &rules));

    geoip_ip_t ip = {.len = 4};
    TEST_ASSERT_EQUAL(1, inet_pton(AF_INET, "192.168.1.5", ip.bytes));
    TEST_ASSERT_EQUAL(ROUTE_DIRECT, routing_eval(&rules, "h", 80, &db, &ip));
    /* Literal IPv4 with ip == NULL also matches via literal fallback */
    TEST_ASSERT_EQUAL(ROUTE_DIRECT, routing_eval(&rules, "192.168.1.5", 80, &db, NULL));
    geoip_free(&db);
}

static void eval_geoip_out_fallthrough(void)
{
    const char *txt = "192.168.0.0/16\n";
    geoip_db_t db = {0};
    TEST_ASSERT_EQUAL(ESP_OK, geoip_parse_text(txt, strlen(txt), &db));
    TEST_ASSERT_EQUAL(ESP_OK, routing_parse("DOMAIN,a.cn,PROXY\nGEOIP,CN,DIRECT\nMATCH,PROXY", &rules));

    geoip_ip_t ip_in = {.len = 4};
    geoip_ip_t ip_out = {.len = 4};
    TEST_ASSERT_EQUAL(1, inet_pton(AF_INET, "192.168.1.5", ip_in.bytes));
    TEST_ASSERT_EQUAL(1, inet_pton(AF_INET, "8.8.8.8", ip_out.bytes));

    /* First match wins: DOMAIN before GEOIP */
    TEST_ASSERT_EQUAL(ROUTE_PROXY, routing_eval(&rules, "a.cn", 443, &db, &ip_in));
    /* Non-matching domain, IP in CN -> DIRECT */
    TEST_ASSERT_EQUAL(ROUTE_DIRECT, routing_eval(&rules, "b.cn", 443, &db, &ip_in));
    /* Non-matching domain, IP outside CN -> fallthrough to MATCH,PROXY */
    TEST_ASSERT_EQUAL(ROUTE_PROXY, routing_eval(&rules, "b.cn", 443, &db, &ip_out));
    geoip_free(&db);
}

static void eval_geoip_v6_literal(void)
{
    const char *txt = "2001:db8::/32\n";
    geoip_db_t db = {0};
    TEST_ASSERT_EQUAL(ESP_OK, geoip_parse_text(txt, strlen(txt), &db));
    TEST_ASSERT_EQUAL(ESP_OK, routing_parse("GEOIP,CN,DIRECT\nMATCH,PROXY", &rules));

    geoip_ip_t ip6 = {.len = 16};
    TEST_ASSERT_EQUAL(1, inet_pton(AF_INET6, "2001:db8::1", ip6.bytes));
    TEST_ASSERT_EQUAL(ROUTE_DIRECT, routing_eval(&rules, "2001:db8::1", 443, &db, &ip6));
    TEST_ASSERT_EQUAL(ROUTE_DIRECT, routing_eval(&rules, "[2001:db8::1]", 443, &db, NULL));
    TEST_ASSERT_EQUAL(ROUTE_PROXY, routing_eval(&rules, "2001:db9::1", 443, &db, NULL));
    geoip_free(&db);
}

static void has_geoip(void)
{
    TEST_ASSERT_FALSE(routing_has_geoip(NULL));
    TEST_ASSERT_EQUAL(ESP_OK, routing_parse("", &rules));
    TEST_ASSERT_FALSE(routing_has_geoip(&rules));
    TEST_ASSERT_EQUAL(ESP_OK, routing_parse("DOMAIN,a.com,PROXY\nMATCH,DIRECT", &rules));
    TEST_ASSERT_FALSE(routing_has_geoip(&rules));
    TEST_ASSERT_EQUAL(ESP_OK, routing_parse("DOMAIN,a.com,PROXY\nGEOIP,CN,DIRECT\nMATCH,PROXY", &rules));
    TEST_ASSERT_TRUE(routing_has_geoip(&rules));
}

static void no_geoip_safe_null(void)
{
    TEST_ASSERT_EQUAL(ESP_OK, routing_parse("DOMAIN,a.com,PROXY\nMATCH,DIRECT", &rules));
    TEST_ASSERT_EQUAL(ROUTE_PROXY, routing_eval(&rules, "a.com", 443, NULL, NULL));
    TEST_ASSERT_EQUAL(ROUTE_DIRECT, routing_eval(&rules, "b.com", 443, NULL, NULL));

    /* GEOIP rule with NULL db or NULL non-literal IP safely skips to fallback */
    TEST_ASSERT_EQUAL(ESP_OK, routing_parse("GEOIP,CN,DIRECT\nMATCH,PROXY", &rules));
    geoip_ip_t ip = {.len = 4};
    TEST_ASSERT_EQUAL(1, inet_pton(AF_INET, "192.168.1.5", ip.bytes));
    TEST_ASSERT_EQUAL(ROUTE_PROXY, routing_eval(&rules, "h", 80, NULL, &ip));

    const char *txt = "192.168.0.0/16\n";
    geoip_db_t db = {0};
    TEST_ASSERT_EQUAL(ESP_OK, geoip_parse_text(txt, strlen(txt), &db));
    TEST_ASSERT_EQUAL(ROUTE_PROXY, routing_eval(&rules, "unresolved.example", 80, &db, NULL));
    geoip_free(&db);
}

static void action_names(void)
{
    TEST_ASSERT_EQUAL(0, ROUTE_PROXY);
    TEST_ASSERT_EQUAL(1, ROUTE_DIRECT);
    TEST_ASSERT_EQUAL_STRING("PROXY", routing_action_name(ROUTE_PROXY));
    TEST_ASSERT_EQUAL_STRING("DIRECT", routing_action_name(ROUTE_DIRECT));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(first_matching_rule);
    RUN_TEST(fallback);
    RUN_TEST(malformed_rules);
    RUN_TEST(capacity);
    RUN_TEST(parse_ip_cidr);
    RUN_TEST(parse_ipv6_and_dst_port);
    RUN_TEST(parse_lenient);
    RUN_TEST(eval_empty_is_direct);
    RUN_TEST(eval_ip_cidr_v4_v6);
    RUN_TEST(eval_dst_port);
    RUN_TEST(eval_first_match_wins);
    RUN_TEST(parse_geoip);
    RUN_TEST(eval_geoip_in_direct);
    RUN_TEST(eval_geoip_out_fallthrough);
    RUN_TEST(eval_geoip_v6_literal);
    RUN_TEST(has_geoip);
    RUN_TEST(no_geoip_safe_null);
    RUN_TEST(action_names);
    return UNITY_END();
}
