#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    LOCAL_PORTAL_MAX_URI = 512,
    LOCAL_PORTAL_MAX_HDR = 8192,
    LOCAL_PORTAL_MAX_BODY = 36864,
};

typedef enum {
    LOCAL_ROUTE_INDEX = 0,
    LOCAL_ROUTE_APP_JS,
    LOCAL_ROUTE_STATUS,
    LOCAL_ROUTE_EGRESS_PROBE,
    LOCAL_ROUTE_POST_API,
    LOCAL_ROUTE_NOT_FOUND,
    LOCAL_ROUTE_METHOD_NOT_ALLOWED,
} local_portal_route_t;

typedef struct {
    char method[16];
    char uri[LOCAL_PORTAL_MAX_URI];
    char path[LOCAL_PORTAL_MAX_URI];
    char content_type[64];
    size_t content_length;
    bool has_content_length;
    bool expect_continue;
    bool head_only;
} local_portal_req_t;

int local_portal_parse_request_line(const char *line, size_t line_len, local_portal_req_t *out);
int local_portal_parse_headers(const char *hdrs, size_t hdrs_len, local_portal_req_t *out);
local_portal_route_t local_portal_match_route(const char *method, const char *path);
size_t local_portal_format_response_head(char *buf, size_t cap, const char *status_text,
                                         const char *content_type, size_t content_length,
                                         bool no_store, bool frame_deny);
int local_portal_send_all(int fd, const void *data, size_t len);
int local_portal_write_response(int fd, const char *status_text, const char *content_type,
                                const void *body, size_t body_len, bool no_store,
                                bool frame_deny, bool head_only);
int local_portal_read_request(int fd, const uint8_t *first_line, size_t first_line_len,
                              local_portal_req_t *req, char **body_out, size_t *body_len_out,
                              void *(*alloc_fn)(size_t));
