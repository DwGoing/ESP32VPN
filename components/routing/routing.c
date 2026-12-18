#include "routing.h"
#include <arpa/inet.h>
#include <sys/socket.h>
#include <ctype.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static char *trim(char *s)
{
    while (isspace((unsigned char)*s)) s++;
    size_t n = strlen(s);
    while (n && isspace((unsigned char)s[n - 1])) s[--n] = 0;
    return s;
}

static void lowercase(char *s)
{
    for (; *s; s++) *s = (char)tolower((unsigned char)*s);
}

static void strip_comment(char *s)
{
    char quote = 0;
    for (char *p = s; *p; ++p) {
        if (quote) {
            if (*p == '\\' && quote == '"') {
                if (!*++p) return;
                continue;
            }
            if (*p == quote) quote = 0;
        } else if (*p == '"' || *p == '\'') {
            quote = *p;
        } else if (*p == '#' && (p == s || isspace((unsigned char)p[-1]))) {
            *p = 0;
            return;
        }
    }
}

static char *scalar(char *s)
{
    s = trim(s);
    if (*s != '"' && *s != '\'') return s;
    size_t n = strlen(s);
    if (n < 2 || s[n - 1] != *s) return NULL;
    s[n - 1] = 0;
    if (*s == '"') {
        char *dst = s + 1;
        for (char *p = dst; *p; ) {
            if (*p != '\\') { *dst++ = *p++; continue; }
            ++p;
            if (*p == '\\' || *p == '"') { *dst++ = *p++; continue; }
            int digits = *p == 'U' ? 8 : *p == 'u' ? 4 : 0;
            if (!digits) return NULL;
            ++p;
            uint32_t cp = 0;
            while (digits--) {
                int c = tolower((unsigned char)*p++);
                if (!isxdigit(c)) return NULL;
                cp = cp * 16 + (uint32_t)(isdigit(c) ? c - '0' : c - 'a' + 10);
            }
            if (!cp || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff)) return NULL;
            if (cp < 128) { *dst++ = (char)cp; continue; }
            int tail = cp < 2048 ? 1 : cp < 65536 ? 2 : 3;
            *dst++ = (char)((tail == 1 ? 0xc0 : tail == 2 ? 0xe0 : 0xf0) | (cp >> (6 * tail)));
            while (tail--) *dst++ = (char)(0x80 | ((cp >> (6 * tail)) & 63));
        }
        *dst = 0;
    }
    return trim(s + 1);
}

static bool whole_line_quoted(const char *s)
{
    if (*s != '"' && *s != '\'') return false;
    char q = *s;
    for (const char *p = s + 1; *p; ++p) {
        if (*p == '\\' && q == '"') {
            if (!*++p) return false;
            continue;
        }
        if (*p == q) return p[1] == 0;
    }
    return false;
}

static const char *canonical_type(char *raw)
{
    for (char *p = raw; *p; ++p) {
        *p = (char)toupper((unsigned char)*p);
        if (*p == '-') *p = '_';
    }
    if (!strcmp(raw, "MATCH")) return "MATCH";
    if (!strcmp(raw, "DOMAIN")) return "DOMAIN";
    if (!strcmp(raw, "DOMAIN_SUFFIX")) return "DOMAIN_SUFFIX";
    if (!strcmp(raw, "DOMAIN_KEYWORD")) return "DOMAIN_KEYWORD";
    if (!strcmp(raw, "IP_CIDR")) return "IP-CIDR";
    if (!strcmp(raw, "IP_CIDR6")) return "IP-CIDR6";
    if (!strcmp(raw, "DST_PORT")) return "DST-PORT";
    if (!strcmp(raw, "GEOIP")) return "GEOIP";
    return NULL;
}

static bool parse_cidr(const char *s, int family, uint8_t *addr_out, int *prefix_out)
{
    const char *slash = strchr(s, '/');
    if (!slash || slash == s || !slash[1]) return false;
    size_t ip_len = (size_t)(slash - s);
    if (ip_len >= INET6_ADDRSTRLEN) return false;
    char ip[INET6_ADDRSTRLEN];
    memcpy(ip, s, ip_len);
    ip[ip_len] = 0;
    if (inet_pton(family, ip, addr_out) != 1) return false;
    int max_bits = family == AF_INET ? 32 : 128;
    unsigned prefix = 0;
    for (const char *p = slash + 1; *p; ++p) {
        if (*p < '0' || *p > '9') return false;
        prefix = prefix * 10 + (unsigned)(*p - '0');
        if (prefix > (unsigned)max_bits) return false;
    }
    *prefix_out = (int)prefix;
    return true;
}

static bool parse_u16_range(const char *s, unsigned *lo_out, unsigned *hi_out)
{
    if (!*s) return false;
    const char *p = s;
    unsigned lo = 0;
    if (*p < '0' || *p > '9') return false;
    while (*p >= '0' && *p <= '9') {
        lo = lo * 10 + (unsigned)(*p++ - '0');
        if (lo > 65535) return false;
    }
    if (!lo) return false;
    if (*p == '-') {
        ++p;
        if (*p < '0' || *p > '9') return false;
        unsigned hi = 0;
        while (*p >= '0' && *p <= '9') {
            hi = hi * 10 + (unsigned)(*p++ - '0');
            if (hi > 65535) return false;
        }
        if (*p || hi < lo) return false;
        *lo_out = lo;
        *hi_out = hi;
        return true;
    }
    if (*p) return false;
    *lo_out = *hi_out = lo;
    return true;
}

