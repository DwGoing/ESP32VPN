#include "local_portal.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>

static char ascii_lower(char c)
{
    return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
}

static bool ascii_ieq(const char *a, size_t alen, const char *b)
{
    size_t blen = strlen(b);
    if (alen != blen) return false;
    for (size_t i = 0; i < alen; i++) {
        if (ascii_lower(a[i]) != ascii_lower(b[i])) return false;
    }
    return true;
}

static bool ascii_iprefix(const char *s, size_t len, const char *prefix)
{
    size_t plen = strlen(prefix);
    if (len < plen) return false;
    for (size_t i = 0; i < plen; i++) {
        if (ascii_lower(s[i]) != ascii_lower(prefix[i])) return false;
    }
    return true;
}

static const char *find_bytes(const char *hay, size_t hay_len, const char *needle, size_t needle_len)
{
    if (!needle_len || hay_len < needle_len) return NULL;
    size_t limit = hay_len - needle_len;
    for (size_t i = 0; i <= limit; i++) {
        if (hay[i] == needle[0] && memcmp(hay + i, needle, needle_len) == 0)
            return hay + i;
    }
    return NULL;
}

static bool parse_content_length(const char *s, size_t len, size_t *out)
{
    if (!len) return false;
    size_t value = 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < '0' || c > '9') return false;
        size_t digit = (size_t)(c - '0');
        if (value > (SIZE_MAX - digit) / 10) return false;
        value = value * 10 + digit;
    }
    *out = value;
    return true;
}

int local_portal_parse_request_line(const char *line, size_t line_len, local_portal_req_t *out)
{
    if (!line || !out) return 400;
    memset(out, 0, sizeof *out);
    if (memchr(line, '\0', line_len)) return 400;
    if (line_len >= 2 && line[line_len - 2] == '\r' && line[line_len - 1] == '\n')
        line_len -= 2;
    if (!line_len) return 400;

    const char *sp1 = memchr(line, ' ', line_len);
    if (!sp1) return 400;
    size_t mlen = (size_t)(sp1 - line);
    if (mlen < 1 || mlen >= sizeof out->method) return 400;
    for (size_t i = 0; i < mlen; i++) {
        if (line[i] < 'A' || line[i] > 'Z') return 400;
    }
    memcpy(out->method, line, mlen);
    out->method[mlen] = '\0';
    out->head_only = strcmp(out->method, "HEAD") == 0;

    const char *target = sp1 + 1;
    size_t rem = (size_t)((line + line_len) - target);
    const char *sp2 = memchr(target, ' ', rem);
    if (!sp2) return 400;
    size_t target_len = (size_t)(sp2 - target);
    if (!target_len) return 400;
    for (size_t i = 0; i < target_len; i++) {
        unsigned char c = (unsigned char)target[i];
        if (c <= 32 || c >= 127) return 400;
    }
    size_t ver_len = (size_t)((line + line_len) - sp2);
    if (ver_len != 9 || (memcmp(sp2, " HTTP/1.1", 9) && memcmp(sp2, " HTTP/1.0", 9)))
        return 400;

    // Strip #fragment before normalizing authority or copying URI.
    const char *hash = memchr(target, '#', target_len);
    if (hash) target_len = (size_t)(hash - target);
    if (!target_len) return 400;

    const char *norm_ptr = target;
    size_t norm_len = target_len;
    bool prepend_slash = false;
    if (ascii_iprefix(target, target_len, "http://")) {
        const char *auth = target + 7;
        const char *end = target + target_len;
        const char *p = auth;
        while (p < end && *p != '/' && *p != '?') p++;
        if (p == auth) return 400;
        if (p == end) {
            norm_ptr = "/";
            norm_len = 1;
        } else if (*p == '?') {
            norm_ptr = p;
            norm_len = (size_t)(end - p);
            prepend_slash = true;
        } else {
            norm_ptr = p;
            norm_len = (size_t)(end - p);
        }
    } else if (target[0] != '/') {
        return 400;
    }

    size_t total_len = norm_len + (prepend_slash ? 1u : 0u);
    if (total_len >= LOCAL_PORTAL_MAX_URI) return 414;
    if (prepend_slash) {
        out->uri[0] = '/';
        memcpy(out->uri + 1, norm_ptr, norm_len);
    } else {
        memcpy(out->uri, norm_ptr, norm_len);
    }
    out->uri[total_len] = '\0';

    const char *q = memchr(out->uri, '?', total_len);
    size_t path_len = q ? (size_t)(q - out->uri) : total_len;
    memcpy(out->path, out->uri, path_len);
    out->path[path_len] = '\0';
    return 0;
}

