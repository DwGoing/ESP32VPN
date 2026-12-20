#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef enum {
    ASYNC_WIFI_IDLE = 0,
    ASYNC_WIFI_CONNECTING,
    ASYNC_WIFI_FAILED,
} async_wifi_state_t;

typedef enum {
    ASYNC_DL_NONE = 0,
    ASYNC_DL_SUB,
    ASYNC_DL_GEOIP,
} async_dl_kind_t;

typedef enum {
    ASYNC_DL_IDLE = 0,
    ASYNC_DL_DOWNLOADING,
    ASYNC_DL_FAILED,
} async_dl_state_t;

typedef struct {
    async_wifi_state_t state;
    char ssid[33];
    char error[96];
} async_wifi_status_t;

typedef struct {
    async_dl_kind_t kind;
    async_dl_state_t state;
    char error[96];
} async_dl_status_t;

typedef struct {
    int http_status;
    const char *error;
} async_start_result_t;

typedef void (*async_task_fn)(void *arg);

// test_running(ctx) is invoked WHILE holding hooks.lock(ctx).
// spawn_*, run_*, and on_*_done are invoked WITHOUT holding hooks.lock(ctx).
typedef struct {
    void *ctx;
    void (*lock)(void *ctx);
    void (*unlock)(void *ctx);
    bool (*test_running)(void *ctx);
    bool (*spawn_wifi)(async_task_fn fn, void *arg, void *ctx);
    bool (*spawn_dl)(async_task_fn fn, void *arg, void *ctx);
    const char *(*run_wifi)(const char *ssid, const char *password, bool from_saved,
                            uint32_t gen, bool *aborted, void *ctx);
    void (*on_wifi_done)(const char *error, bool aborted, void *ctx);
    const char *(*run_sub)(const char *url, bool keep_url, void *ctx);
    const char *(*run_geoip)(const char *url, void *ctx);
    void (*on_dl_done)(async_dl_kind_t kind, const char *error, void *ctx);
    const char *(*run_geoip_ex)(const char *url, bool keep_url, void *ctx);
} async_ops_hooks_t;

typedef struct {
    async_ops_hooks_t hooks;
    async_wifi_status_t wifi;
    uint32_t wifi_gen;
    async_dl_status_t dl;
} async_ops_t;

void async_ops_init(async_ops_t *ops, const async_ops_hooks_t *hooks);

const char *async_wifi_state_str(async_wifi_state_t s);
const char *async_dl_kind_str(async_dl_kind_t k);
const char *async_dl_state_str(async_dl_state_t s);
bool async_sub_url_valid(const char *url);

async_wifi_status_t async_ops_wifi_status(async_ops_t *ops);
async_dl_status_t async_ops_dl_status(async_ops_t *ops);
bool async_ops_wifi_busy(async_ops_t *ops);
bool async_ops_dl_busy(async_ops_t *ops);
uint32_t async_ops_wifi_cancel(async_ops_t *ops);

async_start_result_t async_ops_start_wifi(async_ops_t *ops, const char *ssid,
                                          const char *password, bool from_saved);
async_start_result_t async_ops_start_sub(async_ops_t *ops, const char *req_url,
                                         const char *current_url, bool keep_url);
async_start_result_t async_ops_start_geoip_ex(async_ops_t *ops, const char *req_url,
                                              const char *current_url, bool keep_url);
async_start_result_t async_ops_start_geoip(async_ops_t *ops, const char *req_url,
                                           const char *current_url);
