#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "subparse.h"
#include "routing.h"
#include "geoip.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

esp_err_t config_web_start(node_list_t *out_nodes);
bool config_proxy_client(int fd);
void config_serve_local_portal(int fd, const uint8_t *first_line, size_t first_line_len);
bool config_current_node(node_t *out, bool *via_wifi);
const rule_list_t *config_rules(SemaphoreHandle_t *guard);
const geoip_db_t *config_geoip(void);
const bool *config_gproxy(void);
typedef struct {
    bool connected, portal, wifi_egress;
    int latency_ms;
    char node_type[8], node[96], ssid[33], ip[16], ap_ssid[32], ap_key[16], error[96];
} config_status_t;
config_status_t config_status(void);
