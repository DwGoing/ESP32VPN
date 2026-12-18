#include "internal.h"
#include <ctype.h>
#include <stdlib.h>

struct sub_reader {
    node_list_t *out;
    node_t item;
    bool invalid, in_list, seen, done, has_cipher, typed, reality;
    int item_indent;
    decoder_t b64;
    enum { DETECT, RAW, WRAPPED } mode;
    size_t used, prefix_len;
    char line[2048], prefix[256];
    esp_err_t error;
};

static char *trim(char *s)
{
    while (isspace((unsigned char)*s)) s++;
    size_t n = strlen(s);
    while (n && isspace((unsigned char)s[n-1])) s[--n] = 0;
    return s;
}

static bool valid_uuid(const char *s)
{
    if (strlen(s) != 36) return false;
    for (int i = 0; i < 36; i++) {
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (s[i] != '-') return false;
        } else if (!isxdigit((unsigned char)s[i])) return false;
    }
    return true;
}

static void add_node(sub_reader_t *r, const node_t *node)
{
    node_list_t *out = r->out;
    if (!node->port || !*node->name ||
        (node->type == NODE_VLESS ? !valid_uuid(node->uuid) : !*node->password) ||
        !*node->host || strpbrk(node->host, " /\\@?#")) return;
    for (int i = 0; i < out->count; ++i)
        if (!strcmp(out->items[i].name, node->name)) return;
    if ((size_t)out->count == out->capacity &&
        !node_list_reserve(out, out->capacity ? 2*out->capacity : 16))
        r->error = ESP_ERR_NO_MEM;
    else out->items[out->count++] = *node;
}

static void commit_node(sub_reader_t *r)
{
    node_t *n = &r->item;
    if (!r->invalid && r->typed &&
        (n->type != NODE_SS || r->has_cipher) &&
        (!r->reality || *n->public_key)) {
        if (*n->public_key || n->type == NODE_ANYTLS) n->tls = true;
        add_node(r, n);
    }
    memset(n, 0, sizeof *n);
    r->invalid = r->typed = r->has_cipher = r->reality = false;
}

static bool boolean(const char *v, bool *out)
{
    if (!strcmp(v, "true")) *out = true;
    else if (!strcmp(v, "false")) *out = false;
    else return false;
    return true;
}

static char *scalar(char *s)
{
    s = trim(s);
    if (*s != '"' && *s != '\'') return s;
    size_t n = strlen(s);
    if (n < 2 || s[n-1] != *s) return NULL;
    s[n-1] = 0;
    if (*s == '"') {
        char *dst = s+1;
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
                cp = cp * 16 + (isdigit(c) ? c-'0' : c-'a'+10);
            }
            if (!cp || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff)) return NULL;
            if (cp < 128) { *dst++ = cp; continue; }
            int tail = cp < 2048 ? 1 : cp < 65536 ? 2 : 3;
            *dst++ = (tail == 1 ? 0xc0 : tail == 2 ? 0xe0 : 0xf0) | (cp >> (6*tail));
            while (tail--) *dst++ = 0x80 | ((cp >> (6*tail)) & 63);
        }
        *dst = 0;
    }
    return s+1;
}

static bool fields(sub_reader_t *r, char *s);

static bool property(sub_reader_t *r, char *s)
{
    char *colon = strchr(s, ':');
    if (!colon) return false;
    *colon = 0;
    char *key = scalar(s), *value = scalar(colon+1);
    if (!key || !value) return false;
    node_t *n = &r->item;
    if (!strcmp(key, "type")) {
        if (r->typed) return false;
        r->typed = true;
        if (!strcmp(value, "ss")) n->type = NODE_SS;
        else if (!strcmp(value, "vless")) n->type = NODE_VLESS;
        else if (!strcmp(value, "anytls")) n->type = NODE_ANYTLS;
        else return false;
    }
    else if (!strcmp(key, "network")) return !strcmp(value, "tcp");
    else if (!strcmp(key, "uuid")) return field(n->uuid, value);
    else if (!strcmp(key, "flow")) return !*value || field(n->flow, value);
    else if (!strcmp(key, "sni") || !strcmp(key, "server-name") || !strcmp(key, "servername"))
        return field(n->sni, value);
    else if (!strcmp(key, "client-fingerprint") || !strcmp(key, "fingerprint"))
        return field(n->fingerprint, value);
    else if (!strcmp(key, "tls")) return boolean(value, &n->tls);
    else if (!strcmp(key, "skip-cert-verify") || !strcmp(key, "insecure"))
        return boolean(value, &n->insecure);
    else if (!strcmp(key, "reality-opts")) {
        if (r->reality) return false;
        r->reality = true;
        return !*value || (*value == '{' && fields(r, value));
    }
    else if (!strcmp(key, "public-key")) return field(n->public_key, value);
    else if (!strcmp(key, "short-id")) {
        r->reality = true;
        return !*value || field(n->short_id, value);
    }
    else if (!strcmp(key, "name")) return field(r->item.name, value);
    else if (!strcmp(key, "server")) return field(r->item.host, value);
    else if (!strcmp(key, "password")) return field(r->item.password, value);
    else if (!strcmp(key, "port")) r->item.port = port_number(value);
    else if (!strcmp(key, "cipher"))
        r->has_cipher = ss_cipher_parse(value, &r->item.cipher) == ESP_OK;
    else if (!strcmp(key, "plugin") || !strcmp(key, "plugin-opts")) return false;
    return true;
}

