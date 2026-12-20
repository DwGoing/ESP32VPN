#pragma once
#include "geoip.h"
#include <stdbool.h>
#include <stddef.h>

typedef const char *(*geoip_fetch_fn)(const char *url, char **text_out, size_t *len_out, void *ctx);
typedef bool (*geoip_save_url_fn)(const char *url, void *ctx);
typedef void (*geoip_swap_fn)(const geoip_db_t *next, const char *url, void *ctx);
typedef bool (*geoip_backup_load_fn)(uint8_t **buf_out, size_t *len_out, void *ctx);
typedef bool (*geoip_backup_save_fn)(const uint8_t *buf, size_t len, void *ctx);
typedef void (*geoip_backup_clear_fn)(void *ctx);

typedef enum {
    GEOIP_RECOVER_EXISTING = 0,
    GEOIP_RECOVER_FROM_BACKUP,
    GEOIP_RECOVER_FROM_EMBEDDED,
    GEOIP_RECOVER_BACKUP_MEM_ONLY,
    GEOIP_RECOVER_EMBEDDED_FALLBACK,
} geoip_recover_result_t;

void geoip_url_resolve(const char *stored, char *out, size_t cap);
bool geoip_url_valid(const char *url);
const char *geoip_recover_result_str(geoip_recover_result_t r);
esp_err_t geoip_overlay_recover(const char *blob_path, geoip_backup_load_fn load_backup,
                                void *ctx, geoip_db_t *out, geoip_recover_result_t *result_out);
bool geoip_overlay_backup_persist(const geoip_db_t *db, size_t max_bytes,
                                  geoip_backup_save_fn save, geoip_backup_clear_fn clear,
                                  void *ctx);
const char *geoip_update_run_ex(const char *req_url, const char *current_url, bool keep_url,
                                const char *blob_path, geoip_fetch_fn fetch,
                                geoip_save_url_fn save_url, geoip_swap_fn swap, void *ctx);
const char *geoip_update_run(const char *req_url, const char *current_url, const char *blob_path,
                             geoip_fetch_fn fetch, geoip_save_url_fn save_url,
                             geoip_swap_fn swap, void *ctx);
