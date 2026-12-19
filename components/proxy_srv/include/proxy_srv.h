#pragma once
#include "subparse.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "geoip.h"
#include "routing.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

typedef void (*proxy_local_portal_fn)(int fd, const uint8_t *first_line, size_t first_line_len);

typedef struct {
    uint16_t listen_port;
    bool (*accept_client)(int fd);
    bool (*current_node)(node_t *out, bool *via_wifi);
    const rule_list_t *rules;
    SemaphoreHandle_t rules_lock;
    const bool *gproxy;
    const geoip_db_t *geoip;
    proxy_local_portal_fn serve_local_portal;
} proxy_cfg_t;

// Snapshot the selected node and egress together on each new connection.
esp_err_t proxy_srv_start(const proxy_cfg_t *cfg);
typedef enum { PROXY_OFF, PROXY_READY, PROXY_OK, PROXY_FAILED } proxy_health_t;
typedef struct { proxy_health_t health; bool via_wifi, gproxy; char node_name[96]; } proxy_state_t;
proxy_state_t proxy_state(void);
typedef struct { double up_mbps, down_mbps; } proxy_rates_t;
proxy_rates_t proxy_rates(void);
double proxy_rate_round2(double mbps);
