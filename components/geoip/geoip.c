#include "geoip.h"
#include <arpa/inet.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>

#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif

enum {
    GEOIP_MAX_BLOB_BYTES = 1024u * 1024u,
};

typedef struct {
    uint32_t addr;
    uint8_t prefix;
} geoip_v4_t;

typedef struct {
    uint8_t addr[16];
    uint8_t prefix;
} geoip_v6_t;

static void *geoip_realloc(void *p, size_t bytes)
{
#ifdef ESP_PLATFORM
    return heap_caps_realloc(p, bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    return realloc(p, bytes);
#endif
}

static uint32_t rd_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void wr_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static uint32_t rd_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static uint32_t mask_v4_addr(uint32_t addr, uint8_t prefix)
{
    if (prefix == 0) return 0u;
    return addr & (~0u << (32u - prefix));
}

static bool match_v4(uint32_t ip, uint32_t net, uint8_t prefix)
{
    return mask_v4_addr(ip, prefix) == net;
}

static void mask_v6_addr(uint8_t addr[16], uint8_t prefix)
{
    size_t full = prefix / 8u;
    size_t rem = prefix % 8u;
    if (full < 16u && rem) {
        addr[full] &= (uint8_t)(0xffu << (8u - rem));
        full++;
    }
    if (full < 16u) memset(addr + full, 0, 16u - full);
}

static bool match_v6(const uint8_t ip[16], const uint8_t net[16], uint8_t prefix)
{
    size_t full = prefix / 8u;
    size_t rem = prefix % 8u;
    if (full && memcmp(ip, net, full) != 0) return false;
    if (rem) {
        uint8_t mask = (uint8_t)(0xffu << (8u - rem));
        if ((ip[full] & mask) != (net[full] & mask)) return false;
    }
    return true;
}

static int cmp_v4(const void *pa, const void *pb)
{
    const geoip_v4_t *a = pa;
    const geoip_v4_t *b = pb;
    if (a->addr != b->addr) return a->addr < b->addr ? -1 : 1;
    if (a->prefix != b->prefix) return a->prefix < b->prefix ? -1 : 1;
    return 0;
}

static int cmp_v6(const void *pa, const void *pb)
{
    const geoip_v6_t *a = pa;
    const geoip_v6_t *b = pb;
    int d = memcmp(a->addr, b->addr, 16);
    if (d != 0) return d;
    if (a->prefix != b->prefix) return a->prefix < b->prefix ? -1 : 1;
    return 0;
}

static bool parse_prefix(const char *s, unsigned max_bits, uint8_t *out)
{
    if (!*s) return false;
    unsigned v = 0;
    for (const char *p = s; *p; ++p) {
        if (*p < '0' || *p > '9') return false;
        v = v * 10u + (unsigned)(*p - '0');
        if (v > max_bits) return false;
    }
    *out = (uint8_t)v;
    return true;
}

static bool validate_blob(const uint8_t *buf, size_t len, uint32_t *v4_out, uint32_t *v6_out)
{
    if (!buf || len < GEOIP_HEADER_SIZE || len > GEOIP_MAX_BLOB_BYTES) return false;
    if (rd_le32(buf) != GEOIP_MAGIC) return false;
    uint32_t v4 = rd_le32(buf + 4);
    uint32_t v6 = rd_le32(buf + 8);
    if (v4 == 0 && v6 == 0) return false;
    if (v4 > (GEOIP_MAX_BLOB_BYTES - GEOIP_HEADER_SIZE) / GEOIP_V4_ENTRY) return false;
    size_t v4_bytes = (size_t)v4 * GEOIP_V4_ENTRY;
    if (v6 > (GEOIP_MAX_BLOB_BYTES - GEOIP_HEADER_SIZE - v4_bytes) / GEOIP_V6_ENTRY) return false;
    size_t total = GEOIP_HEADER_SIZE + v4_bytes + (size_t)v6 * GEOIP_V6_ENTRY;
    if (total != len) return false;

    const uint8_t *p4 = buf + GEOIP_HEADER_SIZE;
    uint32_t prev4 = 0;
    uint8_t prev4_pfx = 0;
    for (uint32_t i = 0; i < v4; ++i) {
        const uint8_t *e = p4 + (size_t)i * GEOIP_V4_ENTRY;
        uint32_t addr = rd_le32(e);
        uint8_t pfx = e[4];
        if (pfx > 32 || mask_v4_addr(addr, pfx) != addr) return false;
        if (i > 0 && (addr <= prev4 || match_v4(addr, prev4, prev4_pfx))) return false;
        prev4 = addr;
        prev4_pfx = pfx;
    }

    const uint8_t *p6 = p4 + v4_bytes;
    uint8_t prev6[16] = {0};
    uint8_t prev6_pfx = 0;
    for (uint32_t i = 0; i < v6; ++i) {
        const uint8_t *e = p6 + (size_t)i * GEOIP_V6_ENTRY;
        uint8_t pfx = e[16];
        if (pfx > 128) return false;
        uint8_t masked[16];
        memcpy(masked, e, 16);
        mask_v6_addr(masked, pfx);
        if (memcmp(masked, e, 16) != 0) return false;
        if (i > 0 && (memcmp(e, prev6, 16) <= 0 || match_v6(e, prev6, prev6_pfx))) return false;
        memcpy(prev6, e, 16);
        prev6_pfx = pfx;
    }

    if (v4_out) *v4_out = v4;
    if (v6_out) *v6_out = v6;
    return true;
}

bool geoip_blob_validate(const uint8_t *buf, size_t len, uint32_t *v4_out, uint32_t *v6_out)
{
    return validate_blob(buf, len, v4_out, v6_out);
}

size_t geoip_blob_size(const geoip_db_t *db)
{
    if (!db || (db->v4_count == 0 && db->v6_count == 0)) return 0;
    if (db->v4_count && !db->v4) return 0;
    if (db->v6_count && !db->v6) return 0;
    if (db->v4_count > (GEOIP_MAX_BLOB_BYTES - GEOIP_HEADER_SIZE) / GEOIP_V4_ENTRY) return 0;
    size_t v4_bytes = (size_t)db->v4_count * GEOIP_V4_ENTRY;
    if (db->v6_count > (GEOIP_MAX_BLOB_BYTES - GEOIP_HEADER_SIZE - v4_bytes) / GEOIP_V6_ENTRY)
        return 0;
    return GEOIP_HEADER_SIZE + v4_bytes + (size_t)db->v6_count * GEOIP_V6_ENTRY;
}

esp_err_t geoip_blob_serialize(const geoip_db_t *db, uint8_t *out, size_t cap, size_t *len_out)
{
    size_t need = geoip_blob_size(db);
    if (!need) return ESP_ERR_INVALID_ARG;
    if (!out || cap < need) return ESP_ERR_INVALID_SIZE;
    wr_le32(out, GEOIP_MAGIC);
    wr_le32(out + 4, db->v4_count);
    wr_le32(out + 8, db->v6_count);
    size_t off = GEOIP_HEADER_SIZE;
    if (db->v4_count) {
        size_t bytes = (size_t)db->v4_count * GEOIP_V4_ENTRY;
        memcpy(out + off, db->v4, bytes);
        off += bytes;
    }
    if (db->v6_count) {
        size_t bytes = (size_t)db->v6_count * GEOIP_V6_ENTRY;
        memcpy(out + off, db->v6, bytes);
        off += bytes;
    }
    if (len_out) *len_out = off;
    return ESP_OK;
}

esp_err_t geoip_parse_text(const char *text, size_t len, geoip_db_t *out)
{
    if (!out) return ESP_ERR_INVALID_ARG;
    memset(out, 0, sizeof *out);
    if (!text || !len) return ESP_OK;

    geoip_v4_t *v4 = NULL;
    geoip_v6_t *v6 = NULL;
    size_t v4_n = 0, v4_cap = 0;
    size_t v6_n = 0, v6_cap = 0;
    esp_err_t err = ESP_OK;

    const char *p = text;
    const char *end = text + len;
    while (p < end) {
        const char *nl = memchr(p, '\n', (size_t)(end - p));
        const char *line_end = nl ? nl : end;
        const char *s = p;
        p = nl ? nl + 1 : end;

        const char *hash = memchr(s, '#', (size_t)(line_end - s));
        if (hash) line_end = hash;
        while (s < line_end && isspace((unsigned char)*s)) s++;
        while (line_end > s && isspace((unsigned char)line_end[-1])) line_end--;
        if (s >= line_end) continue;

        size_t tlen = (size_t)(line_end - s);
        if (tlen >= 64) continue;
        char tok[64];
        memcpy(tok, s, tlen);
        tok[tlen] = 0;
        if (strpbrk(tok, " \t\r\n\v\f")) continue;

        char *slash = strchr(tok, '/');
        if (!slash || slash == tok || !slash[1]) continue;
        *slash = 0;

        if (strchr(tok, ':')) {
            uint8_t addr[16];
            uint8_t pfx = 0;
            if (inet_pton(AF_INET6, tok, addr) != 1 || !parse_prefix(slash + 1, 128, &pfx))
                continue;
            mask_v6_addr(addr, pfx);
            if (v6_n == v6_cap) {
                size_t next_cap = v6_cap ? v6_cap * 2u : 64u;
                geoip_v6_t *grown = geoip_realloc(v6, next_cap * sizeof *v6);
                if (!grown) { err = ESP_ERR_NO_MEM; goto fail; }
                v6 = grown;
                v6_cap = next_cap;
            }
            memcpy(v6[v6_n].addr, addr, 16);
            v6[v6_n].prefix = pfx;
            v6_n++;
        } else {
            uint8_t raw[4];
            uint8_t pfx = 0;
            if (inet_pton(AF_INET, tok, raw) != 1 || !parse_prefix(slash + 1, 32, &pfx))
                continue;
            uint32_t addr = mask_v4_addr(rd_be32(raw), pfx);
            if (v4_n == v4_cap) {
                size_t next_cap = v4_cap ? v4_cap * 2u : 128u;
                geoip_v4_t *grown = geoip_realloc(v4, next_cap * sizeof *v4);
                if (!grown) { err = ESP_ERR_NO_MEM; goto fail; }
                v4 = grown;
                v4_cap = next_cap;
            }
            v4[v4_n].addr = addr;
            v4[v4_n].prefix = pfx;
            v4_n++;
        }
    }

    size_t v4_w = 0;
    if (v4_n > 0) {
        qsort(v4, v4_n, sizeof *v4, cmp_v4);
        v4_w = 1;
        for (size_t i = 1; i < v4_n; ++i) {
            if (match_v4(v4[i].addr, v4[v4_w - 1].addr, v4[v4_w - 1].prefix)) continue;
            v4[v4_w++] = v4[i];
        }
    }

    size_t v6_w = 0;
    if (v6_n > 0) {
        qsort(v6, v6_n, sizeof *v6, cmp_v6);
        v6_w = 1;
        for (size_t i = 1; i < v6_n; ++i) {
            if (match_v6(v6[i].addr, v6[v6_w - 1].addr, v6[v6_w - 1].prefix)) continue;
            v6[v6_w++] = v6[i];
        }
    }

    if (v4_w == 0 && v6_w == 0) {
        free(v4);
        free(v6);
        return ESP_OK;
    }

    if (v4_w > (GEOIP_MAX_BLOB_BYTES - GEOIP_HEADER_SIZE) / GEOIP_V4_ENTRY ||
        v6_w > (GEOIP_MAX_BLOB_BYTES - GEOIP_HEADER_SIZE - v4_w * GEOIP_V4_ENTRY) / GEOIP_V6_ENTRY) {
        err = ESP_ERR_INVALID_SIZE;
        goto fail;
    }

    size_t blob_len = GEOIP_HEADER_SIZE + v4_w * GEOIP_V4_ENTRY + v6_w * GEOIP_V6_ENTRY;
    uint8_t *buf = geoip_realloc(NULL, blob_len);
    if (!buf) {
        err = ESP_ERR_NO_MEM;
        goto fail;
    }

    wr_le32(buf, GEOIP_MAGIC);
    wr_le32(buf + 4, (uint32_t)v4_w);
    wr_le32(buf + 8, (uint32_t)v6_w);

    uint8_t *p4 = buf + GEOIP_HEADER_SIZE;
    for (size_t i = 0; i < v4_w; ++i) {
        uint8_t *e = p4 + i * GEOIP_V4_ENTRY;
        wr_le32(e, v4[i].addr);
        e[4] = v4[i].prefix;
        e[5] = e[6] = e[7] = 0;
    }

    uint8_t *p6 = p4 + v4_w * GEOIP_V4_ENTRY;
    for (size_t i = 0; i < v6_w; ++i) {
        uint8_t *e = p6 + i * GEOIP_V6_ENTRY;
        memcpy(e, v6[i].addr, 16);
        e[16] = v6[i].prefix;
        memset(e + 17, 0, 7);
    }

    out->v4_count = (uint32_t)v4_w;
    out->v6_count = (uint32_t)v6_w;
    out->v4 = v4_w ? p4 : NULL;
    out->v6 = v6_w ? p6 : NULL;
    out->owned = buf;
    out->from_file = false;

fail:
    free(v4);
    free(v6);
    return err;
}

bool geoip_lookup(const geoip_db_t *db, const geoip_ip_t *ip)
{
    if (!db || !ip) return false;
    if (ip->len == 4) {
        if (!db->v4_count || !db->v4) return false;
        uint32_t target = rd_be32(ip->bytes);
        size_t lo = 0, hi = db->v4_count;
        while (lo < hi) {
            size_t mid = lo + (hi - lo) / 2u;
            uint32_t net = rd_le32(db->v4 + mid * GEOIP_V4_ENTRY);
            if (net <= target) lo = mid + 1u;
            else hi = mid;
        }
        if (lo == 0) return false;
        const uint8_t *cand = db->v4 + (lo - 1u) * GEOIP_V4_ENTRY;
        uint8_t pfx = cand[4];
        return pfx <= 32 && match_v4(target, rd_le32(cand), pfx);
    }
    if (ip->len == 16) {
        if (!db->v6_count || !db->v6) return false;
        size_t lo = 0, hi = db->v6_count;
        while (lo < hi) {
            size_t mid = lo + (hi - lo) / 2u;
            const uint8_t *net = db->v6 + mid * GEOIP_V6_ENTRY;
            if (memcmp(net, ip->bytes, 16) <= 0) lo = mid + 1u;
            else hi = mid;
        }
        if (lo == 0) return false;
        const uint8_t *cand = db->v6 + (lo - 1u) * GEOIP_V6_ENTRY;
        uint8_t pfx = cand[16];
        return pfx <= 128 && match_v6(ip->bytes, cand, pfx);
    }
    return false;
}

static uint8_t *read_valid_blob(const char *path, uint32_t *v4_out, uint32_t *v6_out)
{
    if (!path || !*path) return NULL;
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    uint8_t *buf = NULL;
    if (fseek(f, 0, SEEK_END) != 0) goto done;
    long sz = ftell(f);
    if (sz < (long)GEOIP_HEADER_SIZE || (size_t)sz > GEOIP_MAX_BLOB_BYTES) goto done;
    rewind(f);
    buf = geoip_realloc(NULL, (size_t)sz);
    if (!buf) goto done;
    if (fread(buf, 1, (size_t)sz, f) != (size_t)sz ||
        !validate_blob(buf, (size_t)sz, v4_out, v6_out)) {
        free(buf);
        buf = NULL;
    }
done:
    fclose(f);
    return buf;
}

esp_err_t geoip_load_path(const char *path, geoip_db_t *out)
{
    if (!out) return ESP_ERR_INVALID_ARG;
    memset(out, 0, sizeof *out);

    uint32_t v4 = 0, v6 = 0;
    uint8_t *buf = read_valid_blob(path, &v4, &v6);
    if (buf) {
        out->v4_count = v4;
        out->v6_count = v6;
        out->v4 = v4 ? buf + GEOIP_HEADER_SIZE : NULL;
        out->v6 = v6 ? buf + GEOIP_HEADER_SIZE + (size_t)v4 * GEOIP_V4_ENTRY : NULL;
        out->owned = buf;
        out->from_file = true;
        return ESP_OK;
    }

    if (!validate_blob(geoip_embedded_blob, geoip_embedded_blob_len, &v4, &v6))
        return ESP_FAIL;

    out->v4_count = v4;
    out->v6_count = v6;
    out->v4 = v4 ? geoip_embedded_blob + GEOIP_HEADER_SIZE : NULL;
    out->v6 = v6 ? geoip_embedded_blob + GEOIP_HEADER_SIZE + (size_t)v4 * GEOIP_V4_ENTRY : NULL;
    out->owned = NULL;
    out->from_file = false;
    return ESP_OK;
}

esp_err_t geoip_load(geoip_db_t *out)
{
    return geoip_load_path(GEOIP_BLOB_PATH, out);
}

bool geoip_blob_valid_path(const char *path)
{
    uint32_t v4 = 0, v6 = 0;
    uint8_t *buf = read_valid_blob(path, &v4, &v6);
    free(buf);
    return buf != NULL;
}

esp_err_t geoip_blob_write_path(const char *path, const geoip_db_t *db)
{
    if (!path || !*path || !db || (db->v4_count == 0 && db->v6_count == 0))
        return ESP_ERR_INVALID_ARG;
    if (db->v4_count && !db->v4) return ESP_ERR_INVALID_ARG;
    if (db->v6_count && !db->v6) return ESP_ERR_INVALID_ARG;

    char tmp[256];
    int n = snprintf(tmp, sizeof tmp, "%s.tmp", path);
    if (n <= 0 || (size_t)n >= sizeof tmp) return ESP_ERR_INVALID_ARG;

    FILE *f = fopen(tmp, "wb");
    if (!f) return ESP_FAIL;

    uint8_t hdr[GEOIP_HEADER_SIZE];
    wr_le32(hdr, GEOIP_MAGIC);
    wr_le32(hdr + 4, db->v4_count);
    wr_le32(hdr + 8, db->v6_count);

    bool ok = fwrite(hdr, 1, sizeof hdr, f) == sizeof hdr;
    if (ok && db->v4_count) {
        size_t bytes = (size_t)db->v4_count * GEOIP_V4_ENTRY;
        ok = fwrite(db->v4, 1, bytes, f) == bytes;
    }
    if (ok && db->v6_count) {
        size_t bytes = (size_t)db->v6_count * GEOIP_V6_ENTRY;
        ok = fwrite(db->v6, 1, bytes, f) == bytes;
    }
    if (ok && fflush(f) != 0) ok = false;
    if (fclose(f) != 0) ok = false;
    if (!ok || rename(tmp, path) != 0) {
        remove(tmp);
        return ESP_FAIL;
    }
    return ESP_OK;
}

esp_err_t geoip_blob_write_raw_path(const char *path, const uint8_t *buf, size_t len)
{
    if (!path || !*path || !geoip_blob_validate(buf, len, NULL, NULL))
        return ESP_ERR_INVALID_ARG;

    char tmp[256];
    int n = snprintf(tmp, sizeof tmp, "%s.tmp", path);
    if (n <= 0 || (size_t)n >= sizeof tmp) return ESP_ERR_INVALID_ARG;

    FILE *f = fopen(tmp, "wb");
    if (!f) return ESP_FAIL;

    bool ok = fwrite(buf, 1, len, f) == len;
    if (ok && fflush(f) != 0) ok = false;
    if (fclose(f) != 0) ok = false;
    if (!ok || rename(tmp, path) != 0) {
        remove(tmp);
        return ESP_FAIL;
    }
    return ESP_OK;
}

esp_err_t geoip_load_from_blob(const uint8_t *buf, size_t len, bool from_file, geoip_db_t *out)
{
    if (!out) return ESP_ERR_INVALID_ARG;
    memset(out, 0, sizeof *out);
    uint32_t v4 = 0, v6 = 0;
    if (!geoip_blob_validate(buf, len, &v4, &v6)) return ESP_ERR_INVALID_ARG;

    uint8_t *copy = geoip_realloc(NULL, len);
    if (!copy) return ESP_ERR_NO_MEM;
    memcpy(copy, buf, len);
    out->v4_count = v4;
    out->v6_count = v6;
    out->v4 = v4 ? copy + GEOIP_HEADER_SIZE : NULL;
    out->v6 = v6 ? copy + GEOIP_HEADER_SIZE + (size_t)v4 * GEOIP_V4_ENTRY : NULL;
    out->owned = copy;
    out->from_file = from_file;
    return ESP_OK;
}

esp_err_t geoip_blob_write(const geoip_db_t *db)
{
    return geoip_blob_write_path(GEOIP_BLOB_PATH, db);
}

void geoip_free(geoip_db_t *db)
{
    if (!db) return;
    free(db->owned);
    memset(db, 0, sizeof *db);
}