int local_portal_parse_headers(const char *hdrs, size_t hdrs_len, local_portal_req_t *out)
{
    if (!out) return 400;
    if (!hdrs_len) return 0;
    if (!hdrs || memchr(hdrs, '\0', hdrs_len)) return 400;

    size_t pos = 0;
    while (pos < hdrs_len) {
        const char *nl = find_bytes(hdrs + pos, hdrs_len - pos, "\r\n", 2);
        size_t line_len = nl ? (size_t)(nl - (hdrs + pos)) : (hdrs_len - pos);
        const char *line = hdrs + pos;
        if (line_len == 0) break;

        const char *colon = memchr(line, ':', line_len);
        if (!colon || colon == line) return 400;
        size_t name_len = (size_t)(colon - line);
        for (size_t i = 0; i < name_len; i++) {
            unsigned char c = (unsigned char)line[i];
            if (c <= 32 || c >= 127) return 400;
        }
        const char *val = colon + 1;
        size_t vlen = line_len - name_len - 1;
        while (vlen && (*val == ' ' || *val == '\t')) {
            val++;
            vlen--;
        }
        while (vlen && (val[vlen - 1] == ' ' || val[vlen - 1] == '\t')) {
            vlen--;
        }

        if (ascii_ieq(line, name_len, "Transfer-Encoding")) {
            return 400;
        } else if (ascii_ieq(line, name_len, "Content-Length")) {
            size_t cl = 0;
            if (!parse_content_length(val, vlen, &cl)) return 400;
            if (out->has_content_length && out->content_length != cl) return 400;
            if (cl > LOCAL_PORTAL_MAX_BODY) return 413;
            out->has_content_length = true;
            out->content_length = cl;
        } else if (ascii_ieq(line, name_len, "Content-Type")) {
            size_t copy = vlen < sizeof out->content_type - 1 ? vlen : sizeof out->content_type - 1;
            memcpy(out->content_type, val, copy);
            out->content_type[copy] = '\0';
        } else if (ascii_ieq(line, name_len, "Expect")) {
            if (ascii_ieq(val, vlen, "100-continue"))
                out->expect_continue = true;
        }

        if (!nl) break;
        pos += line_len + 2;
    }
    return 0;
}

static bool is_post_path(const char *path)
{
    static const char *const post_paths[] = {
        "/save",
        "/api/test",
        "/api/select",
        "/api/egress",
        "/api/gproxy",
        "/api/ap",
        "/api/geoip",
        "/api/sta",
        "/api/sta_disc",
        "/api/wifi_del",
    };
    for (size_t i = 0; i < sizeof post_paths / sizeof post_paths[0]; i++) {
        if (!strcmp(path, post_paths[i])) return true;
    }
    return false;
}

local_portal_route_t local_portal_match_route(const char *method, const char *path)
{
    if (!method || !path) return LOCAL_ROUTE_NOT_FOUND;
    bool is_get = !strcmp(method, "GET");
    bool is_head = !strcmp(method, "HEAD");
    bool is_post = !strcmp(method, "POST");

    if (!strcmp(path, "/"))
        return (is_get || is_head) ? LOCAL_ROUTE_INDEX : LOCAL_ROUTE_METHOD_NOT_ALLOWED;
    if (!strcmp(path, "/app.js"))
        return (is_get || is_head) ? LOCAL_ROUTE_APP_JS : LOCAL_ROUTE_METHOD_NOT_ALLOWED;
    if (!strcmp(path, "/api/nodes") || !strcmp(path, "/api/status"))
        return (is_get || is_head) ? LOCAL_ROUTE_STATUS : LOCAL_ROUTE_METHOD_NOT_ALLOWED;
    if (!strcmp(path, "/api/egress/probe"))
        return is_get ? LOCAL_ROUTE_EGRESS_PROBE : LOCAL_ROUTE_METHOD_NOT_ALLOWED;
    if (is_post_path(path))
        return is_post ? LOCAL_ROUTE_POST_API : LOCAL_ROUTE_METHOD_NOT_ALLOWED;
    return LOCAL_ROUTE_NOT_FOUND;
}

size_t local_portal_format_response_head(char *buf, size_t cap, const char *status_text,
                                         const char *content_type, size_t content_length,
                                         bool no_store, bool frame_deny)
{
    if (!buf || !cap || !status_text) return 0;
    int n = snprintf(buf, cap,
                     "HTTP/1.1 %s\r\n"
                     "%s%s%s"
                     "Content-Length: %zu\r\n"
                     "%s%s"
                     "Connection: close\r\n\r\n",
                     status_text,
                     content_type ? "Content-Type: " : "",
                     content_type ? content_type : "",
                     content_type ? "\r\n" : "",
                     content_length,
                     no_store ? "Cache-Control: no-store\r\n" : "",
                     frame_deny ? "X-Frame-Options: DENY\r\n" : "");
    if (n < 0 || (size_t)n >= cap) return 0;
    return (size_t)n;
}

