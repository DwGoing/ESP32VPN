#include "config_web.h"
#include "async_ops.h"
#include "local_portal.h"
#include "portal.h"
#include "ingress.h"
#include "persist.h"
#include "boot_egress.h"
#include "filter.h"
#include "geoip_ctl.h"
#include "probe.h"
#include "proxy_srv.h"
#include "stream_io.h"
#include "usb_gadget.h"
#include "esp_system.h"
#include "esp_rom_crc.h"
#include "esp_check.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_http_server.h"
#include "esp_littlefs.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_random.h"
#include "esp_wifi.h"
#include "esp_timer.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "cJSON.h"
#include <arpa/inet.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <sys/socket.h>
#include <unistd.h>

#define TAG "config"
#define STA_UP BIT0
#define STA_ABORT BIT1
#define PORTAL_IP "192.168.4.1"
static esp_netif_t *ap, *sta;
static httpd_handle_t web_server;
static EventGroupHandle_t wifi_bits;
static SemaphoreHandle_t lock, wifi_lock, local_portal_lock;
static async_ops_t async_ops;
static node_list_t *nodes;
static int selected = -1;
static bool wifi_egress;
static atomic_uint egress_manual_gen;
static struct {
    boot_egress_action_t state;
    uint8_t attempts;
    bool host_ok;
    int ms;
} boot_probe;
static bool gproxy;
static bool ap_manual;
static bool ap_manual_set;
static char ap_key[16];
static bool ap_key_set;
static char connected_ssid[33];
static bool sta_manual_off;
static bool sta_auto_failed;
static wifi_config_t hotspot;
static atomic_bool portal;
static char last_error[96];
static nvs_handle_t store, cache;
static SemaphoreHandle_t changes;
static char subscription[1025];
enum { RULES_TEXT_CAP = 16385 };
static char *rules_text;
static rule_list_t *rules;
enum { GEOIP_NVS_BACKUP_MAX = 256 * 1024 };
static geoip_db_t geoip_db;
static const char *geoip_recovery = "embedded";
static char geoip_url[1025];
static char geoip_error[96];

const rule_list_t *config_rules(SemaphoreHandle_t *guard)
{
    *guard = lock;
    return rules;
}

const geoip_db_t *config_geoip(void)
{
    return &geoip_db;
}

const bool *config_gproxy(void)
{
    return &gproxy;
}

static networks_t networks;
static latency_t *latencies;
static struct {
    bool running, write_failed;
    int first, total, done, ok;
    int64_t start;
    int elapsed, max_ms;
} batch;

static void load_latency(void)
{
    free(latencies);
    latencies = NULL;
    memset(&batch, 0, sizeof batch);
    if (!nodes->count) return;
    latencies = heap_caps_calloc(nodes->count, sizeof *latencies, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!latencies) return;
    size_t len = 0;
    latency_t *old = NULL;
    if (nvs_get_blob(cache, "latency_v1", NULL, &len) == ESP_OK && len && !(len % sizeof *old)) {
        old = heap_caps_malloc(len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (old && nvs_get_blob(cache, "latency_v1", old, &len) != ESP_OK) {
            free(old);
            old = NULL;
        }
    }
    for (int i = 0; i < nodes->count; ++i) {
        latencies[i].id = esp_rom_crc32_le(0, (const uint8_t *)&nodes->items[i], sizeof(node_t));
        latencies[i].ms = cached_latency(latencies[i].id, old, len/sizeof *old);
    }
    free(old);
}

static int latency(int index)
{
    return latencies && index >= 0 ? latencies[index].ms : PROBE_UNKNOWN;
}

// A blocking TLS operation or lwIP close can outlive its socket deadline.
// Give the batch its own deadline and let late cleanup finish with no access
// to the current list, batch, result cache or next probe's semaphore.
typedef struct {
    node_t node;
    atomic_int refs;
    SemaphoreHandle_t done;
    int ms;
} probe_job_t;
static SemaphoreHandle_t probe_slots;

static void release_probe(probe_job_t *job)
{
    if (atomic_fetch_sub(&job->refs, 1) == 1) {
        vSemaphoreDelete(job->done);
        free(job);
    }
}

static void probe_worker(void *arg)
{
    probe_job_t *job = arg;
    job->ms = probe_node(&job->node, esp_timer_get_time);
    xSemaphoreGive(job->done);
    release_probe(job);
    xSemaphoreGive(probe_slots);
    vTaskDeleteWithCaps(NULL);
}

static int bounded_probe(const node_t *node)
{
    const int64_t end = esp_timer_get_time() + (PROBE_LIMIT-50)*1000;
    probe_job_t *job = calloc(1, sizeof *job);
    if (!job) return PROBE_FAILED;
    job->done = xSemaphoreCreateBinary();
    if (!job->done) { free(job); return PROBE_FAILED; }
    job->node = *node;
    atomic_init(&job->refs, 2);
    int result = PROBE_TIMEOUT;
    if (xSemaphoreTake(probe_slots, pdMS_TO_TICKS(200)) == pdTRUE) {
        if (xTaskCreatePinnedToCoreWithCaps(probe_worker, "probe", 32768, job, 3, NULL, 1,
                                          MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) == pdPASS) {
            int64_t left = end - esp_timer_get_time();
            if (left > 0 && xSemaphoreTake(job->done, pdMS_TO_TICKS(left/1000)) == pdTRUE)
                result = job->ms;
        } else {
            xSemaphoreGive(probe_slots);
            release_probe(job);
            result = PROBE_FAILED;
        }
    } else release_probe(job);
    release_probe(job);
    return result;
}

// Never hold the config mutex across a network operation.

static void run_tests(void *arg)
{
    for (;;) {
        xSemaphoreTake(lock, portMAX_DELAY);
        int index = batch.first + batch.done;
        node_t node = nodes->items[index];
        xSemaphoreGive(lock);
        int64_t before = esp_timer_get_time();
        int ms = bounded_probe(&node);
        int cost = (esp_timer_get_time()-before)/1000;
        xSemaphoreTake(lock, portMAX_DELAY);
        latencies[index].ms = ms;
        if (cost > batch.max_ms) batch.max_ms = cost;
        if (ms > 0) batch.ok++;
        bool last = ++batch.done == batch.total;
        if (last || !(batch.done % 16)) {
            batch.write_failed = nvs_set_blob(cache, "latency_v1", latencies,
                                  nodes->count*sizeof *latencies) != ESP_OK || nvs_commit(cache) != ESP_OK;
        }
        batch.elapsed = (esp_timer_get_time()-batch.start)/1000;
        batch.running = !last;
        xSemaphoreGive(lock);
        if (last) break;
        vTaskDelay(1);
    }
    vTaskDelete(NULL);
}

static const char *start_tests(bool all, const char *name)
{
    if (batch.running) return "测试进行中";
    if (async_ops.dl.state == ASYNC_DL_DOWNLOADING) return "请等待同步结束";
    if (!probe_slots) probe_slots = xSemaphoreCreateCounting(2, 2);
    if (!probe_slots) return "测试任务内存不足";
    if (!usb_gadget_link()) return "请连接 USB 主机";
    if (!nodes->count || !latencies) return "没有可测试的节点";
    int first = 0;
    if (!all) {
        while (first < nodes->count && strcmp(nodes->items[first].name, name)) first++;
        if (first == nodes->count) return "节点不存在";
    }
    memset(&batch, 0, sizeof batch);
    batch.running = true;
    batch.first = first;
    batch.total = all ? nodes->count : 1;
    batch.start = esp_timer_get_time();
    // NVS writes need an internal stack while the flash cache is disabled.
    if (xTaskCreatePinnedToCore(run_tests, "node-test", 8192, NULL, 5, NULL, 0) != pdPASS) {
        batch.running = false;
        return "测试任务内存不足";
    }
    return NULL;
}

static void record_error(const char *error)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    strlcpy(last_error, error ? error : "", sizeof last_error);
    ESP_ERROR_CHECK_WITHOUT_ABORT(nvs_set_str(store, "error", last_error));
    ESP_ERROR_CHECK_WITHOUT_ABORT(nvs_commit(store));
    xSemaphoreGive(lock);
}

static void load_config(void)
{
    char path[5] = {0};
    size_t bytes = sizeof path;
    esp_err_t rc_path = nvs_get_str(store, "egress", path, &bytes);
    if (rc_path == ESP_ERR_NVS_NOT_FOUND) {
        // Migrate existing boards before any early return for an empty node cache.
        rc_path = nvs_set_str(store, "egress", "host");
        if (rc_path == ESP_OK) rc_path = nvs_commit(store);
        ESP_ERROR_CHECK_WITHOUT_ABORT(rc_path);
    } else if (rc_path != ESP_OK || !parse_egress(path, &wifi_egress)) {
        ESP_LOGW(TAG, "invalid NVS egress, using host");
    }
    uint8_t gp = 0;
    size_t gplen = sizeof gp;
    esp_err_t rc_gp = nvs_get_blob(store, "gproxy", &gp, &gplen);
    if (rc_gp == ESP_ERR_NVS_NOT_FOUND) {
        gp = 0;
        rc_gp = nvs_set_blob(store, "gproxy", &gp, sizeof gp);
        if (rc_gp == ESP_OK) rc_gp = nvs_commit(store);
        ESP_ERROR_CHECK_WITHOUT_ABORT(rc_gp);
        gproxy = false;
    } else {
        gproxy = rc_gp == ESP_OK && gproxy_decode(&gp, gplen);
    }
    uint8_t am = 0;
    size_t amlen = sizeof am;
    esp_err_t rc_am = nvs_get_blob(store, "ap_manual", &am, &amlen);
    if (rc_am == ESP_OK && amlen == sizeof am) {
        ap_manual = am != 0;
        ap_manual_set = true;
    } else {
        ap_manual = false;
        ap_manual_set = false;
        if (rc_am != ESP_ERR_NVS_NOT_FOUND)
            ESP_LOGW(TAG, "invalid NVS ap_manual, using auto");
    }
    ap_key[0] = 0;
    ap_key_set = false;
    size_t size = RULES_TEXT_CAP;
    // Rule blobs can exceed a single NVS string page.
    esp_err_t read_rules = nvs_get_blob(store, "rules_v2", rules_text, &size);
    if (read_rules == ESP_ERR_NVS_NOT_FOUND) {
        size = RULES_TEXT_CAP;
        read_rules = nvs_get_str(store, "rules", rules_text, &size);
    }
    if (read_rules != ESP_OK || !size || rules_text[size-1] ||
        routing_parse(rules_text, rules) != ESP_OK) {
        rules_text[0] = 0;
        memset(rules, 0, sizeof *rules);
        strcpy(rules->final_action, "DIRECT");
    }
    size_t len = sizeof networks;
    if (nvs_get_blob(store, "wifi", &networks, &len) != ESP_OK ||
        !networks_valid(&networks, len))
        memset(&networks, 0, sizeof networks);
    for (int i = 0; i < networks.count; ++i) {
        networks.saved[i].ssid[32] = 0;
        networks.saved[i].password[63] = 0;
    }
    len = sizeof subscription;
    if (nvs_get_str(store, "sub_url", subscription, &len) != ESP_OK) subscription[0] = 0;
    len = sizeof geoip_url;
    esp_err_t rc_geo = nvs_get_str(store, "geoip_url", geoip_url, &len);
    if (rc_geo == ESP_ERR_NVS_NOT_FOUND || !*geoip_url) {
        geoip_url_resolve(NULL, geoip_url, sizeof geoip_url);
        rc_geo = nvs_set_str(store, "geoip_url", geoip_url);
        if (rc_geo == ESP_OK) rc_geo = nvs_commit(store);
        ESP_ERROR_CHECK_WITHOUT_ABORT(rc_geo);
    } else if (rc_geo != ESP_OK) {
        geoip_url_resolve(NULL, geoip_url, sizeof geoip_url);
    }
    len = sizeof last_error;
    if (nvs_get_str(store, "error", last_error, &len) != ESP_OK) last_error[0] = 0;
    len = 0;
    esp_err_t rc = nvs_get_blob(cache, "nodes_v2", NULL, &len);
    if (rc == ESP_ERR_NVS_NOT_FOUND) {
        typedef struct {
            char name[64], host[64];
            uint16_t port;
            ss_cipher_t cipher;
            char password[64];
        } legacy_node_t;
        struct { legacy_node_t items[32]; int count; } *old = malloc(sizeof *old);
        if (!old) return;
        len = sizeof *old;
        if (nvs_get_blob(store, "nodes_v1", old, &len) == ESP_OK &&
            len == sizeof *old && old->count >= 0 && old->count <= 32 &&
            node_list_reserve(nodes, old->count)) {
            if (old->count) memset(nodes->items, 0, old->count * sizeof(node_t));
            for (int i = 0; i < old->count; i++) {
                legacy_node_t *src = &old->items[i];
                node_t *dst = &nodes->items[i];
                memcpy(dst->name, src->name, 63);
                memcpy(dst->host, src->host, 63);
                memcpy(dst->password, src->password, 63);
                dst->cipher = src->cipher;
                dst->port = src->port;
                dst->type = NODE_SS;
            }
            nodes->count = old->count;
        }
        free(old);
    } else if (rc == ESP_OK) {
        void *buf = heap_caps_malloc(len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!buf || nvs_get_blob(cache, "nodes_v2", buf, &len) != ESP_OK ||
            !node_list_unpack(nodes, buf, len))
            ESP_LOGE(TAG, "cannot load node cache");
        free(buf);
    }
    char name[96] = {0};
    len = sizeof name;
    if (nvs_get_str(store, "node", name, &len) != ESP_OK) name[0] = 0;
    for (int i = 0; i < nodes->count; ++i) {
        node_t *n = &nodes->items[i];
        n->host[255] = n->name[sizeof(n->name) - 1] = n->password[255] = 0;
        if (*name && !strcmp(n->name, name)) selected = i;
    }
    load_latency();
    ESP_LOGI(TAG, "NVS nodes=%d selected=%d gproxy=%d ap_manual=%d(%d)",
             nodes->count, selected, (int)gproxy, (int)ap_manual, (int)ap_manual_set);
}

