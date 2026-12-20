#include "proxy_srv.h"
#include "rate.h"
#include "dns_cache.h"
#include "route_decide.h"
#include "tunnel.h"
#include "stream_io.h"
#include "handshake.h"
#include "usb_gadget.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/idf_additions.h"
#include "lwip/api.h"
#include "lwip/priv/sockets_priv.h"
#include "lwip/tcp.h"
#include "lwip/tcpip.h"
#include <errno.h>
#include <arpa/inet.h>
#include <string.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <unistd.h>

enum { WORKERS = 12, QUEUE_DEPTH = 16, BUFFER = 16384 };
static proxy_cfg_t config;
static QueueHandle_t clients;
static _Thread_local int next_client = -1;
static portMUX_TYPE state_lock = portMUX_INITIALIZER_UNLOCKED;
static proxy_state_t last_result;
static portMUX_TYPE stats_lock = portMUX_INITIALIZER_UNLOCKED;
static uint64_t total_up, total_down;
static proxy_rate_t rate_meter;
static double sampled_up_mbps, sampled_down_mbps;
static esp_timer_handle_t rate_timer;
static dns_cache_t *dns_cache;
static SemaphoreHandle_t dns_lock;

static void record_bytes(size_t up, size_t down)
{
    portENTER_CRITICAL(&stats_lock);
    total_up += up;
    total_down += down;
    portEXIT_CRITICAL(&stats_lock);
}

static void sample_rates(void *arg)
{
    (void)arg;
    portENTER_CRITICAL(&stats_lock);
    uint64_t up = total_up;
    uint64_t down = total_down;
    portEXIT_CRITICAL(&stats_lock);

    proxy_rate_sample(&rate_meter, up, down, esp_timer_get_time());

    portENTER_CRITICAL(&stats_lock);
    sampled_up_mbps = rate_meter.up_mbps;
    sampled_down_mbps = rate_meter.down_mbps;
    portEXIT_CRITICAL(&stats_lock);
}

proxy_rates_t proxy_rates(void)
{
    portENTER_CRITICAL(&stats_lock);
    proxy_rates_t r = {.up_mbps = sampled_up_mbps, .down_mbps = sampled_down_mbps};
    portEXIT_CRITICAL(&stats_lock);
    return r;
}

static void record_result(const node_t *node, bool via_wifi, proxy_health_t health)
{
    proxy_state_t result = {.health = health, .via_wifi = via_wifi};
    strlcpy(result.node_name, node->name, sizeof result.node_name);
    portENTER_CRITICAL(&state_lock);
    last_result = result;
    portEXIT_CRITICAL(&state_lock);
}

proxy_state_t proxy_state(void)
{
    proxy_state_t result = {.gproxy = config.gproxy ? *config.gproxy : false};
    node_t node;
    bool via_wifi;
    if (!config.current_node || !config.current_node(&node, &via_wifi)) return result;
    portENTER_CRITICAL(&state_lock);
    result = last_result;
    portEXIT_CRITICAL(&state_lock);
    result.gproxy = config.gproxy ? *config.gproxy : false;
    via_wifi = stream_prefer_wifi(via_wifi);
    if (via_wifi != result.via_wifi || strcmp(result.node_name, node.name)) {
        result.via_wifi = via_wifi;
        strlcpy(result.node_name, node.name, sizeof result.node_name);
        result.health = PROXY_READY;
    }
    return result;
}

// IDF 5.5.6 has no SO_SNDBUF. Only touch the owned upstream on the TCP/IP
// thread. The worker waits for this callback before it can close/reuse the fd.
static void expand_upload(void *arg)
{
    struct lwip_sock *sock = lwip_socket_dbg_get_socket(*(int *)arg);
    if (!sock || !sock->conn || NETCONNTYPE_GROUP(sock->conn->type) != NETCONN_TCP) return;
    struct tcp_pcb *pcb = sock->conn->pcb.tcp;
    if (!pcb || pcb->state != ESTABLISHED || TCP_SND_QUEUELEN < 16) return;
    // snd_buf is remaining credit. ACKs will return bytes already in flight.
    pcb->snd_buf = proxy_upload_credit(pcb->snd_buf, TCP_SND_BUF, pcb->mss);
}

