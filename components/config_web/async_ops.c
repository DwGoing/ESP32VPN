#include "async_ops.h"
#include "geoip_ctl.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    async_ops_t *ops;
    char ssid[33];
    char password[64];
    bool from_saved;
    uint32_t gen;
} wifi_job_t;

typedef struct {
    async_ops_t *ops;
    async_dl_kind_t kind;
    char url[1025];
    bool keep_url;
} dl_job_t;

static void copy_str(char *dst, size_t cap, const char *src)
{
    if (!dst || !cap) return;
    snprintf(dst, cap, "%s", src ? src : "");
}

static void ops_lock(async_ops_t *ops)
{
    if (ops->hooks.lock) ops->hooks.lock(ops->hooks.ctx);
}

static void ops_unlock(async_ops_t *ops)
{
    if (ops->hooks.unlock) ops->hooks.unlock(ops->hooks.ctx);
}

void async_ops_init(async_ops_t *ops, const async_ops_hooks_t *hooks)
{
    memset(ops, 0, sizeof *ops);
    if (hooks) ops->hooks = *hooks;
}

const char *async_wifi_state_str(async_wifi_state_t s)
{
    switch (s) {
    case ASYNC_WIFI_CONNECTING: return "connecting";
    case ASYNC_WIFI_FAILED: return "failed";
    default: return "idle";
    }
}

const char *async_dl_kind_str(async_dl_kind_t k)
{
    switch (k) {
    case ASYNC_DL_SUB: return "sub";
    case ASYNC_DL_GEOIP: return "geoip";
    default: return NULL;
    }
}

const char *async_dl_state_str(async_dl_state_t s)
{
    switch (s) {
    case ASYNC_DL_DOWNLOADING: return "downloading";
    case ASYNC_DL_FAILED: return "failed";
    default: return "idle";
    }
}

bool async_sub_url_valid(const char *url)
{
    if (!url || !*url || strlen(url) > 1024) return false;
    return !strncmp(url, "http://", 7) || !strncmp(url, "https://", 8);
}

async_wifi_status_t async_ops_wifi_status(async_ops_t *ops)
{
    ops_lock(ops);
    async_wifi_status_t st = ops->wifi;
    ops_unlock(ops);
    return st;
}

async_dl_status_t async_ops_dl_status(async_ops_t *ops)
{
    ops_lock(ops);
    async_dl_status_t st = ops->dl;
    ops_unlock(ops);
    return st;
}

bool async_ops_wifi_busy(async_ops_t *ops)
{
    ops_lock(ops);
    bool busy = ops->wifi.state == ASYNC_WIFI_CONNECTING;
    ops_unlock(ops);
    return busy;
}

bool async_ops_dl_busy(async_ops_t *ops)
{
    ops_lock(ops);
    bool busy = ops->dl.state == ASYNC_DL_DOWNLOADING;
    ops_unlock(ops);
    return busy;
}

uint32_t async_ops_wifi_cancel(async_ops_t *ops)
{
    ops_lock(ops);
    uint32_t gen = ++ops->wifi_gen;
    ops->wifi.state = ASYNC_WIFI_IDLE;
    ops->wifi.ssid[0] = '\0';
    ops->wifi.error[0] = '\0';
    ops_unlock(ops);
    return gen;
}

static void wifi_worker(void *arg)
{
    wifi_job_t *job = arg;
    async_ops_t *ops = job->ops;
    bool aborted = false;
    const char *err = NULL;
    if (ops->hooks.run_wifi) {
        err = ops->hooks.run_wifi(job->ssid, job->password, job->from_saved,
                                  job->gen, &aborted, ops->hooks.ctx);
    }
    ops_lock(ops);
    bool current = (ops->wifi_gen == job->gen);
    if (current) {
        if (aborted || !err) {
            ops->wifi.state = ASYNC_WIFI_IDLE;
            ops->wifi.ssid[0] = '\0';
            ops->wifi.error[0] = '\0';
        } else {
            ops->wifi.state = ASYNC_WIFI_FAILED;
            copy_str(ops->wifi.ssid, sizeof ops->wifi.ssid, job->ssid);
            copy_str(ops->wifi.error, sizeof ops->wifi.error, err);
        }
    }
    ops_unlock(ops);
    bool effective_aborted = aborted || !current;
    if (ops->hooks.on_wifi_done) {
        ops->hooks.on_wifi_done(effective_aborted ? NULL : err, effective_aborted, ops->hooks.ctx);
    }
    free(job);
}

static void dl_worker(void *arg)
{
    dl_job_t *job = arg;
    async_ops_t *ops = job->ops;
    const char *err = NULL;
    if (job->kind == ASYNC_DL_SUB && ops->hooks.run_sub) {
        err = ops->hooks.run_sub(job->url, job->keep_url, ops->hooks.ctx);
    } else if (job->kind == ASYNC_DL_GEOIP) {
        if (ops->hooks.run_geoip_ex)
            err = ops->hooks.run_geoip_ex(job->url, job->keep_url, ops->hooks.ctx);
        else if (ops->hooks.run_geoip)
            err = ops->hooks.run_geoip(job->url, ops->hooks.ctx);
    }
    if (ops->hooks.on_dl_done) {
        ops->hooks.on_dl_done(job->kind, err, ops->hooks.ctx);
    }
    ops_lock(ops);
    if (err) {
        ops->dl.kind = job->kind;
        ops->dl.state = ASYNC_DL_FAILED;
        copy_str(ops->dl.error, sizeof ops->dl.error, err);
    } else {
        ops->dl.kind = ASYNC_DL_NONE;
        ops->dl.state = ASYNC_DL_IDLE;
        ops->dl.error[0] = '\0';
    }
    ops_unlock(ops);
    free(job);
}