int local_portal_send_all(int fd, const void *data, size_t len)
{
    const uint8_t *p = data;
    while (len) {
        ssize_t n = send(fd, p, len, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return -1;
        p += (size_t)n;
        len -= (size_t)n;
    }
    return 0;
}

int local_portal_write_response(int fd, const char *status_text, const char *content_type,
                                const void *body, size_t body_len, bool no_store,
                                bool frame_deny, bool head_only)
{
    char head[384];
    size_t hlen = local_portal_format_response_head(head, sizeof head, status_text,
                                                    content_type, body_len, no_store, frame_deny);
    if (!hlen) return -1;
    if (local_portal_send_all(fd, head, hlen)) return -1;
    if (!head_only && body && body_len)
        return local_portal_send_all(fd, body, body_len);
    return 0;
}

int local_portal_read_request(int fd, const uint8_t *first_line, size_t first_line_len,
                              local_portal_req_t *req, char **body_out, size_t *body_len_out,
                              void *(*alloc_fn)(size_t))
{
    if (!req || !body_out || !body_len_out) return 400;
    memset(req, 0, sizeof *req);
    *body_out = NULL;
    *body_len_out = 0;
    void *(*alloc)(size_t) = alloc_fn ? alloc_fn : malloc;

    bool have_first = (first_line != NULL && first_line_len > 0);
    if (have_first) {
        int rc = local_portal_parse_request_line((const char *)first_line, first_line_len, req);
        if (rc) return rc;
    }

    char *hdr_buf = alloc(LOCAL_PORTAL_MAX_HDR);
    if (!hdr_buf) return 500;

    size_t used = 0;
    size_t hdr_start = 0;
    size_t hdr_block_len = 0;
    size_t hdr_end = 0;
    bool got_hdrs = false;
    int result = -1;

    while (!got_hdrs) {
        if (used >= LOCAL_PORTAL_MAX_HDR) {
            result = 431;
            goto fail;
        }
        ssize_t n = recv(fd, hdr_buf + used, LOCAL_PORTAL_MAX_HDR - used, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            result = -1;
            goto fail;
        }
        used += (size_t)n;

        if (!have_first) {
            const char *eol = find_bytes(hdr_buf, used, "\r\n", 2);
            if (!eol) continue;
            size_t line_len = (size_t)(eol - hdr_buf);
            int rc = local_portal_parse_request_line(hdr_buf, line_len, req);
            if (rc) {
                result = rc;
                goto fail;
            }
            have_first = true;
            hdr_start = line_len + 2;
        }

        size_t rem = used - hdr_start;
        if (rem >= 2 && hdr_buf[hdr_start] == '\r' && hdr_buf[hdr_start + 1] == '\n') {
            hdr_block_len = 0;
            hdr_end = hdr_start + 2;
            got_hdrs = true;
        } else {
            const char *end = find_bytes(hdr_buf + hdr_start, rem, "\r\n\r\n", 4);
            if (end) {
                hdr_block_len = (size_t)(end - (hdr_buf + hdr_start));
                hdr_end = hdr_start + hdr_block_len + 4;
                got_hdrs = true;
            }
        }
    }

    int hrc = local_portal_parse_headers(hdr_buf + hdr_start, hdr_block_len, req);
    if (hrc) {
        result = hrc;
        goto fail;
    }

    if (req->content_length > 0) {
        const char *leftover = hdr_buf + hdr_end;
        size_t leftover_len = used - hdr_end;
        if (req->expect_continue && leftover_len == 0) {
            static const char cont[] = "HTTP/1.1 100 Continue\r\n\r\n";
            if (local_portal_send_all(fd, cont, sizeof cont - 1)) {
                result = -1;
                goto fail;
            }
        }
        char *body = alloc(req->content_length + 1);
        if (!body) {
            result = 500;
            goto fail;
        }
        size_t got = leftover_len < req->content_length ? leftover_len : req->content_length;
        if (got) memcpy(body, leftover, got);
        while (got < req->content_length) {
            ssize_t n = recv(fd, body + got, req->content_length - got, 0);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) {
                free(body);
                result = -1;
                goto fail;
            }
            got += (size_t)n;
        }
        body[req->content_length] = '\0';
        *body_out = body;
        *body_len_out = req->content_length;
    }

    free(hdr_buf);
    return 0;

fail:
    free(hdr_buf);
    return result;
}