static void bridge_loop(int client, int upstream, tunnel_t *s, uint8_t *buf, const node_t *node,
                        bool via_wifi, size_t uploaded)
{
    int nfds = (client > upstream ? client : upstream) + 1;
    bool input = true;
    size_t down = 0;
    bool answered = false;
    size_t client_rd = 0;
    size_t up_wr = 0;
    uint32_t sel_n = 0;
    int64_t last_io = esp_timer_get_time();
    int64_t last_up_log = last_io;
    while (via_wifi || usb_gadget_link()) {
        fd_set readable;
        FD_ZERO(&readable);
        if (input) FD_SET(client, &readable);
        FD_SET(upstream, &readable);
        bool pending = s && tunnel_pending(s);
        struct timeval tv = {.tv_sec = pending ? 0 : 1};
        int n = select(nfds, &readable, NULL, NULL, &tv);
        sel_n++;
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) return;
        if (n == 0 && !pending) {
            int64_t idle = esp_timer_get_time() - last_io;
            if (proxy_relay_expired(idle)) return;
            // Claim one waiting client before releasing this relay. Never
            // evict all idle relays for a single queued request.
            if (proxy_relay_can_yield(idle, answered) &&
                xQueueReceive(clients, &next_client, 0) == pdTRUE) {
                ESP_LOGI("proxy", "idle relay yielded to queued client");
                return;
            }
            continue;
        }
        last_io = esp_timer_get_time();
        if (input && FD_ISSET(client, &readable)) {
            ssize_t k = recv(client, buf, BUFFER, 0);
            if (k < 0) return;
            if (k == 0) {
                input = false;
                shutdown(upstream, SHUT_WR);
            } else {
                client_rd += (size_t)k;
                if (proxy_upload_crossed(&uploaded, (size_t)k, via_wifi))
                    (void)tcpip_callback_wait(expand_upload, &upstream);
                if (s ? tunnel_write(s, buf, k) != k : proxy_send(upstream, buf, k)) return;
                up_wr += (size_t)k;
                answered = false;
                if (s) record_bytes((size_t)k, 0);
            }
        }
        if (pending || FD_ISSET(upstream, &readable)) {
            ssize_t k = s ? tunnel_read(s, buf, BUFFER) : recv(upstream, buf, BUFFER, 0);
            if (s && k == TUNNEL_CONTROL) continue;
            if (node && proxy_result_known(uploaded, (int)k)) {
                record_result(node, via_wifi, k > 0 ? PROXY_OK : PROXY_FAILED);
                node = NULL;
            }
            if (k <= 0 || proxy_send(client, buf, k)) {
                if (k != 0) ESP_LOGD("proxy", "relay end bytes=%u read=%d errno=%d",
                                     (unsigned)down, (int)k, errno);
                return;
            }
            down += k;
            answered = true;
            if (s) record_bytes(0, (size_t)k);
        }
        if (client_rd > 0 && esp_timer_get_time() - last_up_log >= 2000000) {
            last_up_log = esp_timer_get_time();
            size_t cw = 0, usb_snd = 0;
            int cr = 0;
            uint16_t sq = 0, umss = 0;
            struct lwip_sock *csock = lwip_socket_dbg_get_socket(client);
            if (csock && csock->conn) {
                struct tcp_pcb *cp = csock->conn->pcb.tcp;
                if (cp) { cw = cp->rcv_wnd; cr = cp->refused_data != NULL ? 1 : 0; }
            }
            struct lwip_sock *usock = lwip_socket_dbg_get_socket(upstream);
            if (usock && usock->conn) {
                struct tcp_pcb *up = usock->conn->pcb.tcp;
                if (up) { usb_snd = up->snd_buf; sq = up->snd_queuelen; umss = up->mss; }
            }
            ESP_LOGI("proxy_up", "tick up=%u rd=%u wr=%u sel=%u cw=%u cr=%d us=%u sq=%u mss=%u err=%d",
                     (unsigned)uploaded, (unsigned)client_rd, (unsigned)up_wr, sel_n,
                     (unsigned)cw, cr, (unsigned)usb_snd, sq, umss, errno);
        }
    }
}

static void bridge(int client, int upstream, tunnel_t *s, uint8_t *buf, const node_t *node,
                   bool via_wifi, size_t replayed)
{
    stream_relay_attach(client, upstream, via_wifi);
    bridge_loop(client, upstream, s, buf, node, via_wifi, replayed);
    stream_relay_detach();
}