static esp_err_t remember_wifi(const char *ssid, const char *password)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    networks_t next = network_update(networks, ssid, password);
    esp_err_t result = nvs_set_blob(store, "wifi", &next, sizeof next);
    if (result == ESP_OK) result = nvs_commit(store);
    if (result == ESP_OK) {
        networks = next;
        clear_removed_ssid(connected_ssid, ssid);
    }
    xSemaphoreGive(lock);
    return result;
}

static esp_err_t forget_wifi(const char *ssid)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    networks_t next = network_remove(networks, ssid);
    esp_err_t result = nvs_set_blob(store, "wifi", &next, sizeof next);
    if (result == ESP_OK) result = nvs_commit(store);
    if (result == ESP_OK) {
        networks = next;
        clear_removed_ssid(connected_ssid, ssid);
    }
    xSemaphoreGive(lock);
    return result;
}

bool config_current_node(node_t *out, bool *via_wifi)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    *via_wifi = wifi_egress;
    bool ok = selected >= 0 && selected < nodes->count &&
              (wifi_egress ? (xEventGroupGetBits(wifi_bits) & STA_UP) != 0 : usb_gadget_link());
    if (ok) *out = nodes->items[selected];
    xSemaphoreGive(lock);
    return ok;
}

config_status_t config_status(void)
{
    config_status_t status = {0};
    xSemaphoreTake(lock, portMAX_DELAY);
    status.connected = (xEventGroupGetBits(wifi_bits) & STA_UP) != 0;
    status.portal = atomic_load(&portal);
    status.wifi_egress = wifi_egress;
    if (selected >= 0) {
        status.latency_ms = latency(selected);
        strlcpy(status.node, nodes->items[selected].name, sizeof status.node);
        strlcpy(status.node_type, node_label(nodes->items[selected].type), sizeof status.node_type);
    }
    if (status.connected)
        strlcpy(status.ssid, active_wifi_ssid(true, connected_ssid, &networks), sizeof status.ssid);
    strlcpy(status.ap_ssid, (const char *)hotspot.ap.ssid, sizeof status.ap_ssid);
    strlcpy(status.ap_key, ap_key, sizeof status.ap_key);
    strlcpy(status.error, last_error, sizeof status.error);
    xSemaphoreGive(lock);
    esp_netif_ip_info_t ip;
    if (status.connected && esp_netif_get_ip_info(sta, &ip) == ESP_OK)
        snprintf(status.ip, sizeof status.ip, IPSTR, IP2STR(&ip.ip));
    return status;
}

static void wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_CONNECTED) {
        // IDF 5.5 clears the global resolver list when starting the STA DHCP client.
        // Re-select NCM after the default Wi-Fi handler, even if DHCP never replies.
        ESP_ERROR_CHECK_WITHOUT_ABORT(esp_netif_set_default_netif(arg));
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        xEventGroupSetBits(wifi_bits, STA_UP);
        ip_event_got_ip_t *event = data;
        ESP_LOGI(TAG, "STA LAN ip=" IPSTR, IP2STR(&event->ip_info.ip));
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        xEventGroupClearBits(wifi_bits, STA_UP);
        ESP_LOGW(TAG, "STA down reason=%d", ((wifi_event_sta_disconnected_t *)data)->reason);
    }
}

static void dns_task(void *arg)
{
    uint8_t packet[528];
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in local = {.sin_family = AF_INET, .sin_port = htons(53),
                                .sin_addr.s_addr = inet_addr(PORTAL_IP)};
    if (fd < 0 || bind(fd, (struct sockaddr *)&local, sizeof local)) {
        if (fd >= 0) close(fd);
        ESP_LOGE(TAG, "portal DNS bind failed");
        vTaskDelete(NULL);
        return;
    }
    for (;;) {
        struct sockaddr_in peer;
        socklen_t size = sizeof peer;
        int n = recvfrom(fd, packet, 512, 0, (struct sockaddr *)&peer, &size);
        if (n <= 0 || !atomic_load(&portal) || (ntohl(peer.sin_addr.s_addr) >> 8) != 0xc0a804)
            continue;
        size_t reply = portal_answer(packet, n, sizeof packet);
        if (reply) sendto(fd, packet, reply, 0, (struct sockaddr *)&peer, size);
    }
}

static esp_err_t start_ap(void)
{
    if (atomic_load(&portal)) return ESP_OK;
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_APSTA), TAG, "AP mode");
    ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_AP, &hotspot), TAG, "AP config");
    esp_netif_dhcps_stop(ap);
    esp_netif_dns_info_t dns = {.ip.type = ESP_IPADDR_TYPE_V4};
    dns.ip.u_addr.ip4.addr = inet_addr(PORTAL_IP);
    uint8_t offer = 1;
    ESP_RETURN_ON_ERROR(esp_netif_set_dns_info(ap, ESP_NETIF_DNS_MAIN, &dns), TAG, "AP DNS");
    ESP_RETURN_ON_ERROR(esp_netif_dhcps_option(ap, ESP_NETIF_OP_SET, ESP_NETIF_DOMAIN_NAME_SERVER,
                                              &offer, sizeof offer), TAG, "DHCP DNS option");
    ESP_RETURN_ON_ERROR(esp_netif_dhcps_start(ap), TAG, "AP DHCP");
    atomic_store(&portal, true);
    ESP_LOGI(TAG, "setup portal active");
    return ESP_OK;
}

static esp_err_t stop_ap(void)
{
    if (!atomic_load(&portal)) return ESP_OK;
    esp_netif_dhcps_stop(ap);
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), TAG, "STA mode");
    atomic_store(&portal, false);
    ESP_LOGI(TAG, "setup portal stopped");
    return ESP_OK;
}

static esp_err_t join_wifi_ex(const char *ssid, const char *pwd, bool check_gen, uint32_t expected_gen)
{
    if (!ssid || !*ssid || strlen(ssid) > 32 || strlen(pwd) > 63) return ESP_ERR_INVALID_ARG;
    wifi_config_t cfg = {0};
    // Let the driver retry transient association failures inside our 15 s budget.
    cfg.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    cfg.sta.failure_retry_cnt = 2;
    memcpy(cfg.sta.ssid, ssid, strlen(ssid));
    memcpy(cfg.sta.password, pwd, strlen(pwd));
    esp_wifi_disconnect();
    xSemaphoreTake(lock, portMAX_DELAY);
    bool stale = check_gen ? (async_ops.wifi_gen != expected_gen)
                           : (async_ops.wifi.state == ASYNC_WIFI_CONNECTING || sta_manual_off);
    if (!stale) xEventGroupClearBits(wifi_bits, STA_UP | STA_ABORT);
    xSemaphoreGive(lock);
    if (stale) return ESP_ERR_INVALID_STATE;
    ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_STA, &cfg), TAG, "STA config");
    ESP_LOGI(TAG, "STA joining");
    ESP_RETURN_ON_ERROR(esp_wifi_connect(), TAG, "STA connect");
    EventBits_t result = xEventGroupWaitBits(wifi_bits, STA_UP | STA_ABORT, pdFALSE, pdFALSE, pdMS_TO_TICKS(15000));
    if (result & STA_ABORT) {
        ESP_LOGI(TAG, "STA join aborted");
        esp_wifi_disconnect();
        return ESP_ERR_INVALID_STATE;
    }
    if (result & STA_UP) {
        xSemaphoreTake(lock, portMAX_DELAY);
        bool cancelled = check_gen ? (async_ops.wifi_gen != expected_gen)
                                   : (async_ops.wifi.state == ASYNC_WIFI_CONNECTING || sta_manual_off);
        if (!cancelled) {
            strlcpy(connected_ssid, ssid, sizeof connected_ssid);
            sta_manual_off = false;
            sta_auto_failed = false;
        }
        xSemaphoreGive(lock);
        if (cancelled) {
            esp_wifi_disconnect();
            return ESP_ERR_INVALID_STATE;
        }
        return ESP_OK;
    }
    ESP_LOGW(TAG, "STA timeout after 15 s");
    esp_wifi_disconnect();
    start_ap();
    return ESP_ERR_TIMEOUT;
}

static const char *download_once(const char *url, node_list_t *out, bool *retry)
{
    if (!url || strlen(url) > 1024 || (strncmp(url, "http://", 7) && strncmp(url, "https://", 8)))
        return "请输入 HTTP 或 HTTPS 订阅链接";
    struct ifreq iface = {0};
    if (!usb_gadget_uplink(&iface)) return "请连接 USB 主机并开启网络共享";
    ESP_LOGI(TAG, "subscription via=USB_NCM if=%s src=" USB_IP " gw=" USB_GATEWAY " scheme=%s",
             iface.ifr_name, url[4] == 's' ? "https" : "http");
    if (!strncmp(url, "https://", 8) && time(NULL) < 1700000000 &&
        esp_netif_sntp_sync_wait(pdMS_TO_TICKS(6000)) != ESP_OK)
        return "设备时间尚未同步，请稍后重试";
    const esp_http_client_config_t cfg = {
        .if_name = &iface, .addr_type = HTTP_ADDR_TYPE_INET,
        .url = url, .timeout_ms = 8000, .crt_bundle_attach = esp_crt_bundle_attach,
        .user_agent = "clash.meta", .disable_auto_redirect = true,
    };
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) return "无法打开订阅链接";
    const char *error = "订阅服务器连接失败，请检查地址和网络";
    sub_reader_t *reader = NULL;
    esp_err_t opened = esp_http_client_open(client, 0);
    if (opened != ESP_OK) {
        ESP_LOGW(TAG, "subscription open=%s errno=%d", esp_err_to_name(opened),
                 esp_http_client_get_errno(client));
        *retry = true;
        goto done;
    }
    int64_t length = esp_http_client_fetch_headers(client);
    if (length < 0) {
        ESP_LOGW(TAG, "subscription headers errno=%d", esp_http_client_get_errno(client));
        error = "订阅响应头读取失败";
        *retry = true;
        goto done;
    }
    int status = esp_http_client_get_status_code(client);
    ESP_LOGI(TAG, "subscription HTTP %d length=%lld", status, (long long)length);
    if (status != 200) {
        error = status == 404 ? "订阅不存在（HTTP 404）" : "订阅服务器未返回 HTTP 200";
        goto done;
    }
    reader = sub_reader_new(out);
    if (!reader) { error = "内存不足"; goto done; }
    char chunk[2048];
    int total = 0;
    for (;;) {
        int n = esp_http_client_read(client, chunk, sizeof chunk);
        if (n < 0) {
            ESP_LOGW(TAG, "subscription read rc=%d bytes=%d", n, total);
            error = "订阅内容读取失败或超时";
            *retry = true;
            goto done;
        }
        if (!n) break;
        total += n;
        if (total > 1024*1024 || sub_reader_feed(reader, chunk, n) != ESP_OK) {
            error = "订阅过大或格式错误";
            goto done;
        }
    }
    if ((length > 0 && total != length) || !esp_http_client_is_complete_data_received(client)) {
        ESP_LOGW(TAG, "subscription truncated at %d bytes", total);
        error = "订阅内容不完整";
        *retry = true;
        goto done;
    }
    esp_err_t result = sub_reader_finish(reader);
    reader = NULL;
    ESP_LOGI(TAG, "subscription bytes=%d parse=%s nodes=%d", total,
             esp_err_to_name(result), out->count);
    error = result != ESP_OK ? "订阅格式错误" :
            !out->count ? "未找到支持的节点(ss/vless/anytls)" : NULL;
