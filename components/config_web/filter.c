#include "filter.h"
#include <ctype.h>
#include <string.h>
#include <strings.h>

static int hex(unsigned char c)
{
    if (isdigit(c)) return c-'0';
    c = tolower(c);
    return c >= 'a' && c <= 'f' ? c-'a'+10 : -1;
}

static bool decode(char *out, size_t cap, const char *p, const char *end)
{
    while (p < end) {
        unsigned char c = *p++;
        if (c == '%') {
            if (end-p < 2 || hex(p[0]) < 0 || hex(p[1]) < 0) return false;
            c = hex(p[0])*16 + hex(p[1]);
            p += 2;
        } else if (c == '+') c = ' ';
        if (!c || cap-- <= 1) return false;
        *out++ = c;
    }
    *out = 0;
    return true;
}

bool parse_filter(node_filter_t *f, const char *uri)
{
    *f = (node_filter_t){0};
    const char *p = strchr(uri, '?');
    while (p) {
        ++p;
        const char *end = p + strcspn(p, "&");
        if (!strncmp(p, "q=", 2) && !decode(f->q, sizeof f->q, p+2, end)) return false;
        if (!strncmp(p, "type=", 5) && !decode(f->type, sizeof f->type, p+5, end)) return false;
        if (end-p == 7 && !strncmp(p, "audit=1", 7)) f->audit = true;
        p = *end ? end : NULL;
    }
    return true;
}

bool matches_filter(const node_filter_t *f, const char *type, const char *name)
{
    if (*f->type && strcasecmp(f->type, type)) return false;
    size_t n = strlen(f->q);
    if (!n) return true;
    for (; *name; name++) if (!strncasecmp(name, f->q, n)) return true;
    return false;
}