static bool resolve_target_ip(const char *host, bool via_wifi, geoip_ip_t *out)
{
    if (!host || !out) return false;
    if (dns_parse_literal_ip(host, out)) return true;

    // Keep answers (including negative entries) separate across uplinks.
    bool preferred = stream_prefer_wifi(via_wifi);
    bool cached_ok = false;
    if (dns_cache && dns_lock) {
        int64_t now = esp_timer_get_time();
        xSemaphoreTake(dns_lock, portMAX_DELAY);
        bool hit = dns_cache_get(&dns_cache[preferred], host, now, out, &cached_ok);
        xSemaphoreGive(dns_lock);
        if (hit) return cached_ok;
    }

    uint8_t ip4[4];
    stream_relay_begin(via_wifi, false);
    bool ok = stream_resolve_v4(host, ip4, 2000);
    bool actual = stream_relay_end();
    if (ok) {
        out->len = 4;
        memcpy(out->bytes, ip4, 4);
        memset(out->bytes + 4, 0, 12);
    }
    if (dns_cache && dns_lock) {
        int64_t now = esp_timer_get_time();
        xSemaphoreTake(dns_lock, portMAX_DELAY);
        dns_cache_put(&dns_cache[actual], host, now, ok ? out : NULL,
                      ok ? DNS_CACHE_TTL_US : DNS_CACHE_NEG_TTL_US);
        xSemaphoreGive(dns_lock);
    }
    return ok;
}

static const char *proto_label(const proxy_target_t *t)
{
    if (t->socks) return "SOCKS5";
    return t->http_plain ? "HTTP" : "CONNECT";
}