done:
    if (reader) sub_reader_finish(reader);
    esp_http_client_cleanup(client);
    return error;
}

static const char *download(const char *url, node_list_t *out)
{
    bool retry = false;
    const char *error = download_once(url, out, &retry);
    if (!error || !retry) return error;
    ESP_LOGW(TAG, "retrying subscription once");
    vTaskDelay(pdMS_TO_TICKS(750));
    out->count = 0;
    return download_once(url, out, &retry);
}

enum { GEOIP_TEXT_MAX = 512 * 1024 };

static const char *geoip_fetch_once(const char *url, char **text_out, size_t *len_out, bool *retry)
{
    *text_out = NULL;
    *len_out = 0;
    if (!geoip_url_valid(url))
        return "请输入 HTTP 或 HTTPS GEOIP 链接";
    struct ifreq iface = {0};
    if (!usb_gadget_uplink(&iface)) return "请连接 USB 主机并开启网络共享";
    ESP_LOGI(TAG, "geoip via=USB_NCM if=%s src=" USB_IP " gw=" USB_GATEWAY " scheme=%s",
             iface.ifr_name, url[4] == 's' ? "https" : "http");
    if (!strncmp(url, "https://", 8) && time(NULL) < 1700000000 &&
        esp_netif_sntp_sync_wait(pdMS_TO_TICKS(6000)) != ESP_OK)
        return "设备时间尚未同步，请稍后重试";
    const esp_http_client_config_t cfg = {
        .if_name = &iface, .addr_type = HTTP_ADDR_TYPE_INET,
        .url = url, .timeout_ms = 10000, .crt_bundle_attach = esp_crt_bundle_attach,
        .user_agent = "esp32-vpn", .disable_auto_redirect = true,
    };
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) return "无法打开 GEOIP 链接";
    const char *error = "GEOIP 服务器连接失败，请检查地址和网络";
    char *buf = NULL;
    esp_err_t opened = esp_http_client_open(client, 0);
    if (opened != ESP_OK) {
        ESP_LOGW(TAG, "geoip open=%s errno=%d", esp_err_to_name(opened),
                 esp_http_client_get_errno(client));
        *retry = true;
        goto done;
    }
    int64_t length = esp_http_client_fetch_headers(client);
    if (length < 0) {
        ESP_LOGW(TAG, "geoip headers errno=%d", esp_http_client_get_errno(client));
        error = "GEOIP 响应头读取失败";
        *retry = true;
        goto done;
    }
    int status = esp_http_client_get_status_code(client);
    ESP_LOGI(TAG, "geoip HTTP %d length=%lld", status, (long long)length);
    if (status != 200) {
        error = status == 404 ? "GEOIP 地址不存在（HTTP 404）" : "GEOIP 服务器未返回 HTTP 200";
        goto done;
    }
    if (length > GEOIP_TEXT_MAX) {
        error = "GEOIP 内容过大（超过 512 KB）";
        goto done;
    }
    size_t cap = length > 0 ? (size_t)length + 1 : 65536u;
    if (cap > (size_t)GEOIP_TEXT_MAX + 1) cap = (size_t)GEOIP_TEXT_MAX + 1;
    buf = heap_caps_malloc(cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) {
        error = "内存不足";
        goto done;
    }
    size_t total = 0;
    char chunk[2048];
    for (;;) {
        int n = esp_http_client_read(client, chunk, sizeof chunk);
        if (n < 0) {
            ESP_LOGW(TAG, "geoip read rc=%d bytes=%u", n, (unsigned)total);
            error = "GEOIP 内容读取失败或超时";
            *retry = true;
            goto done;
        }
        if (!n) break;
        if (total + (size_t)n > GEOIP_TEXT_MAX) {
            error = "GEOIP 内容过大（超过 512 KB）";
            goto done;
        }
        if (total + (size_t)n + 1 > cap) {
            size_t next_cap = cap * 2u;
            if (next_cap < total + (size_t)n + 1) next_cap = total + (size_t)n + 1;
            if (next_cap > (size_t)GEOIP_TEXT_MAX + 1) next_cap = (size_t)GEOIP_TEXT_MAX + 1;
            char *grown = heap_caps_realloc(buf, next_cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (!grown) {
                error = "内存不足";
                goto done;
            }
            buf = grown;
            cap = next_cap;
        }
        memcpy(buf + total, chunk, (size_t)n);
        total += (size_t)n;
    }
    if ((length > 0 && (int64_t)total != length) || !esp_http_client_is_complete_data_received(client)) {
        ESP_LOGW(TAG, "geoip truncated at %u bytes", (unsigned)total);
        error = "GEOIP 内容不完整";
        *retry = true;
        goto done;
    }
    buf[total] = 0;
    *text_out = buf;
    *len_out = total;
    buf = NULL;
    error = NULL;
done:
    free(buf);
    esp_http_client_cleanup(client);
    return error;
}

static const char *geoip_fetch_cb(const char *url, char **text_out, size_t *len_out, void *ctx)
{
    (void)ctx;
    bool retry = false;
    const char *error = geoip_fetch_once(url, text_out, len_out, &retry);
    if (!error || !retry) return error;
    ESP_LOGW(TAG, "retrying geoip download once");
    vTaskDelay(pdMS_TO_TICKS(750));
    retry = false;
    return geoip_fetch_once(url, text_out, len_out, &retry);
}

static bool geoip_save_url_cb(const char *url, void *ctx)
{
    (void)ctx;
    return nvs_set_str(store, "geoip_url", url) == ESP_OK && nvs_commit(store) == ESP_OK;
}

static bool geoip_backup_load_cb(uint8_t **buf_out, size_t *len_out, void *ctx)
{
    (void)ctx;
    *buf_out = NULL;
    *len_out = 0;
    size_t len = 0;
    if (nvs_get_blob(cache, "geoip_blob_v1", NULL, &len) != ESP_OK ||
        !len || len > GEOIP_NVS_BACKUP_MAX)
        return false;
    uint8_t *buf = heap_caps_malloc(len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) return false;
    if (nvs_get_blob(cache, "geoip_blob_v1", buf, &len) != ESP_OK) {
        free(buf);
        return false;
    }
    *buf_out = buf;
    *len_out = len;
    return true;
}

static bool geoip_backup_save_cb(const uint8_t *buf, size_t len, void *ctx)
{
    (void)ctx;
    esp_err_t rc = nvs_set_blob(cache, "geoip_blob_v1", buf, len);
    if (rc == ESP_OK) rc = nvs_commit(cache);
    if (rc != ESP_OK)
        ESP_LOGW(TAG, "geoip backup save failed: %s", esp_err_to_name(rc));
    return rc == ESP_OK;
}

static void geoip_backup_clear_cb(void *ctx)
{
    (void)ctx;
    esp_err_t rc = nvs_erase_key(cache, "geoip_blob_v1");
    if (rc == ESP_OK) rc = nvs_commit(cache);
    else if (rc != ESP_ERR_NVS_NOT_FOUND)
        ESP_LOGW(TAG, "geoip backup clear failed: %s", esp_err_to_name(rc));
}

static void geoip_swap_cb(const geoip_db_t *next, const char *url, void *ctx)
{
    (void)ctx;
    // Persist backup outside lock so proxy workers on rules_lock never stall on flash.
    bool backed_up = geoip_overlay_backup_persist(next, GEOIP_NVS_BACKUP_MAX,
                                                  geoip_backup_save_cb, geoip_backup_clear_cb,
                                                  NULL);
    xSemaphoreTake(lock, portMAX_DELAY);
    geoip_db_t old = geoip_db;
    geoip_db = *next;
    geoip_recovery = "manual";
    strlcpy(geoip_url, url, sizeof geoip_url);
    geoip_error[0] = 0;
    xSemaphoreGive(lock);
    geoip_free(&old);
    ESP_LOGI(TAG, "geoip updated source=%s v4=%u v6=%u backup=%d",
             next->from_file ? "littlefs" : "embedded",
             (unsigned)next->v4_count, (unsigned)next->v6_count, (int)backed_up);
}

static const char *update_geoip_ex(const char *req_url, bool keep_url)
{
    char cur[1025];
    xSemaphoreTake(lock, portMAX_DELAY);
    strlcpy(cur, geoip_url, sizeof cur);
    xSemaphoreGive(lock);
    const char *err = geoip_update_run_ex(req_url, cur, keep_url, GEOIP_BLOB_PATH,
                                          geoip_fetch_cb, geoip_save_url_cb, geoip_swap_cb, NULL);
    if (err) {
        xSemaphoreTake(lock, portMAX_DELAY);
        strlcpy(geoip_error, err, sizeof geoip_error);
        xSemaphoreGive(lock);
    }
    return err;
}

typedef struct {
    async_task_fn fn;
    void *arg;
} async_task_arg_t;

static void async_task_entry(void *raw)
{
    async_task_arg_t *t = raw;
    async_task_fn fn = t->fn;
    void *arg = t->arg;
    free(t);
    fn(arg);
    vTaskDelete(NULL);
}

static bool spawn_pinned_task(const char *name, uint32_t stack, async_task_fn fn, void *arg)
{
    async_task_arg_t *t = malloc(sizeof *t);
    if (!t) return false;
    t->fn = fn;
    t->arg = arg;
    // NVS/LittleFS writes require internal RAM stacks while flash cache is disabled.
    if (xTaskCreatePinnedToCore(async_task_entry, name, stack, t, 4, NULL, 0) != pdPASS) {
        free(t);
        return false;
    }
    return true;
}

static void ops_lock(void *ctx)
{
    (void)ctx;
    xSemaphoreTake(lock, portMAX_DELAY);
}

static void ops_unlock(void *ctx)
{
    (void)ctx;
    xSemaphoreGive(lock);
}

static bool ops_test_running(void *ctx)
{
    (void)ctx;
    return batch.running;
}

static bool ops_spawn_wifi(async_task_fn fn, void *arg, void *ctx)
{
    (void)ctx;
    return spawn_pinned_task("wifi-join", 6144, fn, arg);
}

static bool ops_spawn_dl(async_task_fn fn, void *arg, void *ctx)
{
    (void)ctx;
    return spawn_pinned_task("web-dl", 14336, fn, arg);
}

