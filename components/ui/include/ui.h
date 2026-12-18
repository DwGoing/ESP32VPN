#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

typedef enum { PAGE_STATUS = 0 } ui_page_t;
typedef enum {
    UI_FLAG_NONE = 0,
    UI_FLAG_SG,
    UI_FLAG_JP,
    UI_FLAG_IN,
    UI_FLAG_CA,
    UI_FLAG_HK,
    UI_FLAG_TW,
    UI_FLAG_US,
    UI_FLAG_KR,
    UI_FLAG_DE,
    UI_FLAG_FR,
    UI_FLAG_AU,
    UI_FLAG_GB,
    UI_FLAG_COUNT
} ui_flag_t;
typedef struct {
    int vpn_up, usb_link, latency_ms;
    char node_type[8], node_name[96], sta_ssid[33], ip[16], usb_ip[16], ap_ssid[32], ap_key[16], last_error[96];
    bool sta_up, ap, ready, wifi_egress, gproxy;
    uint16_t proxy_port;
    uint32_t uptime_s;
    double up_mbps, down_mbps;
} ui_status_t;

ui_flag_t ui_node_flag(const char *node_name);
const char *ui_flag_code(ui_flag_t flag);
bool ui_font_has_codepoint(uint32_t cp);
size_t ui_font_glyph_count(void);
void ui_format_mbps(double mbps, char *out, size_t size);
void ui_format_uptime(uint32_t sec, char *out, size_t size);
void ui_format_rtt(int latency_ms, char *out, size_t size);
void ui_format_usb_addr(const char *usb_ip, uint16_t port, char *out, size_t size);
void ui_format_wifi_status(bool ap, bool sta_up, char *out, size_t size);
void ui_format_node_name(const char *in, char *out, size_t size);
esp_err_t ui_set_provider(ui_status_t (*status_fn)(void));
void ui_screen_start(void);
