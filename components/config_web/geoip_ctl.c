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

const char *geoip_update_run(const char *req_url, const char *current_url, const char *blob_path,
                             geoip_fetch_fn fetch, geoip_save_url_fn save_url,
                             geoip_swap_fn swap, void *ctx)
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
    if (!save_url(url, ctx)) {
        geoip_free(&next);
        return "保存 GEOIP 地址失败";
    }
    next.from_file = true;
    swap(&next, url, ctx);
    return NULL;
}