static const char *ops_run_wifi(const char *ssid, const char *password, bool from_saved,
                                uint32_t gen, bool *aborted, void *ctx)
{
    (void)ctx;
    xEventGroupSetBits(wifi_bits, STA_ABORT);
    xSemaphoreTake(wifi_lock, portMAX_DELAY);
    esp_err_t rc = join_wifi_ex(ssid, password, true, gen);
    const char *err = NULL;
    if (rc == ESP_ERR_INVALID_STATE) {
        *aborted = true;
    } else if (rc != ESP_OK) {
        err = from_saved ? "Wi-Fi 连接失败，请重新配网" : "Wi-Fi 连接失败，请检查网络名称和密码";
    } else if (remember_wifi(ssid, password) != ESP_OK) {
        err = "保存 Wi-Fi 失败";
    }
    if (!*aborted) {
        xSemaphoreTake(lock, portMAX_DELAY);
        bool current = (async_ops.wifi_gen == gen);
        xSemaphoreGive(lock);
        if (current) record_error(err);
        else *aborted = true;
    }
    xSemaphoreGive(wifi_lock);
    return *aborted ? NULL : err;
}

static void ops_on_wifi_done(const char *error, bool aborted, void *ctx)
{
    (void)ctx;
    if (error || aborted) return;
    xSemaphoreTake(lock, portMAX_DELAY);
    bool configured = (xEventGroupGetBits(wifi_bits) & STA_UP) != 0;
    bool keep_ap = ap_manual_set && ap_manual;
    xSemaphoreGive(lock);
    if (configured && atomic_load(&portal) && !keep_ap) {
        vTaskDelay(pdMS_TO_TICKS(500));
        ESP_ERROR_CHECK_WITHOUT_ABORT(stop_ap());
    }
}

static const char *ops_run_sub(const char *url, bool keep_url, void *ctx)
{
    (void)ctx;
    node_list_t *next = heap_caps_calloc(1, sizeof *next, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!next) return "内存不足";
    const char *error = download(url, next);
    if (!error) {
        xSemaphoreTake(lock, portMAX_DELAY);
        const char *name = selected >= 0 ? nodes->items[selected].name : "";
        int index = -1;
        for (int i = 0; i < next->count; ++i)
            if (!strcmp(next->items[i].name, name)) index = i;
        const char *save_url = keep_url ? subscription : url;
        size_t size;
        void *packed = node_list_pack(next, &size);
        if (!packed || nvs_set_blob(cache, "nodes_v2", packed, size) != ESP_OK || nvs_commit(cache) != ESP_OK ||
            nvs_set_str(store, "sub_url", save_url) != ESP_OK ||
            nvs_set_str(store, "node", index < 0 ? "" : name) != ESP_OK ||
            nvs_commit(store) != ESP_OK) {
            error = "保存订阅失败";
        } else {
            if (!keep_url) strlcpy(subscription, url, sizeof subscription);
            selected = index;
            free(nodes->items);
            *nodes = *next;
            next->items = NULL;
            load_latency();
            ESP_LOGI(TAG, "NVS saved nodes=%d", next->count);
        }
        free(packed);
        xSemaphoreGive(lock);
    }
    free(next->items);
    free(next);
    return error;
}

static const char *ops_run_geoip(const char *url, void *ctx)
{
    (void)ctx;
    return update_geoip_ex(url, false);
}

static const char *ops_run_geoip_ex(const char *url, bool keep_url, void *ctx)
{
    (void)ctx;
    return update_geoip_ex(url, keep_url);
}

static void ops_on_dl_done(async_dl_kind_t kind, const char *error, void *ctx)
{
    (void)kind;
    (void)ctx;
    record_error(error);
}

typedef struct {
    const char *status_text;
    const char *content_type;
    bool no_store;
    bool frame_deny;
    char *body;
    size_t body_len;
    bool body_owned;
} local_resp_t;

static void local_resp_free(local_resp_t *resp)
{
    if (resp->body_owned) free(resp->body);
    memset(resp, 0, sizeof *resp);
}

static void local_resp_set_text(local_resp_t *resp, const char *status_text,
                                const char *content_type, const char *text, bool no_store)
{
    local_resp_free(resp);
    resp->status_text = status_text;
    resp->content_type = content_type;
    resp->no_store = no_store;
    if (text) {
        resp->body = (char *)text;
        resp->body_len = strlen(text);
    }
}

static esp_err_t local_resp_set_json(local_resp_t *resp, const char *status_text, cJSON *object)
{
    char *json = cJSON_PrintUnformatted(object);
    cJSON_Delete(object);
    if (!json) {
        local_resp_set_text(resp, "500 Internal Server Error", "text/plain; charset=utf-8",
                            "Out of memory", true);
        return ESP_ERR_NO_MEM;
    }
    local_resp_free(resp);
    resp->status_text = status_text ? status_text : "200 OK";
    resp->content_type = "application/json";
    resp->no_store = true;
    resp->body = json;
    resp->body_len = strlen(json);
    resp->body_owned = true;
    return ESP_OK;
}

static esp_err_t local_resp_send_httpd(httpd_req_t *r, const local_resp_t *resp)
{
    if (resp->status_text) httpd_resp_set_status(r, resp->status_text);
    if (resp->content_type) httpd_resp_set_type(r, resp->content_type);
    if (resp->no_store) httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    if (resp->frame_deny) httpd_resp_set_hdr(r, "X-Frame-Options", "DENY");
    return httpd_resp_send(r, resp->body ? resp->body : "", (ssize_t)resp->body_len);
}

// Compare actual NVS values on demand without returning passwords or subscription links.
static bool stored(nvs_handle_t handle, const char *key, const void *data, size_t size, bool blob)
{
    void *buf = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) return false;
    size_t len = size;
    esp_err_t rc = blob ? nvs_get_blob(handle, key, buf, &len) : nvs_get_str(handle, key, buf, &len);
    bool match = rc == ESP_OK && len == size && !memcmp(data, buf, size);
    free(buf);
    return match;
}

static esp_err_t build_status_resp(const char *uri, const char *status_text, local_resp_t *out)
{
    node_filter_t filter;
    if (!parse_filter(&filter, uri)) {
        local_resp_set_text(out, "400 Bad Request", "text/plain; charset=utf-8",
                            "Invalid query", true);
        return ESP_OK;
    }
    cJSON *obj = cJSON_CreateObject();
    cJSON *list = cJSON_AddArrayToObject(obj, "nodes");
    cJSON_AddBoolToObject(obj, "sta", (xEventGroupGetBits(wifi_bits) & STA_UP) != 0);
    cJSON_AddBoolToObject(obj, "ap", atomic_load(&portal));
    config_status_t state = config_status();
    cJSON_AddStringToObject(obj, "ip", state.ip);
    cJSON_AddStringToObject(obj, "ssid", state.ssid);
    cJSON_AddStringToObject(obj, "ap_ssid", state.ap_ssid);
    cJSON_AddStringToObject(obj, "ap_key", state.ap_key);
    cJSON_AddBoolToObject(obj, "usb", usb_gadget_link());
    char usb_ip[16] = "";
    usb_gadget_ip(usb_ip, sizeof usb_ip);
    cJSON_AddStringToObject(obj, "usb_ip", usb_ip);
    const char *health[] = {"off", "ready", "online", "failed"};
    cJSON_AddStringToObject(obj, "proxy", health[proxy_state().health]);
    proxy_rates_t rates = proxy_rates();
    cJSON_AddNumberToObject(obj, "up_mbps", proxy_rate_round2(rates.up_mbps));
    cJSON_AddNumberToObject(obj, "down_mbps", proxy_rate_round2(rates.down_mbps));
    cJSON_AddNumberToObject(obj, "heap_min_free", heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT));
    cJSON_AddNumberToObject(obj, "internal_min_free", heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    cJSON_AddNumberToObject(obj, "uptime_s", esp_timer_get_time()/1000000);
    cJSON_AddBoolToObject(obj, "power_on", esp_reset_reason() == ESP_RST_POWERON);
    bool geoip_blob_ok = filter.audit && geoip_blob_valid_path(GEOIP_BLOB_PATH);
    xSemaphoreTake(lock, portMAX_DELAY);
    cJSON *test = cJSON_AddObjectToObject(obj, "test");
    cJSON_AddBoolToObject(test, "running", batch.running);
    cJSON_AddBoolToObject(test, "write_failed", batch.write_failed);
    cJSON_AddNumberToObject(test, "done", batch.done);
    cJSON_AddNumberToObject(test, "total", batch.total);
    cJSON_AddNumberToObject(test, "ok", batch.ok);
    cJSON_AddNumberToObject(test, "elapsed_ms", batch.elapsed);
    cJSON_AddNumberToObject(test, "max_ms", batch.max_ms);
    cJSON_AddNumberToObject(obj, "active_ms", latency(selected));
    cJSON *times = cJSON_AddArrayToObject(obj, "latency_ms");
    cJSON *types = cJSON_AddArrayToObject(obj, "types");
    for (int i = 0; i < nodes->count; i++) {
        if (!matches_filter(&filter, node_label(nodes->items[i].type), nodes->items[i].name)) continue;
        cJSON_AddItemToArray(times, cJSON_CreateNumber(latency(i)));
        cJSON_AddItemToArray(list, cJSON_CreateString(nodes->items[i].name));
        cJSON_AddItemToArray(types, cJSON_CreateString(node_label(nodes->items[i].type)));
    }
    cJSON_AddNumberToObject(obj, "node_count", nodes->count);
    cJSON_AddStringToObject(obj, "active_type", selected < 0 ? "" : node_label(nodes->items[selected].type));
    cJSON_AddStringToObject(obj, "selected", selected < 0 ? "" : nodes->items[selected].name);
    const char *path = wifi_egress ? "wifi" : "host";
    cJSON_AddStringToObject(obj, "egress", path);
    stream_egress_status_t route = stream_egress_status(wifi_egress);
    cJSON_AddNumberToObject(obj, "host_rtt_ms", route.host_ms);
    cJSON_AddNumberToObject(obj, "sta_rtt_ms", route.sta_ms);
    cJSON_AddStringToObject(obj, "egress_active", route.via_wifi ? "wifi" : "host");
    cJSON_AddStringToObject(obj, "egress_reason", route.reason);
    cJSON *be = cJSON_AddObjectToObject(obj, "boot_egress");
    cJSON_AddStringToObject(be, "state", boot_egress_action_str(boot_probe.state));
    cJSON_AddNumberToObject(be, "attempts", boot_probe.attempts);
    cJSON_AddBoolToObject(be, "host_ok", boot_probe.host_ok);
    cJSON_AddNumberToObject(be, "ms", boot_probe.ms);
    cJSON_AddBoolToObject(obj, "gproxy", gproxy);
    cJSON_AddBoolToObject(obj, "ap_manual", ap_manual_set && ap_manual);
    cJSON_AddStringToObject(obj, "error", last_error);
    cJSON_AddStringToObject(obj, "rules", rules_text);
    cJSON_AddBoolToObject(obj, "has_url", *subscription != 0);
    cJSON *geo = cJSON_AddObjectToObject(obj, "geoip");
    cJSON_AddNumberToObject(geo, "v4", geoip_db.v4_count);
    cJSON_AddNumberToObject(geo, "v6", geoip_db.v6_count);
    cJSON_AddNumberToObject(geo, "total", (double)geoip_db.v4_count + (double)geoip_db.v6_count);
    cJSON_AddStringToObject(geo, "source", geoip_db.from_file ? "littlefs" : "embedded");
    cJSON_AddStringToObject(geo, "recovery", geoip_recovery);
    cJSON_AddStringToObject(geo, "url", geoip_url);
    cJSON_AddStringToObject(geo, "error", geoip_error);
    cJSON *saved = cJSON_AddArrayToObject(obj, "saved");
    for (unsigned i = 0; i < networks.count; i++)
        cJSON_AddItemToArray(saved, cJSON_CreateString(networks.saved[i].ssid));
    if (networks.count) cJSON_AddNumberToObject(obj, "active_wifi", networks.active);
    cJSON *wifi = cJSON_AddObjectToObject(obj, "wifi");
    const bool sta_up = (xEventGroupGetBits(wifi_bits) & STA_UP) != 0;
    wifi_ap_record_t ap_info;
    const bool ap_ok = sta_up && esp_wifi_sta_get_ap_info(&ap_info) == ESP_OK;
    cJSON_AddStringToObject(wifi, "state", sta_up ? "up" : async_wifi_state_str(async_ops.wifi.state));
    cJSON_AddStringToObject(wifi, "ssid", ap_ok ? (const char *)ap_info.ssid : async_ops.wifi.ssid);
    cJSON_AddStringToObject(wifi, "error", async_ops.wifi.error);
    if (ap_ok) {
        cJSON_AddNumberToObject(wifi, "rssi", ap_info.rssi);
        cJSON_AddNumberToObject(wifi, "channel", ap_info.primary);
        cJSON_AddBoolToObject(wifi, "phy_11n", ap_info.phy_11n != 0);
    }
    cJSON *dl = cJSON_AddObjectToObject(obj, "dl");
    const char *dl_kind = async_dl_kind_str(async_ops.dl.kind);
    if (dl_kind) cJSON_AddStringToObject(dl, "kind", dl_kind);
    else cJSON_AddNullToObject(dl, "kind");
    cJSON_AddStringToObject(dl, "state", async_dl_state_str(async_ops.dl.state));
    cJSON_AddStringToObject(dl, "error", async_ops.dl.error);
    if (filter.audit) {
        cJSON *audit = cJSON_AddObjectToObject(obj, "nvs");
        cJSON_AddBoolToObject(audit, "egress", stored(store, "egress", path, strlen(path)+1, false));
        uint8_t gp = gproxy ? 1 : 0;
        cJSON_AddBoolToObject(audit, "gproxy", stored(store, "gproxy", &gp, sizeof gp, true));
        uint8_t am = ap_manual ? 1 : 0;
        cJSON_AddBoolToObject(audit, "ap_manual", ap_manual_set &&
                              stored(store, "ap_manual", &am, sizeof am, true));
        cJSON_AddBoolToObject(audit, "ap_key", ap_key_set &&
                              stored(store, "ap_key", ap_key, strlen(ap_key)+1, false));
        const char *name = selected < 0 ? "" : nodes->items[selected].name;
        cJSON_AddBoolToObject(audit, "wifi", networks.count &&
                              stored(store, "wifi", &networks, sizeof networks, true));
        cJSON_AddBoolToObject(audit, "sub_url", *subscription &&
                              stored(store, "sub_url", subscription, strlen(subscription)+1, false));
        cJSON_AddBoolToObject(audit, "node", *name && stored(store, "node", name, strlen(name)+1, false));
        size_t len = strlen(rules_text)+1;
        cJSON_AddBoolToObject(audit, "rules", stored(store, "rules_v2", rules_text, len, true) ||
                              stored(store, "rules", rules_text, len, false));
        cJSON_AddBoolToObject(audit, "error", stored(store, "error", last_error, strlen(last_error)+1, false));
        void *packed = node_list_pack(nodes, &len);
        cJSON_AddBoolToObject(audit, "nodes_v2", packed && stored(cache, "nodes_v2", packed, len, true));
        free(packed);
        cJSON_AddBoolToObject(audit, "latency_v1", latencies &&
                              stored(cache, "latency_v1", latencies, nodes->count*sizeof *latencies, true));
        cJSON_AddBoolToObject(audit, "geoip_url", *geoip_url &&
                              stored(store, "geoip_url", geoip_url, strlen(geoip_url)+1, false));
        cJSON_AddBoolToObject(audit, "geoip_blob", geoip_blob_ok);
    }
    xSemaphoreGive(lock);
    return local_resp_set_json(out, status_text, obj);
}