static bool normalize_ports(const char *in, char *out, size_t cap)
{
    size_t used = 0;
    char buf[64];
    size_t len = strlen(in);
    if (!len || len >= sizeof buf) return false;
    memcpy(buf, in, len + 1);
    char *p = buf;
    for (;;) {
        char *comma = strchr(p, ',');
        if (comma) *comma = 0;
        char *tok = trim(p);
        unsigned lo = 0, hi = 0;
        if (!parse_u16_range(tok, &lo, &hi)) return false;
        size_t tlen = strlen(tok);
        if (used + (used ? 1 : 0) + tlen >= cap) return false;
        if (used) out[used++] = ',';
        memcpy(out + used, tok, tlen);
        used += tlen;
        if (!comma) break;
        p = comma + 1;
    }
    out[used] = 0;
    return used > 0;
}

static bool match_cidr(const uint8_t *addr, const uint8_t *net, int prefix)
{
    int full = prefix / 8;
    int rem = prefix % 8;
    if (full && memcmp(addr, net, (size_t)full) != 0) return false;
    if (rem) {
        uint8_t mask = (uint8_t)(0xffu << (8 - rem));
        if ((addr[full] & mask) != (net[full] & mask)) return false;
    }
    return true;
}

static bool match_ports(const char *spec, uint16_t port)
{
    if (!port) return false;
    const char *p = spec;
    while (*p) {
        unsigned lo = 0, hi = 0;
        while (*p >= '0' && *p <= '9') lo = lo * 10 + (unsigned)(*p++ - '0');
        if (*p == '-') {
            ++p;
            while (*p >= '0' && *p <= '9') hi = hi * 10 + (unsigned)(*p++ - '0');
        } else {
            hi = lo;
        }
        if (port >= lo && port <= hi) return true;
        if (*p == ',') ++p;
        else break;
    }
    return false;
}

esp_err_t routing_parse(const char *text, rule_list_t *out)
{
    if (!text || !out) return ESP_ERR_INVALID_ARG;
    memset(out, 0, sizeof *out);
    strcpy(out->final_action, "DIRECT");
    bool final = false;
    while (*text) {
        char line[512];
        size_t n = strcspn(text, "\n");
        if (n >= sizeof line) return ESP_ERR_INVALID_SIZE;
        memcpy(line, text, n);
        line[n] = 0;
        text += n;
        if (*text) text++;
        strip_comment(line);
        char *s = trim(line);
        if (!*s) continue;
        if (s[0] == '-' && (s[1] == ' ' || s[1] == '\t')) s = trim(s + 1);
        if (!*s) continue;
        if (whole_line_quoted(s)) {
            s = scalar(s);
            if (!s) return ESP_ERR_INVALID_ARG;
        }
        char *fields[4] = {0};
        int nfields = 0;
        char *cur = s;
        char quote = 0;
        for (char *p = s; ; ++p) {
            if (quote) {
                if (!*p) return ESP_ERR_INVALID_ARG;
                if (*p == '\\' && quote == '"') {
                    if (!*++p) return ESP_ERR_INVALID_ARG;
                    continue;
                }
                if (*p == quote) quote = 0;
            } else if (*p == '"' || *p == '\'') {
                quote = *p;
            } else if (*p == ',' || !*p) {
                bool end = !*p;
                *p = 0;
                if (nfields >= 4) return ESP_ERR_INVALID_ARG;
                char *f = scalar(cur);
                if (!f) return ESP_ERR_INVALID_ARG;
                fields[nfields++] = f;
                if (end) break;
                cur = p + 1;
            }
        }
        const char *type = canonical_type(fields[0]);
        if (!type || final) return ESP_ERR_INVALID_ARG;
        if (!strcmp(type, "MATCH")) {
            if (nfields != 2) return ESP_ERR_INVALID_ARG;
            const char *act = !strcasecmp(fields[1], "PROXY") ? "PROXY" :
                              !strcasecmp(fields[1], "DIRECT") ? "DIRECT" : NULL;
            if (!act) return ESP_ERR_INVALID_ARG;
            strcpy(out->final_action, act);
            final = true;
            continue;
        }
        if (nfields < 3 || nfields > 4) return ESP_ERR_INVALID_ARG;
        if (nfields == 4 && strcasecmp(fields[3], "no-resolve") != 0)
            return ESP_ERR_INVALID_ARG;
        const char *act = !strcasecmp(fields[2], "PROXY") ? "PROXY" :
                          !strcasecmp(fields[2], "DIRECT") ? "DIRECT" : NULL;
        if (!act) return ESP_ERR_INVALID_ARG;
        if (out->count >= ROUTING_MAX_RULES) return ESP_ERR_INVALID_SIZE;
        char *value = fields[1];
        rule_t *r = &out->rules[out->count];
        if (!strcmp(type, "IP-CIDR") || !strcmp(type, "IP-CIDR6")) {
            uint8_t net[16];
            int prefix = 0;
            int family = type[7] == '6' ? AF_INET6 : AF_INET;
            if (!parse_cidr(value, family, net, &prefix)) return ESP_ERR_INVALID_ARG;
            if (strlen(value) >= sizeof r->value) return ESP_ERR_INVALID_SIZE;
            lowercase(value);
            strcpy(r->value, value);
        } else if (!strcmp(type, "DST-PORT")) {
            if (!normalize_ports(value, r->value, sizeof r->value)) return ESP_ERR_INVALID_ARG;
        } else if (!strcmp(type, "GEOIP")) {
            if (strcasecmp(value, "CN") != 0) return ESP_ERR_INVALID_ARG;
            strcpy(r->value, "CN");
        } else {
            if (!*value || strpbrk(value, ", \r\t")) return ESP_ERR_INVALID_ARG;
            for (const unsigned char *p = (const unsigned char *)value; *p; ++p)
                if (*p < 32) return ESP_ERR_INVALID_ARG;
            if (strlen(value) >= sizeof r->value) return ESP_ERR_INVALID_SIZE;
            lowercase(value);
            strcpy(r->value, value);
        }
        strcpy(r->type, type);
        strcpy(r->action, act);
        out->count++;
    }
    return ESP_OK;
}

