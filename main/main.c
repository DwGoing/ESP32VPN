#include "board.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_psram.h"
#include "esp_heap_caps.h"
#include "nvs_flash.h"
#include "esp_event.h"
#include "esp_timer.h"
#include "usb_gadget.h"
#include "proxy_srv.h"
#include "config_web.h"
#include "ui.h"
#include <string.h>

#ifndef SS_LOOP_TEST
#define PROXY_LISTEN_PORT 1080
static ui_status_t screen_status(void)
{
    config_status_t cfg = config_status();
    proxy_state_t proxy = proxy_state();
    proxy_rates_t rates = proxy_rates();
    ui_status_t status = {
        .usb_link = usb_gadget_link(), .sta_up = cfg.connected, .ap = cfg.portal,
        .wifi_egress = cfg.wifi_egress,
        .gproxy = proxy.gproxy,
        .latency_ms = cfg.latency_ms,
        .vpn_up = proxy.health == PROXY_OK,
        .ready = proxy.health == PROXY_READY,
        .proxy_port = PROXY_LISTEN_PORT,
        .uptime_s = (uint32_t)(esp_timer_get_time() / 1000000),
        .up_mbps = rates.up_mbps,
        .down_mbps = rates.down_mbps,
    };
    strlcpy(status.node_type, cfg.node_type, sizeof status.node_type);
    strlcpy(status.node_name, cfg.node, sizeof status.node_name);
    strlcpy(status.sta_ssid, cfg.ssid, sizeof status.sta_ssid);
    strlcpy(status.ip, cfg.ip, sizeof status.ip);
    usb_gadget_ip(status.usb_ip, sizeof status.usb_ip);
    strlcpy(status.ap_ssid, cfg.ap_ssid, sizeof status.ap_ssid);
    strlcpy(status.ap_key, cfg.ap_key, sizeof status.ap_key);
    strlcpy(status.last_error, cfg.error, sizeof status.last_error);
    if (!*cfg.error && proxy.health == PROXY_FAILED)
        strlcpy(status.last_error, "Proxy connection failed", sizeof status.last_error);
    return status;
}
#endif

esp_err_t app_boot(void)
{
    size_t bytes = esp_psram_get_size();
    ESP_LOGI("gateway", "version=%s esp_psram_get_size()=%zu bytes",
             esp_app_get_description()->version, bytes);
    ESP_ERROR_CHECK(board_psram_ok(bytes) ? ESP_OK : ESP_ERR_INVALID_SIZE);
    ESP_ERROR_CHECK(nvs_flash_init());
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_t *usb;
    ESP_ERROR_CHECK(usb_gadget_start(&usb));
#ifdef SS_LOOP_TEST
    extern void ss_loop_start(void);
    ss_loop_start();
#else
    node_list_t *nodes = heap_caps_calloc(1, sizeof *nodes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!nodes) return ESP_ERR_NO_MEM;
    esp_err_t err = config_web_start(nodes);
    if (err != ESP_OK) return err;
    proxy_cfg_t proxy = {
        .listen_port = PROXY_LISTEN_PORT, .accept_client = config_proxy_client,
        .current_node = config_current_node,
        .serve_local_portal = config_serve_local_portal,
    };
    proxy.rules = config_rules(&proxy.rules_lock);
    proxy.gproxy = config_gproxy();
    proxy.geoip = config_geoip();
    err = proxy_srv_start(&proxy);
    if (err != ESP_OK) return err;
    err = ui_set_provider(screen_status);
    if (err != ESP_OK) return err;
    ui_screen_start();
#endif
    return ESP_OK;
}

void app_main(void)
{
    ESP_ERROR_CHECK(app_boot());
}