static void serve(int fd, uint8_t *buf)
{
    // Speculative browser connections should not consume the full handshake
    // timeout while other clients are waiting.
    struct timeval first = {.tv_sec = 2};
    fd_set readable;
    FD_ZERO(&readable);
    FD_SET(fd, &readable);
    if (select(fd + 1, &readable, NULL, NULL, &first) <= 0) return;
    struct timeval timeout = {.tv_sec = 10};
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof timeout);
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);

    proxy_target_t target;
    if (proxy_handshake(fd, &target)) return;
    char self_ip[INET_ADDRSTRLEN] = "";
    struct sockaddr_in local_addr = {0};
    socklen_t local_len = sizeof local_addr;
    if (!getsockname(fd, (struct sockaddr *)&local_addr, &local_len) &&
        local_addr.sin_family == AF_INET)
        inet_ntop(AF_INET, &local_addr.sin_addr, self_ip, sizeof self_ip);
    proxy_local_action_t local_act = proxy_local_portal_action(target.host, target.port, self_ip);
    if (local_act == PROXY_LOCAL_PORTAL && config.serve_local_portal) {
        bool ready = target.http_plain ? true : (proxy_reply(fd, target.socks, true) == 0);
        if (ready) {
            ESP_LOGI("proxy", "%s LOCAL port=%u via=LOCAL_PORTAL", proto_label(&target), target.port);
            config.serve_local_portal(fd, target.http_plain ? target.replay : NULL,
                                      target.http_plain ? target.replay_len : 0);
        }
        return;
    }
    if (local_act != PROXY_LOCAL_NONE) {
        ESP_LOGW("proxy", "%s LOCAL port=%u rejected via=LOCAL_PORTAL", proto_label(&target), target.port);
        proxy_reply(fd, target.socks, false);
        return;
    }
    esp_netif_ip_info_t lan = {0};
    if (target.address[0] == 1) {
        esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
        if (sta && esp_netif_is_netif_up(sta)) esp_netif_get_ip_info(sta, &lan);
    }
    proxy_lan_t local = proxy_lan_path(target.host, lan.ip.addr, lan.netmask.addr);
    bool need_geoip = false;
    routing_action_t action = ROUTE_DIRECT;
    bool have_ip_dbg = false;
    geoip_ip_t ip_dbg = {{0}};
    char ip_dbg_s[16] = "-";
    if (config.rules_lock) xSemaphoreTake(config.rules_lock, portMAX_DELAY);
    if (local != PROXY_LAN_NONE) {
        action = ROUTE_DIRECT;
    } else if (config.gproxy && *config.gproxy) {
        action = ROUTE_PROXY;
    } else if (!routing_has_geoip(config.rules)) {
        action = routing_eval(config.rules, target.host, target.port, NULL, NULL);
    } else {
        need_geoip = true;
    }
    if (config.rules_lock) xSemaphoreGive(config.rules_lock);
    if (need_geoip) {
        node_t unused;
        bool via_wifi = false;
        config.current_node(&unused, &via_wifi);
        geoip_ip_t ip = {0};
        bool have_ip = resolve_target_ip(target.host, via_wifi, &ip);
        have_ip_dbg = have_ip;
        ip_dbg = ip;
        if (have_ip) inet_ntop(AF_INET, ip.bytes, ip_dbg_s, sizeof ip_dbg_s);
        if (config.rules_lock) xSemaphoreTake(config.rules_lock, portMAX_DELAY);
        if (config.gproxy && *config.gproxy) {
            action = ROUTE_PROXY;
        } else {
            action = routing_eval(config.rules, target.host, target.port,
                                  config.geoip, have_ip ? &ip : NULL);
        }
        if (config.rules_lock) xSemaphoreGive(config.rules_lock);
    }
    ESP_LOGI("route", "decide host=%s socks=%d have=%d ip=%s action=%s",
             target.host, (int)target.socks, (int)have_ip_dbg, ip_dbg_s,
             routing_action_name(action));
    if (action == ROUTE_DIRECT) {
        node_t unused;
        bool wifi_egress = false;
        config.current_node(&unused, &wifi_egress);
        stream_relay_begin(wifi_egress || local == PROXY_LAN_STA, local == PROXY_LAN_USB);
        int upstream = stream_dial(target.host, target.port);
        bool direct_wifi = stream_relay_end();
        if (upstream < 0) {
            ESP_LOGW("proxy", "%s DIRECT dial failed port=%u via=%s", proto_label(&target),
                     target.port, direct_wifi ? "WIFI_STA" : "USB_NCM");
            proxy_reply(fd, target.socks, false);
            return;
        }
        bool ready = target.http_plain
            ? proxy_send(upstream, target.replay, target.replay_len) == 0
            : proxy_reply(fd, target.socks, true) == 0;
        if (!ready && target.http_plain)
            proxy_reply(fd, false, false);
        if (ready) {
            ESP_LOGI("proxy", "%s DIRECT port=%u via=%s", proto_label(&target), target.port,
                     direct_wifi ? "WIFI_STA" : "USB_NCM");
            bridge(fd, upstream, NULL, buf, NULL, direct_wifi, target.http_plain ? target.replay_len : 0);
        }
        close(upstream);
        return;
    }
    node_t node;
    bool via_wifi;
    if (!config.current_node(&node, &via_wifi)) {
        proxy_reply(fd, target.socks, false);
        return;
    }
    // Scope the override to this worker's synchronous dial, including SS.
    stream_relay_begin(via_wifi, false);
    tunnel_t *s = tunnel_open(&node, target.address, target.length);
    via_wifi = stream_relay_end();
    if (!s) {
        record_result(&node, via_wifi, PROXY_FAILED);
        proxy_reply(fd, target.socks, false);
        return;
    }
    bool ready;
    if (target.http_plain) {
        ready = tunnel_write(s, target.replay, target.replay_len) == (ssize_t)target.replay_len;
        if (ready) record_bytes(target.replay_len, 0);
        else {
            record_result(&node, via_wifi, PROXY_FAILED);
            proxy_reply(fd, false, false);
        }
    } else {
        ready = proxy_reply(fd, target.socks, true) == 0;
    }
    if (ready) {
        struct sockaddr_in src = {0};
        socklen_t len = sizeof src;
        char ip[INET_ADDRSTRLEN] = "?";
        if (!getsockname(tunnel_fd(s), (struct sockaddr *)&src, &len))
            inet_ntop(AF_INET, &src.sin_addr, ip, sizeof ip);
        ESP_LOGI("proxy", "%s PROXY port=%u via=%s src=%s", proto_label(&target),
                 target.port, via_wifi ? "WIFI_STA" : "USB_NCM", ip);
        bridge(fd, tunnel_fd(s), s, buf, &node, via_wifi, target.http_plain ? target.replay_len : 0);
    }
    tunnel_close(s);
}

static void worker(void *arg)
{
    int fd;
    for (;;) {
        if (next_client >= 0) {
            fd = next_client;
            next_client = -1;
        } else if (xQueueReceive(clients, &fd, portMAX_DELAY) != pdTRUE) continue;
        serve(fd, arg);
        close(fd);
    }
}