async_start_result_t async_ops_start_wifi(async_ops_t *ops, const char *ssid,
                                          const char *password, bool from_saved)
{
    if (!ssid || !*ssid || strlen(ssid) > 32 || !password || strlen(password) > 63) {
        return (async_start_result_t){422, "请检查网络名称和密码"};
    }
    wifi_job_t *job = calloc(1, sizeof *job);
    if (!job) return (async_start_result_t){500, "任务内存不足"};
    job->ops = ops;
    copy_str(job->ssid, sizeof job->ssid, ssid);
    copy_str(job->password, sizeof job->password, password);
    job->from_saved = from_saved;

    ops_lock(ops);
    if (ops->wifi.state == ASYNC_WIFI_CONNECTING) {
        ops_unlock(ops);
        free(job);
        return (async_start_result_t){409, "Wi-Fi 连接进行中"};
    }
    uint32_t gen = ++ops->wifi_gen;
    job->gen = gen;
    ops->wifi.state = ASYNC_WIFI_CONNECTING;
    copy_str(ops->wifi.ssid, sizeof ops->wifi.ssid, ssid);
    ops->wifi.error[0] = '\0';
    ops_unlock(ops);

    bool spawned = ops->hooks.spawn_wifi && ops->hooks.spawn_wifi(wifi_worker, job, ops->hooks.ctx);
    if (!spawned) {
        free(job);
        ops_lock(ops);
        if (ops->wifi_gen == gen) {
            ops->wifi.state = ASYNC_WIFI_FAILED;
            copy_str(ops->wifi.ssid, sizeof ops->wifi.ssid, ssid);
            copy_str(ops->wifi.error, sizeof ops->wifi.error, "任务内存不足");
        }
        ops_unlock(ops);
        return (async_start_result_t){500, "任务内存不足"};
    }
    return (async_start_result_t){202, NULL};
}

static async_start_result_t start_dl(async_ops_t *ops, async_dl_kind_t kind, const char *url,
                                     bool keep_url, const char *busy_test_err)
{
    dl_job_t *job = calloc(1, sizeof *job);
    if (!job) return (async_start_result_t){500, "任务内存不足"};
    job->ops = ops;
    job->kind = kind;
    copy_str(job->url, sizeof job->url, url);
    job->keep_url = keep_url;

    ops_lock(ops);
    if (ops->dl.state == ASYNC_DL_DOWNLOADING) {
        ops_unlock(ops);
        free(job);
        return (async_start_result_t){409, "同步进行中"};
    }
    if (ops->hooks.test_running && ops->hooks.test_running(ops->hooks.ctx)) {
        ops_unlock(ops);
        free(job);
        return (async_start_result_t){409, busy_test_err};
    }
    ops->dl.kind = kind;
    ops->dl.state = ASYNC_DL_DOWNLOADING;
    ops->dl.error[0] = '\0';
    ops_unlock(ops);

    bool spawned = ops->hooks.spawn_dl && ops->hooks.spawn_dl(dl_worker, job, ops->hooks.ctx);
    if (!spawned) {
        free(job);
        ops_lock(ops);
        ops->dl.kind = kind;
        ops->dl.state = ASYNC_DL_FAILED;
        copy_str(ops->dl.error, sizeof ops->dl.error, "任务内存不足");
        ops_unlock(ops);
        return (async_start_result_t){500, "任务内存不足"};
    }
    return (async_start_result_t){202, NULL};
}

async_start_result_t async_ops_start_sub(async_ops_t *ops, const char *req_url,
                                         const char *current_url, bool keep_url)
{
    const char *chosen = (req_url && *req_url) ? req_url : current_url;
    if (!async_sub_url_valid(chosen)) {
        return (async_start_result_t){422, "请输入 HTTP 或 HTTPS 订阅链接"};
    }
    return start_dl(ops, ASYNC_DL_SUB, chosen, keep_url, "请等待测试结束再保存配置");
}

async_start_result_t async_ops_start_geoip_ex(async_ops_t *ops, const char *req_url,
                                              const char *current_url, bool keep_url)
{
    char url[1025];
    const char *chosen = (req_url && *req_url) ? req_url : current_url;
    if (chosen && *chosen && strlen(chosen) > 1024) {
        return (async_start_result_t){422, "请输入 HTTP 或 HTTPS GEOIP 链接"};
    }
    geoip_url_resolve(chosen, url, sizeof url);
    if (!geoip_url_valid(url)) {
        return (async_start_result_t){422, "请输入 HTTP 或 HTTPS GEOIP 链接"};
    }
    return start_dl(ops, ASYNC_DL_GEOIP, url, keep_url, "请等待测试结束再保存 GEOIP");
}

async_start_result_t async_ops_start_geoip(async_ops_t *ops, const char *req_url,
                                           const char *current_url)
{
    return async_ops_start_geoip_ex(ops, req_url, current_url, false);
}