// Parse only scalar fields in block entries or single-line flow mappings.
static bool fields(sub_reader_t *r, char *s)
{
    bool flow = *s == '{';
    if (flow) ++s;
    int depth = 0;
    char quote = 0;
    for (char *p = s; ; ++p) {
        if (quote) {
            if (!*p) return false;
            if (*p == '\\' && quote == '"') {
                if (!*++p) return false;
                continue;
            }
            if (*p == quote) quote = 0;
        } else if (*p == '"' || *p == '\'') {
            quote = *p;
        } else if (flow && (*p == '{' || *p == '[')) {
            depth++;
        } else if (depth && (*p == '}' || *p == ']')) {
            depth--;
        } else if (flow && !depth && (*p == ',' || *p == '}')) {
            bool last = *p == '}';
            *p = 0;
            if (!property(r, s)) return false;
            s = p+1;
            if (last) {
                s = trim(s);
                return !*s || *s == '#';
            }
        } else if (!*p || (*p == '#' && (p == s || isspace((unsigned char)p[-1])))) {
            *p = 0;
            return !flow && property(r, s);
        }
    }
}

static void parse_line(sub_reader_t *r)
{
    r->line[r->used] = 0;
    r->used = 0;
    char *s = trim(r->line);
    if (!*s || *s == '#') return;
    int indent = s - r->line;
    if (indent == 0 && !strncmp(s, "proxies:", 8)) {
        commit_node(r);
        r->seen = true;
        r->in_list = true;
        r->item_indent = -1;
        return;
    }
    if (!r->in_list) {
        if (r->item_indent != -1 && strstr(s, "://")) {
            r->seen = true;
            memset(&r->item, 0, sizeof r->item);
            if (!strncmp(s, "ss://", 5) && parse_uri(s, &r->item)) add_node(r, &r->item);
        }
        return;
    }
    if (*s == '-' && isspace((unsigned char)s[1])) {
        if (r->item_indent >= 0 && indent > r->item_indent) return;
        commit_node(r);
        r->item_indent = indent;
        s = trim(s+1);
    } else if (!indent || indent <= r->item_indent) {
        commit_node(r);
        r->in_list = false;
        r->item_indent = -1;
        r->done = true;
        return;
    }
    if (*s && !fields(r, s)) r->invalid = true;
}

static esp_err_t consume(sub_reader_t *r, unsigned char c)
{
    unsigned char chunk[3] = {c};
    int n = r->mode == WRAPPED ? decode_char(&r->b64, c, chunk) : 1;
    if (n < 0) return ESP_ERR_INVALID_ARG;
    for (int i = 0; i < n && !r->done; i++) {
        if (!chunk[i]) return ESP_ERR_INVALID_ARG;
        if (chunk[i] == '\n') {
            parse_line(r);
            if (r->error) return r->error;
        }
        else if (r->used == sizeof r->line - 1) return ESP_ERR_INVALID_SIZE;
        else r->line[r->used++] = chunk[i];
    }
    return ESP_OK;
}

static void detect(sub_reader_t *r)
{
    r->mode = WRAPPED;
    for (size_t i = 0; i < r->prefix_len; ++i) {
        unsigned char c = r->prefix[i];
        if (!isalnum(c) && !isspace(c) && !strchr("-_+/=", c)) r->mode = RAW;
    }
    for (size_t i = 0; i < r->prefix_len && !r->error && !r->done; i++)
        r->error = consume(r, r->prefix[i]);
}

sub_reader_t *sub_reader_new(node_list_t *out)
{
    if (!out) return NULL;
    out->count = 0;
    sub_reader_t *r = calloc(1, sizeof *r);
    if (r) r->out = out;
    return r;
}

esp_err_t sub_reader_feed(sub_reader_t *r, const char *bytes, size_t size)
{
    if (!r || (!bytes && size)) return ESP_ERR_INVALID_ARG;
    for (size_t i = 0; i < size && !r->error && !r->done; i++) {
        if (!bytes[i]) r->error = ESP_ERR_INVALID_ARG;
        else if (r->mode == DETECT) {
            r->prefix[r->prefix_len++] = bytes[i];
            if (r->prefix_len == sizeof r->prefix || bytes[i] == ':') detect(r);
        } else r->error = consume(r, bytes[i]);
    }
    return r->error;
}

esp_err_t sub_reader_finish(sub_reader_t *r)
{
    if (!r) return ESP_ERR_INVALID_ARG;
    if (!r->error && r->mode == DETECT) detect(r);
    if (!r->error && !r->done && r->mode == WRAPPED) r->error = consume(r, 0);
    if (!r->error && r->used) parse_line(r);
    commit_node(r);
    if (!r->seen && !r->error) r->error = ESP_ERR_INVALID_ARG;
    if (r->error) r->out->count = 0;
    esp_err_t result = r->error;
    free(r);
    return result;
}

esp_err_t subparse(const char *text, node_list_t *out)
{
    if (!out) return ESP_ERR_INVALID_ARG;
    out->count = 0;
    if (!text) return ESP_ERR_INVALID_ARG;
    sub_reader_t *r = sub_reader_new(out);
    if (!r) return ESP_ERR_NO_MEM;
    sub_reader_feed(r, text, strlen(text));
    return sub_reader_finish(r);
}
