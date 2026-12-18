#include "ui.h"
#include <ctype.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

static ui_flag_t flag_from_iso(char a, char b)
{
    if (a == 'S' && b == 'G') return UI_FLAG_SG;
    if (a == 'J' && b == 'P') return UI_FLAG_JP;
    if (a == 'I' && b == 'N') return UI_FLAG_IN;
    if (a == 'C' && b == 'A') return UI_FLAG_CA;
    if (a == 'H' && b == 'K') return UI_FLAG_HK;
    if (a == 'T' && b == 'W') return UI_FLAG_TW;
    if (a == 'U' && b == 'S') return UI_FLAG_US;
    if (a == 'K' && b == 'R') return UI_FLAG_KR;
    if (a == 'D' && b == 'E') return UI_FLAG_DE;
    if (a == 'F' && b == 'R') return UI_FLAG_FR;
    if (a == 'A' && b == 'U') return UI_FLAG_AU;
    if ((a == 'G' && b == 'B') || (a == 'U' && b == 'K')) return UI_FLAG_GB;
    return UI_FLAG_NONE;
}

static ui_flag_t match_emoji_flag(const char *s)
{
    const unsigned char *p = (const unsigned char *)s;
    for (size_t i = 0; p[i]; ++i) {
        if (p[i] == 0xF0 && p[i + 1] == 0x9F && p[i + 2] == 0x87 &&
            p[i + 3] >= 0xA6 && p[i + 3] <= 0xBF &&
            p[i + 4] == 0xF0 && p[i + 5] == 0x9F && p[i + 6] == 0x87 &&
            p[i + 7] >= 0xA6 && p[i + 7] <= 0xBF) {
            char a = (char)('A' + (p[i + 3] - 0xA6));
            char b = (char)('A' + (p[i + 7] - 0xA6));
            ui_flag_t flag = flag_from_iso(a, b);
            if (flag != UI_FLAG_NONE) return flag;
        }
    }
    return UI_FLAG_NONE;
}

static const char *find_ci_word(const char *haystack, const char *needle)
{
    size_t nlen = strlen(needle);
    for (const char *p = haystack; *p; ++p) {
        size_t i = 0;
        while (i < nlen && p[i] &&
               tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            ++i;
        }
        if (i == nlen) {
            bool left_ok = (p == haystack) || !isalpha((unsigned char)p[-1]);
            bool right_ok = !p[nlen] || !isalpha((unsigned char)p[nlen]);
            if (left_ok && right_ok) return p;
        }
    }
    return NULL;
}

static ui_flag_t match_multi_name(const char *s)
{
    static const struct {
        const char *kw;
        ui_flag_t flag;
        bool ci_word;
    } table[] = {
        {"新加坡", UI_FLAG_SG, false}, {"狮城", UI_FLAG_SG, false},
        {"日本", UI_FLAG_JP, false}, {"东京", UI_FLAG_JP, false}, {"大阪", UI_FLAG_JP, false},
        {"印度", UI_FLAG_IN, false}, {"孟买", UI_FLAG_IN, false},
        {"加拿大", UI_FLAG_CA, false}, {"多伦多", UI_FLAG_CA, false}, {"温哥华", UI_FLAG_CA, false},
        {"香港", UI_FLAG_HK, false},
        {"台湾", UI_FLAG_TW, false}, {"台灣", UI_FLAG_TW, false}, {"臺灣", UI_FLAG_TW, false}, {"台北", UI_FLAG_TW, false},
        {"美国", UI_FLAG_US, false}, {"美國", UI_FLAG_US, false}, {"洛杉矶", UI_FLAG_US, false},
        {"硅谷", UI_FLAG_US, false}, {"西雅图", UI_FLAG_US, false}, {"圣何塞", UI_FLAG_US, false},
        {"韩国", UI_FLAG_KR, false}, {"韓國", UI_FLAG_KR, false}, {"首尔", UI_FLAG_KR, false},
        {"德国", UI_FLAG_DE, false}, {"德國", UI_FLAG_DE, false}, {"法兰克福", UI_FLAG_DE, false},
        {"法国", UI_FLAG_FR, false}, {"法國", UI_FLAG_FR, false}, {"巴黎", UI_FLAG_FR, false},
        {"澳大利亚", UI_FLAG_AU, false}, {"澳大利亞", UI_FLAG_AU, false}, {"澳洲", UI_FLAG_AU, false}, {"悉尼", UI_FLAG_AU, false},
        {"英国", UI_FLAG_GB, false}, {"英國", UI_FLAG_GB, false}, {"伦敦", UI_FLAG_GB, false},
        {"Singapore", UI_FLAG_SG, true},
        {"Japan", UI_FLAG_JP, true},
        {"India", UI_FLAG_IN, true},
        {"Canada", UI_FLAG_CA, true},
        {"Hong Kong", UI_FLAG_HK, true}, {"HongKong", UI_FLAG_HK, true},
        {"Taiwan", UI_FLAG_TW, true},
        {"United States", UI_FLAG_US, true},
        {"Korea", UI_FLAG_KR, true},
        {"Germany", UI_FLAG_DE, true},
        {"France", UI_FLAG_FR, true},
        {"Australia", UI_FLAG_AU, true},
        {"United Kingdom", UI_FLAG_GB, true},
    };

    const char *best_pos = NULL;
    size_t best_len = 0;
    ui_flag_t best_flag = UI_FLAG_NONE;

    for (size_t i = 0; i < sizeof table / sizeof *table; ++i) {
        const char *hit = table[i].ci_word ? find_ci_word(s, table[i].kw) : strstr(s, table[i].kw);
        if (!hit) continue;
        size_t len = strlen(table[i].kw);
        if (!best_pos || hit < best_pos || (hit == best_pos && len > best_len)) {
            best_pos = hit;
            best_len = len;
            best_flag = table[i].flag;
        }
    }
    return best_flag;
}

