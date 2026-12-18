#pragma once
#include "geoip.h"
#include <stdbool.h>
#include <stddef.h>

typedef const char *(*geoip_fetch_fn)(const char *url, char **text_out, size_t *len_out, void *ctx);
typedef bool (*geoip_save_url_fn)(const char *url, void *ctx);
typedef void (*geoip_swap_fn)(const geoip_db_t *next, const char *url, void *ctx);

void geoip_url_resolve(const char *stored, char *out, size_t cap);
bool geoip_url_valid(const char *url);
const char *geoip_update_run(const char *req_url, const char *current_url, const char *blob_path,
                             geoip_fetch_fn fetch, geoip_save_url_fn save_url,
                             geoip_swap_fn swap, void *ctx);