static esp_err_t status_data(httpd_req_t *r)
{
    local_resp_t resp = {0};
    esp_err_t rc = build_status_resp(r->uri, "200 OK", &resp);
    if (rc == ESP_OK) rc = local_resp_send_httpd(r, &resp);
    local_resp_free(&resp);
    return rc;
}

static const char *text_field(cJSON *obj, const char *key)
{
    const char *s = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(obj, key));
    return s ? s : "";
}

static const char *save_rules(const char *text)
{
    if (!text || strlen(text) >= RULES_TEXT_CAP) return "规则最多 16384 字节";
    rule_list_t *next = heap_caps_malloc(sizeof *next, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!next) return "内存不足";
    const char *error = NULL;
    if (routing_parse(text, next) != ESP_OK) {
        error = "请检查规则格式，最多 256 条，MATCH 放在最后";
    } else if (nvs_set_blob(store, "rules_v2", text, strlen(text)+1) != ESP_OK || nvs_commit(store) != ESP_OK) {
        error = "保存规则失败";
    } else {
        xSemaphoreTake(lock, portMAX_DELAY);
        *rules = *next;
        strcpy(rules_text, text);
        xSemaphoreGive(lock);
        ESP_LOGI(TAG, "rules saved count=%d", next->count);
    }
    free(next);
    return error;
}

static const char *choose(const char *name)
{
    const char *error = "节点不存在";
    xSemaphoreTake(lock, portMAX_DELAY);
    for (int i = 0; i < nodes->count; ++i) {
        if (!strcmp(nodes->items[i].name, name)) {
            if (nvs_set_str(store, "node", name) == ESP_OK && nvs_commit(store) == ESP_OK) {
                selected = i;
                ESP_LOGI(TAG, "NVS selected=%d", i);
                error = NULL;
            } else error = "保存节点失败";
            break;
        }
    }
    xSemaphoreGive(lock);
    return error;
}

static const char *choose_egress(const char *name)
{
    bool wifi;
    if (!parse_egress(name, &wifi)) return "代理出口仅支持 host 或 wifi";
    xSemaphoreTake(lock, portMAX_DELAY);
    esp_err_t result = nvs_set_str(store, "egress", name);
    if (result == ESP_OK) result = nvs_commit(store);
    if (result == ESP_OK) {
        atomic_fetch_add(&egress_manual_gen, 1);
        if (wifi_egress != wifi) {
            wifi_egress = wifi;
            stream_egress_reset(wifi);
        }
    }
    xSemaphoreGive(lock);
    if (result == ESP_OK) ESP_LOGI(TAG, "egress set=%s", name);
    return result == ESP_OK ? NULL : "保存代理出口失败";
}

static void apply_boot_egress(bool wifi, uint32_t expected_gen,
                              boot_egress_action_t action, uint8_t attempts,
                              bool host_ok, int ms)
{
    const char *name = wifi ? "wifi" : "host";
    xSemaphoreTake(changes, portMAX_DELAY);
    xSemaphoreTake(lock, portMAX_DELAY);
    bool cancelled = atomic_load(&egress_manual_gen) != expected_gen;
    esp_err_t rc = ESP_OK;
    if (!cancelled) {
        rc = nvs_set_str(store, "egress", name);
        if (rc == ESP_OK) rc = nvs_commit(store);
        if (rc == ESP_OK) {
            if (wifi_egress != wifi) {
                wifi_egress = wifi;
                stream_egress_reset(wifi);
            }
            boot_probe.state = action;
            boot_probe.attempts = attempts;
            boot_probe.host_ok = host_ok;
            boot_probe.ms = ms;
        }
    }
    xSemaphoreGive(lock);
    xSemaphoreGive(changes);
    if (cancelled)
        ESP_LOGI(TAG, "boot egress: cancelled by manual change");
    else if (rc != ESP_OK)
        ESP_LOGW(TAG, "boot egress: NVS write failed (%s)", esp_err_to_name(rc));
}