static routing_action_t action_for(const char *s)
{
    return (s && !strcasecmp(s, "PROXY")) ? ROUTE_PROXY : ROUTE_DIRECT;
}

bool routing_has_geoip(const rule_list_t *rules)
{
    if (!rules || rules->count < 0 || rules->count > ROUTING_MAX_RULES) return false;
    for (int i = 0; i < rules->count; ++i)
        if (!strcmp(rules->rules[i].type, "GEOIP")) return true;
    return false;
}

routing_action_t routing_eval(const rule_list_t *rules, const char *hostname, uint16_t port,
                              const geoip_db_t *db, const geoip_ip_t *ip)
{
    if (!rules || rules->count < 0 || rules->count > ROUTING_MAX_RULES) return ROUTE_DIRECT;
    if (rules->count == 0) return action_for(rules->final_action);
    if (!hostname || !*hostname) return ROUTE_DIRECT;
    char host[256];
    size_t n = strlen(hostname);
    if (n >= sizeof host) return action_for(rules->final_action);
    strcpy(host, hostname);
    if (n >= 2 && host[0] == '[' && host[n - 1] == ']') {
        memmove(host, host + 1, n - 2);
        n -= 2;
        host[n] = 0;
    }
    if (n && host[n - 1] == '.') host[--n] = 0;
    if (!n) return action_for(rules->final_action);
    lowercase(host);

    uint8_t ip4[4], ip6[16];
    bool is_ip4 = inet_pton(AF_INET, host, ip4) == 1;
    bool is_ip6 = !is_ip4 && inet_pton(AF_INET6, host, ip6) == 1;

    for (int i = 0; i < rules->count; ++i) {
        const rule_t *r = &rules->rules[i];
        if (!strcmp(r->type, "IP-CIDR")) {
            uint8_t net[4];
            int prefix = 0;
            if (!is_ip4 || !parse_cidr(r->value, AF_INET, net, &prefix) ||
                !match_cidr(ip4, net, prefix))
                continue;
        } else if (!strcmp(r->type, "IP-CIDR6")) {
            uint8_t net[16];
            int prefix = 0;
            if (!is_ip6 || !parse_cidr(r->value, AF_INET6, net, &prefix) ||
                !match_cidr(ip6, net, prefix))
                continue;
        } else if (!strcmp(r->type, "DST-PORT")) {
            if (!match_ports(r->value, port)) continue;
        } else if (!strcmp(r->type, "GEOIP")) {
            if (!db || strcasecmp(r->value, "CN") != 0) continue;
            geoip_ip_t lit = {0};
            const geoip_ip_t *target_ip = ip;
            if (!target_ip) {
                if (is_ip4) {
                    memcpy(lit.bytes, ip4, 4);
                    lit.len = 4;
                    target_ip = &lit;
                } else if (is_ip6) {
                    memcpy(lit.bytes, ip6, 16);
                    lit.len = 16;
                    target_ip = &lit;
                }
            }
            if (!target_ip || !geoip_lookup(db, target_ip)) continue;
        } else {
            size_t k = strlen(r->value);
            if (!strcmp(r->type, "DOMAIN_SUFFIX")) {
                if (n < k || (n > k && host[n - k - 1] != '.') || strcmp(host + n - k, r->value))
                    continue;
            } else if (!strcmp(r->type, "DOMAIN_KEYWORD")) {
                if (!strstr(host, r->value)) continue;
            } else if (strcmp(host, r->value)) {
                continue;
            }
        }
        return action_for(r->action);
    }
    return action_for(rules->final_action);
}