static bool valid_single_cjk_follow(const char *p)
{
    unsigned char c = (unsigned char)p[0];
    if (c == '\0') return true;
    if (isalnum(c)) return true;
    if (c == ' ' || c == '\t' || c == '-' || c == '_' || c == '|' ||
        c == '/' || c == '.' || c == ']' || c == ')' || c == '}' || c == ':') {
        return true;
    }
    // UTF-8 '】' (U+3011: E3 80 91)
    if (c == 0xE3 && (unsigned char)p[1] == 0x80 && (unsigned char)p[2] == 0x91) {
        return true;
    }
    return false;
}

static ui_flag_t match_leading_cjk_prefix(const char *s)
{
    static const struct {
        const char *ch;
        ui_flag_t flag;
    } prefixes[] = {
        {"港", UI_FLAG_HK}, {"台", UI_FLAG_TW}, {"美", UI_FLAG_US}, {"韩", UI_FLAG_KR},
        {"日", UI_FLAG_JP}, {"新", UI_FLAG_SG}, {"印", UI_FLAG_IN}, {"加", UI_FLAG_CA},
        {"德", UI_FLAG_DE}, {"法", UI_FLAG_FR}, {"英", UI_FLAG_GB}, {"澳", UI_FLAG_AU},
    };

    const char *p = s;
    while (*p) {
        unsigned char c = (unsigned char)*p;
        if (c == ' ' || c == '\t' || c == '[' || c == '(' || c == '{') {
            ++p;
            continue;
        }
        // UTF-8 '【' (U+3010: E3 80 90)
        if (c == 0xE3 && (unsigned char)p[1] == 0x80 && (unsigned char)p[2] == 0x90) {
            p += 3;
            continue;
        }
        break;
    }

    for (size_t i = 0; i < sizeof prefixes / sizeof *prefixes; ++i) {
        if (strncmp(p, prefixes[i].ch, 3) == 0 && valid_single_cjk_follow(p + 3)) {
            return prefixes[i].flag;
        }
    }
    return UI_FLAG_NONE;
}

static ui_flag_t match_iso_code(const char *s)
{
    for (const char *p = s; p[0] && p[1]; ++p) {
        if (!isupper((unsigned char)p[0]) || !isupper((unsigned char)p[1])) continue;
        bool left_ok = (p == s) || !isalnum((unsigned char)p[-1]);
        bool right_ok = !p[2] || !isalpha((unsigned char)p[2]);
        if (!left_ok || !right_ok) continue;
        ui_flag_t flag = flag_from_iso(p[0], p[1]);
        if (flag != UI_FLAG_NONE) return flag;
    }
    return UI_FLAG_NONE;
}

ui_flag_t ui_node_flag(const char *node_name)
{
    if (!node_name || !*node_name) return UI_FLAG_NONE;
    ui_flag_t flag = match_emoji_flag(node_name);
    if (flag != UI_FLAG_NONE) return flag;
    flag = match_multi_name(node_name);
    if (flag != UI_FLAG_NONE) return flag;
    flag = match_leading_cjk_prefix(node_name);
    if (flag != UI_FLAG_NONE) return flag;
    return match_iso_code(node_name);
}

const char *ui_flag_code(ui_flag_t flag)
{
    static const char *const codes[UI_FLAG_COUNT] = {
        [UI_FLAG_NONE] = "",
        [UI_FLAG_SG] = "SG",
        [UI_FLAG_JP] = "JP",
        [UI_FLAG_IN] = "IN",
        [UI_FLAG_CA] = "CA",
        [UI_FLAG_HK] = "HK",
        [UI_FLAG_TW] = "TW",
        [UI_FLAG_US] = "US",
        [UI_FLAG_KR] = "KR",
        [UI_FLAG_DE] = "DE",
        [UI_FLAG_FR] = "FR",
        [UI_FLAG_AU] = "AU",
        [UI_FLAG_GB] = "GB",
    };
    unsigned idx = (unsigned)flag;
    if (idx >= UI_FLAG_COUNT) return "";
    return codes[idx];
}