static void boot_egress_task(void *arg)
{
    (void)arg;
    uint32_t boot_gen = atomic_load(&egress_manual_gen);
    // Allow USB enumeration and DHCP .2 lease to settle before attempt 1.
    for (int waited = 0; waited < 5000 && !usb_gadget_link(); waited += 100) {
        if (atomic_load(&egress_manual_gen) != boot_gen) vTaskDelete(NULL);
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    if (usb_gadget_link()) {
        for (int waited = 0; waited < 4000 && !usb_gadget_host_leased(); waited += 100) {
            if (atomic_load(&egress_manual_gen) != boot_gen) vTaskDelete(NULL);
            vTaskDelay(pdMS_TO_TICKS(100));
        }
        if (usb_gadget_host_leased())
            vTaskDelay(pdMS_TO_TICKS(500));
    }
    boot_egress_probe_t probes[BOOT_EGRESS_MAX_ATTEMPTS] = {0};
    for (size_t i = 0; i < BOOT_EGRESS_MAX_ATTEMPTS; ++i) {
        if (atomic_load(&egress_manual_gen) != boot_gen) break;
        bool link = usb_gadget_link();
        int ms = 0;
        bool ok = link && stream_probe_host_uplink(HOST_PROBE_TIMEOUT_MS, &ms);
        probes[i] = (boot_egress_probe_t){.usb_link = link, .host_ok = ok};
        int64_t now_ms = esp_timer_get_time() / 1000;
        boot_egress_decision_t dec = boot_egress_decide(probes, i + 1, now_ms);
        if (dec.action == BOOT_EGRESS_HOST) {
            ESP_LOGI(TAG, "boot egress: attempt %u OK (%dms) -> host", (unsigned)(i + 1), ms);
            apply_boot_egress(false, boot_gen, dec.action, (uint8_t)(i + 1), true, ms);
            break;
        }
        if (dec.action == BOOT_EGRESS_WIFI) {
            ESP_LOGW(TAG, "boot egress: attempt %u failed (%dms, usb=%d) -> wifi",
                     (unsigned)(i + 1), ms, (int)link);
            apply_boot_egress(true, boot_gen, dec.action, (uint8_t)(i + 1), false, ms);
            break;
        }
        ESP_LOGW(TAG, "boot egress: attempt %u failed (%dms, usb=%d), retrying in %ds",
                 (unsigned)(i + 1), ms, (int)link, BOOT_EGRESS_RETRY_DELAY_MS / 1000);
        xSemaphoreTake(lock, portMAX_DELAY);
        if (atomic_load(&egress_manual_gen) == boot_gen) {
            boot_probe.state = BOOT_EGRESS_RETRY;
            boot_probe.attempts = (uint8_t)(i + 1);
            boot_probe.host_ok = false;
            boot_probe.ms = ms;
        }
        xSemaphoreGive(lock);
        while (esp_timer_get_time() / 1000 < dec.next_retry_ms &&
               atomic_load(&egress_manual_gen) == boot_gen) {
            vTaskDelay(pdMS_TO_TICKS(500));
        }
    }
    vTaskDelete(NULL);
}

static esp_err_t build_egress_probe_resp(local_resp_t *out)
{
    bool usb = usb_gadget_link();
    int ms = 0;
    bool ok = usb && stream_probe_host_uplink(HOST_PROBE_TIMEOUT_MS, &ms);
    ESP_LOGI(TAG, "egress probe: ok=%d usb=%d ms=%d", (int)ok, (int)usb, ms);
    cJSON *obj = cJSON_CreateObject();
    if (!obj) {
        local_resp_set_text(out, "500 Internal Server Error", "text/plain; charset=utf-8",
                            "Out of memory", true);
        return ESP_ERR_NO_MEM;
    }
    cJSON_AddBoolToObject(obj, "ok", ok);
    cJSON_AddBoolToObject(obj, "usb", usb);
    cJSON_AddNumberToObject(obj, "ms", ms);
    return local_resp_set_json(out, "200 OK", obj);
}

static esp_err_t egress_probe_handler(httpd_req_t *r)
{
    local_resp_t resp = {0};
    esp_err_t rc = build_egress_probe_resp(&resp);
    if (rc == ESP_OK) rc = local_resp_send_httpd(r, &resp);
    local_resp_free(&resp);
    return rc;
}

static const char *set_gproxy(bool enabled)
{
    uint8_t val = enabled ? 1 : 0;
    xSemaphoreTake(lock, portMAX_DELAY);
    esp_err_t result = nvs_set_blob(store, "gproxy", &val, sizeof val);
    if (result == ESP_OK) result = nvs_commit(store);
    if (result == ESP_OK) gproxy = enabled;
    xSemaphoreGive(lock);
    if (result == ESP_OK) ESP_LOGI(TAG, "NVS gproxy=%d", (int)enabled);
    return result == ESP_OK ? NULL : "保存配置失败";
}

static const char *ap_set(bool on)
{
    esp_err_t err = on ? start_ap() : stop_ap();
    if (err != ESP_OK) return "保存配置失败";
    uint8_t val = on ? 1 : 0;
    xSemaphoreTake(lock, portMAX_DELAY);
    esp_err_t result = nvs_set_blob(store, "ap_manual", &val, sizeof val);
    if (result == ESP_OK) result = nvs_commit(store);
    if (result == ESP_OK) {
        ap_manual = on;
        ap_manual_set = true;
    }
    xSemaphoreGive(lock);
    if (result == ESP_OK) ESP_LOGI(TAG, "NVS ap_manual=%d", (int)on);
    return result == ESP_OK ? NULL : "保存配置失败";
}

static const char *sta_disc(void)
{
    async_ops_wifi_cancel(&async_ops);
    xEventGroupSetBits(wifi_bits, STA_ABORT);
    esp_err_t err = esp_wifi_disconnect();
    if (err != ESP_OK) return "保存配置失败";
    xEventGroupClearBits(wifi_bits, STA_UP);
    xSemaphoreTake(lock, portMAX_DELAY);
    sta_manual_off = true;
    connected_ssid[0] = '\0';
    xSemaphoreGive(lock);
    ESP_LOGI(TAG, "STA manually disconnected");
    return NULL;
}

static const char *forget_wifi_named(const char *name)
{
    bool found = false;
    xSemaphoreTake(lock, portMAX_DELAY);
    for (unsigned i = 0; i < networks.count; i++) {
        if (!strcmp(networks.saved[i].ssid, name)) {
            found = true;
            break;
        }
    }
    xSemaphoreGive(lock);
    if (!found) return "网络不存在";
    if (forget_wifi(name) != ESP_OK) return "保存 Wi-Fi 失败";
    xSemaphoreTake(lock, portMAX_DELAY);
    unsigned count = networks.count;
    xSemaphoreGive(lock);
    ESP_LOGI(TAG, "NVS wifi removed count=%u", count);
    return NULL;
}

// Resolve by name after obtaining the same lock used for subscription refresh.
static esp_err_t select_item_resp(const char *name, const char *(*apply)(const char *),
                                  local_resp_t *out)
{
    if (!name) return ESP_ERR_INVALID_ARG;
    xSemaphoreTake(changes, portMAX_DELAY);
    const char *error = apply(name);
    record_error(error);
    esp_err_t result = build_status_resp("/api/status", error ? "422 Unprocessable Entity" : "200 OK", out);
    xSemaphoreGive(changes);
    return result;
}

static esp_err_t send_async_result_resp(async_start_result_t res, bool is_geoip, local_resp_t *out)
{
    if (res.http_status == 202)
        return build_status_resp("/api/status", "202 Accepted", out);
    if (res.http_status == 409) {
        cJSON *obj = cJSON_CreateObject();
        if (!obj) {
            local_resp_set_text(out, "500 Internal Server Error", "text/plain; charset=utf-8",
                                "Out of memory", true);
            return ESP_ERR_NO_MEM;
        }
        cJSON_AddStringToObject(obj, "error", res.error ? res.error : "同步进行中");
        return local_resp_set_json(out, "409 Conflict", obj);
    }
    if (is_geoip) {
        xSemaphoreTake(lock, portMAX_DELAY);
        strlcpy(geoip_error, res.error ? res.error : "", sizeof geoip_error);
        xSemaphoreGive(lock);
    }
    record_error(res.error);
    return build_status_resp("/api/status",
                             res.http_status == 500 ? "500 Internal Server Error"
                                                    : "422 Unprocessable Entity",
                             out);
}

static esp_err_t handle_post_resp(const char *path, const char *type,
                                  const char *raw, size_t raw_len, local_resp_t *out)
{
    if (!path || !type || strcmp(type, "application/json") ||
        !raw || !raw_len || raw_len > LOCAL_PORTAL_MAX_BODY) {
        local_resp_set_text(out, "400 Bad Request", "text/plain; charset=utf-8",
                            "Expected JSON", true);
        return ESP_OK;
    }
    cJSON *body = cJSON_ParseWithOpts(raw, NULL, true);
    ESP_LOGI("post", "%s len=%u raw='%s'", path, (unsigned)raw_len, raw);
    if (!cJSON_IsObject(body)) {
        cJSON_Delete(body);
        local_resp_set_text(out, "400 Bad Request", "text/plain; charset=utf-8",
                            "Invalid JSON", true);
        return ESP_OK;
    }
    if (!strcmp(path, "/api/test")) {
        xSemaphoreTake(lock, portMAX_DELAY);
        const char *error = start_tests(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(body, "all")),
                                        text_field(body, "name"));
        xSemaphoreGive(lock);
        cJSON_Delete(body);
        if (error) {
            cJSON *obj = cJSON_CreateObject();
            if (!obj) {
                local_resp_set_text(out, "500 Internal Server Error", "text/plain; charset=utf-8",
                                    "Out of memory", true);
                return ESP_ERR_NO_MEM;
            }
            cJSON_AddStringToObject(obj, "error", error);
            return local_resp_set_json(out, "409 Conflict", obj);
        }
        return build_status_resp("/api/status", "202 Accepted", out);
    }
    if (!strcmp(path, "/api/gproxy")) {
        cJSON *val = cJSON_GetObjectItemCaseSensitive(body, "gproxy");
        if (!val) val = cJSON_GetObjectItemCaseSensitive(body, "enabled");
        if (!cJSON_IsBool(val)) {
            cJSON_Delete(body);
            local_resp_set_text(out, "400 Bad Request", "text/plain; charset=utf-8",
                                "Expected boolean", true);
            return ESP_OK;
        }
        bool enabled = cJSON_IsTrue(val);
        cJSON_Delete(body);
        xSemaphoreTake(changes, portMAX_DELAY);
        const char *error = set_gproxy(enabled);
        record_error(error);
        esp_err_t result = build_status_resp("/api/status",
                                             error ? "422 Unprocessable Entity" : "200 OK", out);
        xSemaphoreGive(changes);
        return result;
    }
    if (!strcmp(path, "/api/ap")) {
        cJSON *val = cJSON_GetObjectItemCaseSensitive(body, "on");
        if (!cJSON_IsBool(val)) {
            cJSON_Delete(body);
            cJSON *obj = cJSON_CreateObject();
            if (!obj) {
                local_resp_set_text(out, "500 Internal Server Error", "text/plain; charset=utf-8",
                                    "Out of memory", true);
                return ESP_ERR_NO_MEM;
            }
            cJSON_AddStringToObject(obj, "error", "Expected boolean");
            return local_resp_set_json(out, "422 Unprocessable Entity", obj);
        }
        bool on = cJSON_IsTrue(val);
        cJSON_Delete(body);
        xSemaphoreTake(changes, portMAX_DELAY);
        const char *error = ap_set(on);
        record_error(error);
        esp_err_t result = build_status_resp("/api/status",
                                             error ? "422 Unprocessable Entity" : "200 OK", out);
        xSemaphoreGive(changes);
        return result;
    }
    if (!strcmp(path, "/api/sta_disc")) {
        cJSON_Delete(body);
        xSemaphoreTake(changes, portMAX_DELAY);
        const char *error = sta_disc();
        record_error(error);
        esp_err_t result = build_status_resp("/api/status",
                                             error ? "422 Unprocessable Entity" : "200 OK", out);
        xSemaphoreGive(changes);
        return result;
    }
    if (!strcmp(path, "/api/geoip")) {
        char cur_url[1025];
        xSemaphoreTake(lock, portMAX_DELAY);
        strlcpy(cur_url, geoip_url, sizeof cur_url);
        xSemaphoreGive(lock);
        bool keep_url = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(body, "keep_url"));
        async_start_result_t res = async_ops_start_geoip_ex(&async_ops, text_field(body, "geoip_url"),
                                                            cur_url, keep_url);
        cJSON_Delete(body);
        if (res.http_status == 202) {
            xSemaphoreTake(lock, portMAX_DELAY);
            geoip_error[0] = 0;
            xSemaphoreGive(lock);
        }
        return send_async_result_resp(res, true, out);
    }
    if (!strcmp(path, "/api/sta")) {
        const char *name = text_field(body, "name");
        network_t net = {0};
        bool found = false;
        xSemaphoreTake(lock, portMAX_DELAY);
        for (unsigned i = 0; i < networks.count; i++) {
            if (!strcmp(networks.saved[i].ssid, name)) {
                net = networks.saved[i];
                found = true;
                break;
            }
        }
        xSemaphoreGive(lock);
        cJSON_Delete(body);
        if (!found) {
            record_error("网络不存在");
            return build_status_resp("/api/status", "422 Unprocessable Entity", out);
        }
        return send_async_result_resp(async_ops_start_wifi(&async_ops, net.ssid, net.password, true),
                                      false, out);
    }
    if (!strcmp(path, "/api/wifi_del")) {
        if (async_ops_wifi_busy(&async_ops)) {
            cJSON_Delete(body);
            cJSON *obj = cJSON_CreateObject();
            if (!obj) {
                local_resp_set_text(out, "500 Internal Server Error", "text/plain; charset=utf-8",
                                    "Out of memory", true);
                return ESP_ERR_NO_MEM;
            }
            cJSON_AddStringToObject(obj, "error", "请等待连接结束");
            return local_resp_set_json(out, "409 Conflict", obj);
        }
        esp_err_t result = select_item_resp(text_field(body, "name"), forget_wifi_named, out);
        cJSON_Delete(body);
        return result;
    }
    const char *(*apply)(const char *) = NULL;
    if (!strcmp(path, "/api/select")) apply = choose;
    if (!strcmp(path, "/api/egress")) apply = choose_egress;
    if (apply) {
        esp_err_t result = select_item_resp(text_field(body, "name"), apply, out);
        cJSON_Delete(body);
        return result;
    }
    if (strcmp(path, "/save")) {
        cJSON_Delete(body);
        local_resp_set_text(out, "404 Not Found", "text/plain; charset=utf-8",
                            "Not found", true);
        return ESP_OK;
    }
    cJSON *rules_field = cJSON_GetObjectItemCaseSensitive(body, "rules");
    const char *ssid = text_field(body, "ssid");
    const char *password = text_field(body, "password");
    const char *sub_url = text_field(body, "sub_url");
    bool keep_url = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(body, "keep_url"));
    if (rules_field) {
        xSemaphoreTake(changes, portMAX_DELAY);
        const char *error = save_rules(cJSON_GetStringValue(rules_field));
        xSemaphoreGive(changes);
        if (error || (!*ssid && !*sub_url)) {
            cJSON_Delete(body);
            record_error(error);
            return build_status_resp("/api/status",
                                     error ? "422 Unprocessable Entity" : "200 OK", out);
        }
    }
    char cur_sub[1025];
    xSemaphoreTake(lock, portMAX_DELAY);
    strlcpy(cur_sub, subscription, sizeof cur_sub);
    xSemaphoreGive(lock);
    if (*ssid && *sub_url) {
        if (!async_sub_url_valid(sub_url)) {
            cJSON_Delete(body);
            return send_async_result_resp((async_start_result_t){422, "请输入 HTTP 或 HTTPS 订阅链接"},
                                          false, out);
        }
        xSemaphoreTake(lock, portMAX_DELAY);
        const char *conflict = async_ops.wifi.state == ASYNC_WIFI_CONNECTING ? "Wi-Fi 连接进行中" :
                               async_ops.dl.state == ASYNC_DL_DOWNLOADING ? "同步进行中" :
                               batch.running ? "请等待测试结束再保存配置" : NULL;
        xSemaphoreGive(lock);
        if (conflict) {
            cJSON_Delete(body);
            return send_async_result_resp((async_start_result_t){409, conflict}, false, out);
        }
        async_start_result_t wr = async_ops_start_wifi(&async_ops, ssid, password, false);
        if (wr.http_status != 202) {
            cJSON_Delete(body);
            return send_async_result_resp(wr, false, out);
        }
        async_start_result_t sr = async_ops_start_sub(&async_ops, sub_url, cur_sub, keep_url);
        cJSON_Delete(body);
        return send_async_result_resp(sr, false, out);
    }
    if (*ssid) {
        async_start_result_t res = async_ops_start_wifi(&async_ops, ssid, password, false);
        cJSON_Delete(body);
        return send_async_result_resp(res, false, out);
    }
    async_start_result_t res = async_ops_start_sub(&async_ops, sub_url, cur_sub, keep_url);
    cJSON_Delete(body);
    return send_async_result_resp(res, false, out);
}

