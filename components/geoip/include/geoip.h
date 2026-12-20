#pragma once
#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define GEOIP_MAGIC       0x47454F31u /* "GEO1" */
#define GEOIP_HEADER_SIZE 12u
#define GEOIP_V4_ENTRY    8u
#define GEOIP_V6_ENTRY    24u
#define GEOIP_DEFAULT_URL "https://raw.githubusercontent.com/Loyalsoldier/geoip/release/text/cn.txt"
#define GEOIP_BLOB_PATH   "/www/geoip.blob"

extern const uint8_t geoip_embedded_blob[];
extern const size_t geoip_embedded_blob_len;

typedef struct {
    uint32_t v4_count, v6_count;
    const uint8_t *v4, *v6;
    uint8_t *owned;
    bool from_file;
} geoip_db_t;

typedef struct {
    uint8_t bytes[16];
    uint8_t len; /* 4 = IPv4, 16 = IPv6 */
} geoip_ip_t;

esp_err_t geoip_parse_text(const char *text, size_t len, geoip_db_t *out);
bool geoip_lookup(const geoip_db_t *db, const geoip_ip_t *ip);
esp_err_t geoip_load(geoip_db_t *out);
esp_err_t geoip_load_path(const char *path, geoip_db_t *out);
esp_err_t geoip_blob_write(const geoip_db_t *db);
esp_err_t geoip_blob_write_path(const char *path, const geoip_db_t *db);
bool geoip_blob_valid_path(const char *path);
bool geoip_blob_validate(const uint8_t *buf, size_t len, uint32_t *v4_out, uint32_t *v6_out);
size_t geoip_blob_size(const geoip_db_t *db);
esp_err_t geoip_blob_serialize(const geoip_db_t *db, uint8_t *out, size_t cap, size_t *len_out);
esp_err_t geoip_blob_write_raw_path(const char *path, const uint8_t *buf, size_t len);
esp_err_t geoip_load_from_blob(const uint8_t *buf, size_t len, bool from_file, geoip_db_t *out);
void geoip_free(geoip_db_t *db);
