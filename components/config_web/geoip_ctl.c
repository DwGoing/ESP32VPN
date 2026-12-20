#include "geoip_ctl.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void geoip_url_resolve(const char *stored, char *out, size_t cap)
{
    if (!out || !cap) return;
    const char *src = (stored && *stored) ? stored : GEOIP_DEFAULT_URL;
    snprintf(out, cap, "%s", src);
}

bool geoip_url_valid(const char *url)
{
    if (!url || !*url || strlen(url) > 1024) return false;
    return !strncmp(url, "http://", 7) || !strncmp(url, "https://", 8);
}

const char *geoip_recover_result_str(geoip_recover_result_t r)
{
    switch (r) {
    case GEOIP_RECOVER_EXISTING:          return "existing";
    case GEOIP_RECOVER_FROM_BACKUP:       return "backup";
    case GEOIP_RECOVER_FROM_EMBEDDED:     return "embedded";
    case GEOIP_RECOVER_BACKUP_MEM_ONLY:   return "backup_mem";
    case GEOIP_RECOVER_EMBEDDED_FALLBACK: return "embedded_fallback";
    }
    return "embedded_fallback";
}

esp_err_t geoip_overlay_recover(const char *blob_path, geoip_backup_load_fn load_backup,
                                void *ctx, geoip_db_t *out, geoip_recover_result_t *result_out)
{
    if (!blob_path || !out) return ESP_ERR_INVALID_ARG;
    memset(out, 0, sizeof *out);

    geoip_db_t cur = {0};
    esp_err_t rc = geoip_load_path(blob_path, &cur);
    if (rc != ESP_OK) return rc;
    if (cur.from_file) {
        *out = cur;
        if (result_out) *result_out = GEOIP_RECOVER_EXISTING;
        return ESP_OK;
    }

    if (load_backup) {
        uint8_t *bk = NULL;
        size_t bk_len = 0;
        if (load_backup(&bk, &bk_len, ctx) && bk &&
            geoip_blob_validate(bk, bk_len, NULL, NULL)) {
            geoip_db_t reloaded = {0};
            if (geoip_blob_write_raw_path(blob_path, bk, bk_len) == ESP_OK &&
                geoip_load_path(blob_path, &reloaded) == ESP_OK &&
                reloaded.from_file) {
                free(bk);
                geoip_free(&cur);
                *out = reloaded;
                if (result_out) *result_out = GEOIP_RECOVER_FROM_BACKUP;
                return ESP_OK;
            }
            geoip_free(&reloaded);

            geoip_db_t mem = {0};
            if (geoip_load_from_blob(bk, bk_len, false, &mem) == ESP_OK) {
                free(bk);
                geoip_free(&cur);
                *out = mem;
                if (result_out) *result_out = GEOIP_RECOVER_BACKUP_MEM_ONLY;
                return ESP_OK;
            }
        }
        free(bk);
    }

    geoip_db_t reloaded = {0};
    if (geoip_blob_write_raw_path(blob_path, geoip_embedded_blob, geoip_embedded_blob_len) == ESP_OK &&
        geoip_load_path(blob_path, &reloaded) == ESP_OK &&
        reloaded.from_file) {
        geoip_free(&cur);
        *out = reloaded;
        if (result_out) *result_out = GEOIP_RECOVER_FROM_EMBEDDED;
        return ESP_OK;
    }
    geoip_free(&reloaded);

    *out = cur;
    if (result_out) *result_out = GEOIP_RECOVER_EMBEDDED_FALLBACK;
    return ESP_OK;
}

bool geoip_overlay_backup_persist(const geoip_db_t *db, size_t max_bytes,
                                  geoip_backup_save_fn save, geoip_backup_clear_fn clear,
                                  void *ctx)
{
    size_t sz = geoip_blob_size(db);
    if (!sz) return false;
    if (max_bytes > 0 && sz > max_bytes) {
        if (clear) clear(ctx);
        return false;
    }
    uint8_t *buf = malloc(sz);
    if (!buf) {
        if (clear) clear(ctx);
        return false;
    }
    size_t len = 0;
    bool ok = geoip_blob_serialize(db, buf, sz, &len) == ESP_OK &&
              save && save(buf, len, ctx);
    free(buf);
    if (!ok && clear) clear(ctx);
    return ok;
}

const char *geoip_update_run_ex(const char *req_url, const char *current_url, bool keep_url,
                                const char *blob_path, geoip_fetch_fn fetch,
                                geoip_save_url_fn save_url, geoip_swap_fn swap, void *ctx)
{
    if (!blob_path || !fetch || !save_url || !swap) return "内部配置错误";
    char url[1025];
    const char *chosen = (req_url && *req_url) ? req_url : current_url;
    geoip_url_resolve(chosen, url, sizeof url);
    if (!geoip_url_valid(url)) return "请输入 HTTP 或 HTTPS GEOIP 链接";

    char *text = NULL;
    size_t text_len = 0;
    const char *err = fetch(url, &text, &text_len, ctx);
    if (err) {
        free(text);
        return err;
    }

    geoip_db_t next = {0};
    esp_err_t rc = geoip_parse_text(text ? text : "", text_len, &next);
    free(text);
    if (rc == ESP_ERR_NO_MEM) {
        geoip_free(&next);
        return "内存不足";
    }
    if (rc != ESP_OK || (next.v4_count == 0 && next.v6_count == 0)) {
        geoip_free(&next);
        return "GEOIP 内容空或格式错误";
    }
    if (geoip_blob_write_path(blob_path, &next) != ESP_OK) {
        geoip_free(&next);
        return "保存 GEOIP 失败";
    }
    if (keep_url)
        geoip_url_resolve(current_url, url, sizeof url);
    if (!save_url(url, ctx)) {
        geoip_free(&next);
        return "保存 GEOIP 地址失败";
    }
    next.from_file = true;
    swap(&next, url, ctx);
    return NULL;
}

const char *geoip_update_run(const char *req_url, const char *current_url, const char *blob_path,
                             geoip_fetch_fn fetch, geoip_save_url_fn save_url,
                             geoip_swap_fn swap, void *ctx)
{
    return geoip_update_run_ex(req_url, current_url, false, blob_path,
                               fetch, save_url, swap, ctx);
}