static esp_err_t post(httpd_req_t *r)
{
    char type[64];
    if (httpd_req_get_hdr_value_str(r, "Content-Type", type, sizeof type) != ESP_OK ||
        strcmp(type, "application/json") || !r->content_len || r->content_len > LOCAL_PORTAL_MAX_BODY)
        return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "Expected JSON");
    char *raw = heap_caps_calloc(1, r->content_len + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!raw) return ESP_ERR_NO_MEM;
    size_t pos = 0;
    while (pos < r->content_len) {
        int n = httpd_req_recv(r, raw + pos, r->content_len - pos);
        if (n <= 0) { free(raw); return ESP_FAIL; }
        pos += n;
    }
    local_resp_t resp = {0};
    esp_err_t rc = handle_post_resp(r->uri, type, raw, r->content_len, &resp);
    free(raw);
    if (rc == ESP_OK) rc = local_resp_send_httpd(r, &resp);
    local_resp_free(&resp);
    return rc;
}

static esp_err_t serve_file(httpd_req_t *r)
{
    bool js = !strcmp(r->uri, "/app.js");
    FILE *f = fopen(js ? "/www/app.js" : "/www/index.html", "rb");
    if (!f) return httpd_resp_send_err(r, HTTPD_404_NOT_FOUND, "Missing asset");
    httpd_resp_set_type(r, js ? "application/javascript; charset=utf-8" : "text/html; charset=utf-8");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    httpd_resp_set_hdr(r, "X-Frame-Options", "DENY");
    char buf[1024];
    size_t n;
    esp_err_t result = ESP_OK;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) {
        result = httpd_resp_send_chunk(r, buf, n);
        if (result != ESP_OK) break;
    }
    fclose(f);
    return result == ESP_OK ? httpd_resp_send_chunk(r, NULL, 0) : result;
}

static esp_err_t captive(httpd_req_t *r)
{
    if (!atomic_load(&portal)) return httpd_resp_send_err(r, HTTPD_404_NOT_FOUND, "Not found");
    httpd_resp_set_status(r, "302 Found");
    httpd_resp_set_hdr(r, "Location", "http://" PORTAL_IP "/");
    return httpd_resp_sendstr(r, "");
}

// esp_http_server may expose IPv4 peers as IPv4-mapped IPv6 sockets.
static bool socket_ipv4(const struct sockaddr_storage *addr, uint32_t *ip)
{
    if (addr->ss_family == AF_INET) {
        *ip = ((const struct sockaddr_in *)addr)->sin_addr.s_addr;
        return true;
    }
    if (addr->ss_family != AF_INET6) return false;
    const struct in6_addr *v6 = &((const struct sockaddr_in6 *)addr)->sin6_addr;
    if (!IN6_IS_ADDR_V4MAPPED(v6)) return false;
    memcpy(ip, &v6->s6_addr[12], 4);
    return true;
}

static bool local_client(int fd, bool web)
{
    struct sockaddr_storage addr;
    socklen_t size = sizeof addr;
    uint32_t local, peer;
    if (getsockname(fd, (struct sockaddr *)&addr, &size) || !socket_ipv4(&addr, &local)) return false;
    size = sizeof addr;
    if (getpeername(fd, (struct sockaddr *)&addr, &size) || !socket_ipv4(&addr, &peer)) return false;
    esp_netif_ip_info_t lan = {0};
    if (xEventGroupGetBits(wifi_bits) & STA_UP) esp_netif_get_ip_info(sta, &lan);
    return gateway_accepts(local, peer, inet_addr(USB_IP), inet_addr(USB_GATEWAY),
                           lan.ip.addr, lan.netmask.addr, inet_addr(PORTAL_IP),
                           web && atomic_load(&portal));
}

bool config_proxy_client(int fd)
{
    return local_client(fd, false);
}

static esp_err_t local_only(httpd_handle_t server, int fd)
{
    return local_client(fd, true) ? ESP_OK : ESP_FAIL;
}