static void host_monitor(void *arg)
{
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        uint32_t token;
        if (!stream_probe_due(&token)) continue;
        node_t node;
        bool wifi = false;
        bool selected = config.current_node(&node, &wifi);
        if (!wifi) stream_probe_paths(token, selected ? node.host : NULL, selected ? node.port : 0);
    }
}

static void listener(void *arg)
{
    int server = (int)(intptr_t)arg;
    for (;;) {
        int fd = accept(server, NULL, NULL);
        if (fd < 0) {
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        if (!config.accept_client(fd)) {
            close(fd);
            continue;
        }
        // Give a saturated pool one yield interval before dropping the client.
        // The listen backlog absorbs new arrivals while this task waits.
        if (xQueueSend(clients, &fd, pdMS_TO_TICKS(PROXY_RELAY_YIELD_MS)) != pdTRUE) {
            ESP_LOGW("proxy", "client queue full");
            close(fd);
        }
    }
}

esp_err_t proxy_srv_start(const proxy_cfg_t *cfg)
{
    if (!cfg || !cfg->accept_client || !cfg->listen_port || !cfg->current_node) return ESP_ERR_INVALID_ARG;
    if (clients) return ESP_ERR_INVALID_STATE;
    struct sockaddr_in addr = {
        .sin_family = AF_INET, .sin_port = htons(cfg->listen_port), .sin_addr.s_addr = htonl(INADDR_ANY),
    };
    int server = socket(AF_INET, SOCK_STREAM, 0);
    if (server < 0) return ESP_FAIL;
    TaskHandle_t tasks[WORKERS] = {0}, monitor = NULL;
    void *buffers[WORKERS] = {0};
    if (bind(server, (struct sockaddr *)&addr, sizeof addr) || listen(server, WORKERS)) {
        close(server);
        return ESP_FAIL;
    }
    config = *cfg;
    dns_lock = xSemaphoreCreateMutex();
    dns_cache = heap_caps_calloc(2, sizeof *dns_cache, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!dns_lock || !dns_cache) goto fail;
    dns_cache_init(&dns_cache[0]);
    dns_cache_init(&dns_cache[1]);
    clients = xQueueCreate(QUEUE_DEPTH, sizeof(int));
    if (!clients) goto fail;
    int count = 0;
    for (; count < WORKERS; count++) {
        void *buf = heap_caps_malloc(BUFFER, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!buf) break;
        if (xTaskCreatePinnedToCoreWithCaps(worker, "relay", 32768, buf, 4, &tasks[count], 1,
                                            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
            free(buf);
            break;
        }
        buffers[count] = buf;
    }
    if (!count) goto fail;
    portENTER_CRITICAL(&stats_lock);
    total_up = 0;
    total_down = 0;
    sampled_up_mbps = 0.0;
    sampled_down_mbps = 0.0;
    portEXIT_CRITICAL(&stats_lock);
    proxy_rate_reset(&rate_meter);
    proxy_rate_sample(&rate_meter, 0, 0, esp_timer_get_time());
    const esp_timer_create_args_t timer_args = {
        .callback = sample_rates,
        .name = "proxy_rate",
    };
    if (esp_timer_create(&timer_args, &rate_timer) != ESP_OK ||
        esp_timer_start_periodic(rate_timer, 1000000) != ESP_OK)
        goto fail;
    if (xTaskCreatePinnedToCore(host_monitor, "host-probe", 6144, NULL, 2, &monitor, 1) != pdPASS)
        goto fail;
    if (xTaskCreatePinnedToCore(listener, "proxy", 4096, (void *)(intptr_t)server,
                                4, NULL, 1) != pdPASS) goto fail;
    ESP_LOGI("proxy", "listening USB + STA LAN :%u workers=%d", cfg->listen_port, count);
    return ESP_OK;
fail:
    if (monitor) vTaskDelete(monitor);
    if (rate_timer) {
        esp_timer_stop(rate_timer);
        esp_timer_delete(rate_timer);
        rate_timer = NULL;
    }
    for (int i = 0; i < WORKERS && buffers[i]; ++i) {
        vTaskDeleteWithCaps(tasks[i]);
        free(buffers[i]);
    }
    if (clients) vQueueDelete(clients);
    clients = NULL;
    free(dns_cache);
    dns_cache = NULL;
    if (dns_lock) vSemaphoreDelete(dns_lock);
    dns_lock = NULL;
    close(server);
    return ESP_ERR_NO_MEM;
}