static void *psram_alloc(size_t size)
{
    return heap_caps_malloc(size ? size : 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

static void load_static_asset(const char *fs_path, const char *content_type,
                              bool head_only, local_resp_t *out)
{
    FILE *f = fopen(fs_path, "rb");
    if (!f) {
        local_resp_set_text(out, "404 Not Found", "text/plain; charset=utf-8",
                            "Missing asset", true);
        return;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        local_resp_set_text(out, "500 Internal Server Error", "text/plain; charset=utf-8",
                            "Read failed", true);
        return;
    }
    long sz = ftell(f);
    if (sz < 0 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        local_resp_set_text(out, "500 Internal Server Error", "text/plain; charset=utf-8",
                            "Read failed", true);
        return;
    }
    local_resp_free(out);
    if (head_only) {
        fclose(f);
        out->status_text = "200 OK";
        out->content_type = content_type;
        out->no_store = true;
        out->frame_deny = true;
        out->body_len = (size_t)sz;
        return;
    }
    char *buf = psram_alloc((size_t)sz);
    if (!buf) {
        fclose(f);
        local_resp_set_text(out, "500 Internal Server Error", "text/plain; charset=utf-8",
                            "Out of memory", true);
        return;
    }
    size_t got = sz > 0 ? fread(buf, 1, (size_t)sz, f) : 0;
    fclose(f);
    if (got != (size_t)sz) {
        free(buf);
        local_resp_set_text(out, "500 Internal Server Error", "text/plain; charset=utf-8",
                            "Read failed", true);
        return;
    }
    out->status_text = "200 OK";
    out->content_type = content_type;
    out->no_store = true;
    out->frame_deny = true;
    out->body = buf;
    out->body_len = got;
    out->body_owned = true;
}

// Run LittleFS/NVS work on httpd's internal-RAM stack because proxy_srv workers use PSRAM stacks.
typedef struct {
    atomic_int refs;
    SemaphoreHandle_t done;
    local_portal_req_t req;
    local_portal_route_t route;
    char *req_body;
    size_t req_body_len;
    local_resp_t resp;
} local_portal_job_t;

static void release_local_portal_job(local_portal_job_t *job)
{
    if (atomic_fetch_sub(&job->refs, 1) == 1) {
        free(job->req_body);
        local_resp_free(&job->resp);
        if (job->done) vSemaphoreDelete(job->done);
        free(job);
    }
}

static void local_portal_work(void *arg)
{
    local_portal_job_t *job = arg;
    switch (job->route) {
    case LOCAL_ROUTE_INDEX:
        load_static_asset("/www/index.html", "text/html; charset=utf-8",
                          job->req.head_only, &job->resp);
        break;
    case LOCAL_ROUTE_APP_JS:
        load_static_asset("/www/app.js", "application/javascript; charset=utf-8",
                          job->req.head_only, &job->resp);
        break;
    case LOCAL_ROUTE_STATUS:
        build_status_resp(job->req.uri, "200 OK", &job->resp);
        break;
    case LOCAL_ROUTE_EGRESS_PROBE:
        build_egress_probe_resp(&job->resp);
        break;
    case LOCAL_ROUTE_POST_API:
        handle_post_resp(job->req.path, job->req.content_type,
                         job->req_body, job->req_body_len, &job->resp);
        break;
    default:
        local_resp_set_text(&job->resp, "404 Not Found", "text/plain; charset=utf-8",
                            "Not found", true);
        break;
    }
    xSemaphoreGive(job->done);
    release_local_portal_job(job);
}

static const char *local_portal_err_status(int code)
{
    switch (code) {
    case 413: return "413 Payload Too Large";
    case 414: return "414 URI Too Long";
    case 431: return "431 Request Header Fields Too Large";
    case 500: return "500 Internal Server Error";
    default:  return "400 Bad Request";
    }
}

void config_serve_local_portal(int fd, const uint8_t *first_line, size_t first_line_len)
{
    local_portal_req_t req;
    char *body = NULL;
    size_t body_len = 0;
    int rc = local_portal_read_request(fd, first_line, first_line_len,
                                       &req, &body, &body_len, psram_alloc);
    if (rc < 0) {
        free(body);
        return;
    }
    if (rc > 0) {
        free(body);
        const char *st = local_portal_err_status(rc);
        local_portal_write_response(fd, st, "text/plain; charset=utf-8",
                                    st, strlen(st), true, false, false);
        return;
    }
    local_portal_route_t route = local_portal_match_route(req.method, req.path);
    if (route == LOCAL_ROUTE_NOT_FOUND) {
        free(body);
        static const char msg[] = "Not found";
        local_portal_write_response(fd, "404 Not Found", "text/plain; charset=utf-8",
                                    msg, sizeof msg - 1, true, false, req.head_only);
        return;
    }
    if (route == LOCAL_ROUTE_METHOD_NOT_ALLOWED) {
        free(body);
        static const char msg[] = "Method not allowed";
        local_portal_write_response(fd, "405 Method Not Allowed", "text/plain; charset=utf-8",
                                    msg, sizeof msg - 1, true, false, req.head_only);
        return;
    }
    if (!web_server || !local_portal_lock) {
        free(body);
        static const char msg[] = "Portal unavailable";
        local_portal_write_response(fd, "503 Service Unavailable", "text/plain; charset=utf-8",
                                    msg, sizeof msg - 1, true, false, req.head_only);
        return;
    }
    local_portal_job_t *job = calloc(1, sizeof *job);
    if (!job) {
        free(body);
        static const char msg[] = "Out of memory";
        local_portal_write_response(fd, "500 Internal Server Error", "text/plain; charset=utf-8",
                                    msg, sizeof msg - 1, true, false, req.head_only);
        return;
    }
    job->done = xSemaphoreCreateBinary();
    if (!job->done) {
        free(body);
        free(job);
        static const char msg[] = "Out of memory";
        local_portal_write_response(fd, "500 Internal Server Error", "text/plain; charset=utf-8",
                                    msg, sizeof msg - 1, true, false, req.head_only);
        return;
    }
    atomic_init(&job->refs, 2);
    job->req = req;
    job->route = route;
    job->req_body = body;
    job->req_body_len = body_len;

    xSemaphoreTake(local_portal_lock, portMAX_DELAY);
    esp_err_t qrc = httpd_queue_work(web_server, local_portal_work, job);
    xSemaphoreGive(local_portal_lock);
    if (qrc != ESP_OK) {
        release_local_portal_job(job);
        release_local_portal_job(job);
        static const char msg[] = "Portal busy";
        local_portal_write_response(fd, "503 Service Unavailable", "text/plain; charset=utf-8",
                                    msg, sizeof msg - 1, true, false, req.head_only);
        return;
    }
    if (xSemaphoreTake(job->done, pdMS_TO_TICKS(15000)) == pdTRUE) {
        local_portal_write_response(fd,
                                    job->resp.status_text ? job->resp.status_text : "500 Internal Server Error",
                                    job->resp.content_type,
                                    job->resp.body, job->resp.body_len,
                                    job->resp.no_store, job->resp.frame_deny,
                                    req.head_only);
    } else {
        static const char msg[] = "Portal timeout";
        local_portal_write_response(fd, "504 Gateway Timeout", "text/plain; charset=utf-8",
                                    msg, sizeof msg - 1, true, false, req.head_only);
    }
    release_local_portal_job(job);
}

static esp_err_t start_http(void)
{
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.stack_size = 14336;
    cfg.lru_purge_enable = true;
    cfg.open_fn = local_only;
    cfg.uri_match_fn = httpd_uri_match_wildcard;
    httpd_handle_t server;
    const httpd_uri_t routes[] = {
        {.uri="/", .method=HTTP_GET, .handler=serve_file},
        {.uri="/app.js", .method=HTTP_GET, .handler=serve_file},
        {.uri="/api/nodes", .method=HTTP_GET, .handler=status_data},
        {.uri="/api/status", .method=HTTP_GET, .handler=status_data},
        {.uri="/api/egress/probe", .method=HTTP_GET, .handler=egress_probe_handler},
        {.uri="/save", .method=HTTP_POST, .handler=post},
        {.uri="/api/test", .method=HTTP_POST, .handler=post},
        {.uri="/api/select", .method=HTTP_POST, .handler=post},
        {.uri="/api/egress", .method=HTTP_POST, .handler=post},
        {.uri="/api/gproxy", .method=HTTP_POST, .handler=post},
        {.uri="/api/ap", .method=HTTP_POST, .handler=post},
        {.uri="/api/geoip", .method=HTTP_POST, .handler=post},
        {.uri="/api/sta", .method=HTTP_POST, .handler=post},
        {.uri="/api/sta_disc", .method=HTTP_POST, .handler=post},
        {.uri="/api/wifi_del", .method=HTTP_POST, .handler=post},
        {.uri="/*", .method=HTTP_GET, .handler=captive},
    };
    cfg.max_uri_handlers = sizeof routes/sizeof routes[0];
    ESP_RETURN_ON_ERROR(httpd_start(&server, &cfg), TAG, "web");
    for (int i = 0; i < cfg.max_uri_handlers; ++i)
        ESP_RETURN_ON_ERROR(httpd_register_uri_handler(server, &routes[i]), TAG, "route");
    web_server = server;
    return ESP_OK;
}

static void setup_notice(void *arg)
{
    unsigned ticks = 0;
    unsigned ntp_retry = 0;
    while (true) {
        bool is_portal = atomic_load(&portal);
        if (is_portal && ticks++ % 20 == 0)
            ESP_LOGI(TAG, "setup AP=%s key=%s", hotspot.ap.ssid, hotspot.ap.password);
        if (!(xEventGroupGetBits(wifi_bits) & STA_UP) &&
            !async_ops_wifi_busy(&async_ops) &&
            xSemaphoreTake(wifi_lock, 0) == pdTRUE) {
            xSemaphoreTake(lock, portMAX_DELAY);
            unsigned count = networks.count;
            bool manual_off = ap_manual_set && !ap_manual;
            bool manual_on = ap_manual_set && ap_manual;
            bool sta_off = sta_manual_off;
            bool auto_failed = sta_auto_failed;
            network_t net = count ? networks.saved[networks.active] : (network_t){0};
            xSemaphoreGive(lock);
            is_portal = atomic_load(&portal);
            if (!(xEventGroupGetBits(wifi_bits) & STA_UP) && !async_ops_wifi_busy(&async_ops)) {
                if (wifi_should_auto_join(is_portal, manual_on, auto_failed, count, sta_off)) {
                    esp_err_t rc = join_wifi_ex(net.ssid, net.password, false, 0);
                    if (rc != ESP_OK && rc != ESP_ERR_INVALID_STATE) {
                        xSemaphoreTake(lock, portMAX_DELAY);
                        sta_auto_failed = true;
                        xSemaphoreGive(lock);
                        ESP_ERROR_CHECK_WITHOUT_ABORT(start_ap());
                        record_error("Wi-Fi 已断开，请重新配网");
                    }
                } else if (!is_portal && wifi_idle_action(count, manual_off, sta_off) == WIFI_ACTION_START_AP) {
                    ESP_ERROR_CHECK_WITHOUT_ABORT(start_ap());
                }
            }
            xSemaphoreGive(wifi_lock);
        }
        if ((xEventGroupGetBits(wifi_bits) & STA_UP) && time(NULL) < 1700000000) {
            if (ntp_retry == 0 || ntp_retry >= 30) {
                ntp_retry = 1;
                stream_sta_sync_time();
            } else {
                ntp_retry++;
            }
        } else {
            ntp_retry = 0;
        }
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}

static bool persist_ap_key(const char *key, void *ctx)
{
    (void)ctx;
    esp_err_t rc = nvs_set_str(store, "ap_key", key);
    if (rc == ESP_OK) rc = nvs_commit(store);
    ESP_ERROR_CHECK_WITHOUT_ABORT(rc);
    return rc == ESP_OK;
}

typedef struct {
    SemaphoreHandle_t done;
    esp_err_t rc;
    geoip_recover_result_t result;
} geoip_init_job_t;

static void geoip_init_task(void *arg)
{
    geoip_init_job_t *job = arg;
    job->rc = geoip_overlay_recover(GEOIP_BLOB_PATH, geoip_backup_load_cb, NULL,
                                    &geoip_db, &job->result);
    xSemaphoreGive(job->done);
    vTaskDelete(NULL);
}

static esp_err_t boot_recover_geoip(geoip_recover_result_t *result_out)
{
    geoip_init_job_t job = {
        .done = xSemaphoreCreateBinary(),
        .rc = ESP_FAIL,
        .result = GEOIP_RECOVER_EMBEDDED_FALLBACK,
    };
    if (!job.done) {
        if (result_out) *result_out = GEOIP_RECOVER_EMBEDDED_FALLBACK;
        return geoip_load(&geoip_db);
    }
    // LittleFS/NVS writes need an internal RAM stack larger than app_main's default 3584 B.
    if (xTaskCreatePinnedToCore(geoip_init_task, "geoip-init", 8192, &job, 4, NULL, 0) == pdPASS) {
        xSemaphoreTake(job.done, portMAX_DELAY);
    } else {
        ESP_LOGW(TAG, "geoip-init task failed, loading without recovery");
        job.rc = geoip_load(&geoip_db);
        job.result = job.rc == ESP_OK && geoip_db.from_file ? GEOIP_RECOVER_EXISTING
                                                            : GEOIP_RECOVER_EMBEDDED_FALLBACK;
    }
    vSemaphoreDelete(job.done);
    if (result_out) *result_out = job.result;
    return job.rc;
}

esp_err_t config_web_start(node_list_t *out_nodes)
{
    if (!out_nodes) return ESP_ERR_INVALID_ARG;
    nodes = out_nodes;
    nodes->count = 0;
    lock = xSemaphoreCreateMutex();
    changes = xSemaphoreCreateMutex();
    wifi_lock = xSemaphoreCreateMutex();
    local_portal_lock = xSemaphoreCreateMutex();
    wifi_bits = xEventGroupCreate();
    rules_text = heap_caps_calloc(1, RULES_TEXT_CAP, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    rules = heap_caps_calloc(1, sizeof *rules, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!lock || !changes || !wifi_lock || !local_portal_lock || !wifi_bits || !rules_text || !rules) return ESP_ERR_NO_MEM;
    const async_ops_hooks_t hooks = {
        .lock = ops_lock,
        .unlock = ops_unlock,
        .test_running = ops_test_running,
        .spawn_wifi = ops_spawn_wifi,
        .spawn_dl = ops_spawn_dl,
        .run_wifi = ops_run_wifi,
        .on_wifi_done = ops_on_wifi_done,
        .run_sub = ops_run_sub,
        .run_geoip = ops_run_geoip,
        .on_dl_done = ops_on_dl_done,
        .run_geoip_ex = ops_run_geoip_ex,
    };
    async_ops_init(&async_ops, &hooks);
    ESP_RETURN_ON_ERROR(nvs_flash_init_partition("nodecache"), TAG, "node cache");
    ESP_RETURN_ON_ERROR(nvs_open_from_partition("nodecache", "vpn", NVS_READWRITE, &cache), TAG, "cache");
    ESP_RETURN_ON_ERROR(nvs_open("vpn", NVS_READWRITE, &store), TAG, "NVS");
    load_config();
    const esp_vfs_littlefs_conf_t fs = {.base_path = "/www", .partition_label = "storage"};
    ESP_RETURN_ON_ERROR(esp_vfs_littlefs_register(&fs), TAG, "mount");
    geoip_recover_result_t geoip_rec = GEOIP_RECOVER_EMBEDDED_FALLBACK;
    ESP_RETURN_ON_ERROR(boot_recover_geoip(&geoip_rec), TAG, "geoip");
    geoip_recovery = geoip_recover_result_str(geoip_rec);
    size_t lfs_total = 0, lfs_used = 0;
    if (esp_littlefs_info("storage", &lfs_total, &lfs_used) != ESP_OK) {
        lfs_total = 0;
        lfs_used = 0;
    }
    ESP_LOGI(TAG, "geoip loaded source=%s recovery=%s v4=%u v6=%u storage=%u/%u",
             geoip_db.from_file ? "littlefs" : "embedded",
             geoip_recovery,
             (unsigned)geoip_db.v4_count, (unsigned)geoip_db.v6_count,
             (unsigned)lfs_used, (unsigned)lfs_total);
    ap = esp_netif_create_default_wifi_ap();
    sta = esp_netif_create_default_wifi_sta();
    if (!ap || !sta) return ESP_ERR_NO_MEM;
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&init), TAG, "wifi");
    ESP_RETURN_ON_ERROR(esp_wifi_set_storage(WIFI_STORAGE_RAM), TAG, "RAM");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_CONNECTED,
                                                  wifi_event, esp_netif_get_default_netif()), TAG, "STA DHCP");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED,
                                                  wifi_event, NULL), TAG, "disconnect event");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                                  wifi_event, NULL), TAG, "IP event");
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), TAG, "STA");
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "wifi start");
    // USB powered gateway. DTIM sleep otherwise stalls every window of a download.
    ESP_RETURN_ON_ERROR(esp_wifi_set_ps(WIFI_PS_NONE), TAG, "wifi power save");
    uint8_t mac[6];
    ESP_RETURN_ON_ERROR(esp_wifi_get_mac(WIFI_IF_AP, mac), TAG, "MAC");
    snprintf((char *)hotspot.ap.ssid, sizeof hotspot.ap.ssid, "esp32-vpn-%02x%02x%02x",
             mac[3], mac[4], mac[5]);
    ap_key_set = ap_key_rotate(ap_key, esp_random(), persist_ap_key, NULL);
    strlcpy((char *)hotspot.ap.password, ap_key, sizeof hotspot.ap.password);
    hotspot.ap.authmode = WIFI_AUTH_WPA2_PSK;
    hotspot.ap.max_connection = 2;
    ESP_LOGI(TAG, "AP config ssid=%s key=%s persisted=%d", hotspot.ap.ssid, ap_key, (int)ap_key_set);
    esp_sntp_config_t ntp = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    ntp.start = true;
    ESP_RETURN_ON_ERROR(esp_netif_sntp_init(&ntp), TAG, "SNTP");
    // setup_notice joins the saved LAN in the background. USB services need no STA lease.
    bool want_ap = ap_manual_set ? ap_manual : !networks.count;
    if (want_ap)
        ESP_RETURN_ON_ERROR(start_ap(), TAG, "AP");
    boot_probe.state = BOOT_EGRESS_PENDING;
    boot_probe.attempts = 0;
    boot_probe.host_ok = false;
    boot_probe.ms = 0;
    atomic_store(&egress_manual_gen, 0);
    if (xTaskCreate(dns_task, "portal-dns", 3072, NULL, 3, NULL) != pdPASS ||
        xTaskCreate(setup_notice, "portal-info", 6144, NULL, 2, NULL) != pdPASS ||
        xTaskCreatePinnedToCore(boot_egress_task, "boot-egress", 5120, NULL, 3, NULL, 0) != pdPASS)
        return ESP_ERR_NO_MEM;
    return start_http();
}
