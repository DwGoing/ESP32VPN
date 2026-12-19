#include "stream_io.h"
#include <errno.h>
#include <netdb.h>
#include <netinet/tcp.h>
#include <stdio.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#ifdef ESP_PLATFORM
#include "usb_gadget.h"
#include "sta_dns.h"
#include "egress.h"
#include "esp_log.h"
#include "esp_random.h"
#include <arpa/inet.h>
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "lwip/dns.h"
#include "lwip/tcpip.h"
#include <fcntl.h>
#include <stdatomic.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static uint32_t sta_lookup(esp_netif_t *sta, const char *host);

static _Thread_local int64_t deadline;
static _Thread_local egress_path_t path;
static _Thread_local uint32_t generation;

// One entry per worker. The list lock serializes shutdown with detach so
// neither descriptor can be reused until shutdown returns. Only owners close.
typedef struct relay {
    struct relay *next;
    uint32_t switches;
    bool usb_local, via_wifi, interrupted;
    int client, upstream;
} relay_t;
static _Thread_local relay_t relay;
static relay_t *relays;
static pthread_mutex_t relay_lock = PTHREAD_MUTEX_INITIALIZER;
static portMUX_TYPE egress_lock = portMUX_INITIALIZER_UNLOCKED;
static egress_state_t egress = {.host_ms = -1, .sta_ms = -1};

static egress_state_t snapshot(void)
{
    portENTER_CRITICAL(&egress_lock);
    egress_state_t s = egress;
    portEXIT_CRITICAL(&egress_lock);
    return s;
}

static bool sta_ready(void)
{
    esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_ip_info_t ip;
    return sta && esp_netif_is_netif_up(sta) &&
           esp_netif_get_ip_info(sta, &ip) == ESP_OK && ip.ip.addr;
}

void stream_relay_begin(bool wifi, bool usb_local)
{
    egress_state_t s = snapshot();
    generation = s.generation;
    relay.switches = s.switches;
    relay.usb_local = usb_local;
    path = egress_path(s, wifi, usb_local, !wifi && !usb_local && sta_ready());
}

bool stream_relay_end(void)
{
    bool wifi = path == STA_ONLY;
    path = USB_ONLY;
    return wifi;
}

bool stream_prefer_wifi(bool wifi)
{
    return wifi || (snapshot().probe_at && sta_ready());
}

static void interrupt_if_stale(relay_t *r, uint32_t switches)
{
    if (r->interrupted || !egress_interrupt(r->switches, switches, r->usb_local)) return;
    r->interrupted = true;
    shutdown(r->client, SHUT_RDWR);
    shutdown(r->upstream, SHUT_RDWR);
    ESP_LOGI("proxy", "relay close on switch via=%s fd=%d", r->via_wifi ? "WIFI_STA" : "USB_NCM", r->client);
}

// Never call socket functions under the egress spinlock. Read the latest
// switch count after taking relay_lock, even for a delayed notification.
static void interrupt_relays(void)
{
    pthread_mutex_lock(&relay_lock);
    uint32_t switches = snapshot().switches;
    for (relay_t *r = relays; r; r = r->next) interrupt_if_stale(r, switches);
    pthread_mutex_unlock(&relay_lock);
}

void stream_relay_attach(int client, int upstream, bool via_wifi)
{
    relay.client = client;
    relay.upstream = upstream;
    relay.via_wifi = via_wifi;
    relay.interrupted = false;
    pthread_mutex_lock(&relay_lock);
    relay.next = relays;
    relays = &relay;
    // The route may have changed during the handshake.
    interrupt_if_stale(&relay, snapshot().switches);
    pthread_mutex_unlock(&relay_lock);
}

void stream_relay_detach(void)
{
    pthread_mutex_lock(&relay_lock);
    relay_t **link = &relays;
    while (*link && *link != &relay) link = &(*link)->next;
    if (*link) *link = relay.next;
    pthread_mutex_unlock(&relay_lock);
}

stream_egress_status_t stream_egress_status(bool wifi)
{
    egress_state_t s = snapshot();
    bool down = !wifi && s.probe_at && !sta_ready();
    return (stream_egress_status_t){
        .host_ms = s.host_ms, .sta_ms = s.sta_ms,
        .via_wifi = wifi || (s.probe_at && !down),
        .reason = wifi ? "wifi_only" : down ? "sta_down" : s.reason ? s.reason : "host_first",
    };
}

void stream_egress_reset(bool wifi)
{
    portENTER_CRITICAL(&egress_lock);
    uint32_t before = egress.switches;
    egress = egress_mode_changed(egress, wifi);
    bool switched = before != egress.switches;
    portEXIT_CRITICAL(&egress_lock);
    if (switched) interrupt_relays();
}

void stream_deadline(int64_t us) { deadline = us; }

// DNS may complete after the budget expires. The TCP/IP callback owns a reference
// until it finishes and never touches the caller's stack or the next request.
typedef struct {
    atomic_int refs;
    SemaphoreHandle_t done;
    char host[256];
    uint32_t ip;
} lookup_t;

static void release_lookup(lookup_t *job)
{
    if (atomic_fetch_sub(&job->refs, 1) == 1) {
        vSemaphoreDelete(job->done);
        free(job);
    }
}

static void resolved(const char *name, const ip_addr_t *ip, void *arg)
{
    lookup_t *job = arg;
    if (ip && IP_IS_V4(ip)) job->ip = ip4_addr_get_u32(ip_2_ip4(ip));
    xSemaphoreGive(job->done);
    release_lookup(job);
}

static void resolve(void *arg)
{
    lookup_t *job = arg;
    ip_addr_t ip;
    err_t result = dns_gethostbyname_addrtype(job->host, &ip, resolved, job, LWIP_DNS_ADDRTYPE_IPV4);
    if (result != ERR_INPROGRESS) resolved(NULL, result == ERR_OK ? &ip : NULL, job);
}

static uint32_t lookup_until(const char *host, int64_t until_us)
{
    lookup_t *job = calloc(1, sizeof *job);
    if (!job) return 0;
    job->done = xSemaphoreCreateBinary();
    if (!job->done) { free(job); return 0; }
    strlcpy(job->host, host, sizeof job->host);
    atomic_init(&job->refs, 2);
    uint32_t ip = 0;
    if (tcpip_try_callback(resolve, job) == ERR_OK) {
        int64_t left = until_us - esp_timer_get_time();
        if (left > 0 && xSemaphoreTake(job->done, pdMS_TO_TICKS(left/1000)) == pdTRUE)
            ip = job->ip;
        else errno = ETIMEDOUT;
    } else release_lookup(job);
    release_lookup(job);
    return ip;
}

static uint32_t lookup(const char *host)
{
    return lookup_until(host, deadline);
}

bool stream_resolve_v4(const char *host, uint8_t out_ip[4], int timeout_ms)
{
    if (!host || !*host || !out_ip || timeout_ms <= 0) return false;
    struct in_addr numeric;
    if (inet_pton(AF_INET, host, &numeric) == 1) {
        memcpy(out_ip, &numeric.s_addr, 4);
        return true;
    }
    uint32_t ip = 0;
    if (path != STA_ONLY)
        ip = lookup_until(host, esp_timer_get_time() + (int64_t)timeout_ms * 1000);
    if (!ip && path != USB_ONLY) {
        path = STA_ONLY;
        esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
        ip = sta ? sta_lookup(sta, host) : 0;
    }
    if (!ip) return false;
    memcpy(out_ip, &ip, 4);
    return true;
}

static int wait_ready(int fd, int writing)
{
    if (!deadline) return 0;
    int64_t left = deadline - esp_timer_get_time();
    if (left <= 0) { errno = ETIMEDOUT; return -1; }
    struct timeval tv = {.tv_sec = left/1000000, .tv_usec = left%1000000};
    fd_set set;
    FD_ZERO(&set);
    FD_SET(fd, &set);
    int rc = select(fd+1, writing ? NULL : &set, writing ? &set : NULL, NULL, &tv);
    if (!rc) errno = ETIMEDOUT;
    return rc > 0 ? 0 : -1;
}

static int uplink_socket(esp_netif_t *sta, int type)
{
    struct ifreq iface = {0};
    bool ready = sta ? esp_netif_is_netif_up(sta) &&
                       esp_netif_get_netif_impl_name(sta, iface.ifr_name) == ESP_OK
                     : usb_gadget_uplink(&iface);
    if (!ready) { errno = ENETDOWN; return -1; }
    int fd = socket(AF_INET, type, 0);
    if (fd >= 0 && setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, &iface, sizeof iface)) {
        close(fd);
        return -1;
    }
    return fd;
}

static uint32_t sta_lookup(esp_netif_t *sta, const char *host)
{
    struct in_addr numeric;
    if (inet_pton(AF_INET, host, &numeric) == 1) return numeric.s_addr;
    uint8_t query[STA_DNS_QUERY], reply[512];
    for (int i = ESP_NETIF_DNS_MAIN; i <= ESP_NETIF_DNS_BACKUP; i++) {
        esp_netif_dns_info_t dns = {0};
        if (esp_netif_get_dns_info(sta, i, &dns) != ESP_OK ||
            dns.ip.type != ESP_IPADDR_TYPE_V4 || !dns.ip.u_addr.ip4.addr) continue;
        struct sockaddr_in server = {.sin_family = AF_INET, .sin_port = htons(53),
                                     .sin_addr.s_addr = dns.ip.u_addr.ip4.addr};
        size_t len = sta_dns_query(query, esp_random(), host);
        if (!len) return 0;
        int fd = uplink_socket(sta, SOCK_DGRAM);
        if (fd < 0) return 0;
        // A lost first UDP packet should not abort the relay. Re-send once
        // on timeout within the same two-second budget for this resolver.
        struct timeval timeout = {.tv_sec = 1};
        ssize_t n = -1;
        if (!setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout) &&
            !connect(fd, (struct sockaddr *)&server, sizeof server)) {
            for (int attempt = 0; attempt < 2; ++attempt) {
                if (send(fd, query, len, 0) != (ssize_t)len) break;
                n = recv(fd, reply, sizeof reply, 0);
                if (n >= 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) break;
                if (!attempt) ESP_LOGD("egress", "retry STA DNS");
            }
        }
        close(fd);
        uint32_t ip = n > 0 ? sta_dns_answer(query, len, reply, n) : 0;
        if (ip) return ip;
    }
    return 0;
}

bool stream_sta_sync_time(void)
{
    if (time(NULL) >= 1700000000) return true;
    esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (!sta || !esp_netif_is_netif_up(sta)) return false;
    static const char *const servers[] = {
        "pool.ntp.org",
        "ntp.aliyun.com",
        "time.cloudflare.com",
    };
    for (size_t i = 0; i < sizeof servers / sizeof servers[0]; i++) {
        uint32_t ip = sta_lookup(sta, servers[i]);
        if (!ip) continue;
        int fd = uplink_socket(sta, SOCK_DGRAM);
        if (fd < 0) return false;
        struct timeval timeout = {.tv_sec = 2};
        struct sockaddr_in server = {
            .sin_family = AF_INET,
            .sin_port = htons(123),
            .sin_addr.s_addr = ip,
        };
        uint8_t req[48] = {0x23};
        uint8_t rep[48];
        ssize_t n = -1;
        if (!setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout) &&
            !connect(fd, (struct sockaddr *)&server, sizeof server) &&
            send(fd, req, sizeof req, 0) == (ssize_t)sizeof req)
            n = recv(fd, rep, sizeof rep, 0);
        close(fd);
        uint32_t unix_sec = 0;
        if (n >= 48 && sta_ntp_parse(rep, (size_t)n, &unix_sec)) {
            struct timeval tv = {.tv_sec = (time_t)unix_sec, .tv_usec = 0};
            settimeofday(&tv, NULL);
            ESP_LOGI("sntp", "STA synced epoch=%lu via=%s", (unsigned long)unix_sec, servers[i]);
            return true;
        }
    }
    return false;
}

static int timed_dial_v4(esp_netif_t *sta, uint32_t ip_net, uint16_t port)
{
    if (!ip_net || !port) return -1;
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(port), .sin_addr.s_addr = ip_net};
    int fd = uplink_socket(sta, SOCK_STREAM);
    if (fd < 0) return -1;
    int err = 0;
    socklen_t size = sizeof err;
    if (fcntl(fd, F_SETFL, O_NONBLOCK) < 0 ||
        (connect(fd, (struct sockaddr *)&a, sizeof a) &&
         (errno != EINPROGRESS || wait_ready(fd, 1) ||
          getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &size) || err))) {
        close(fd);
        return -1;
    }
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
    return fd;
}

static int timed_dial(const char *host, uint16_t port)
{
    return timed_dial_v4(NULL, lookup(host), port);
}

static int try_host(const char *host, uint16_t port)
{
    deadline = esp_timer_get_time() + 2500000;
    int fd = timed_dial(host, port);
    deadline = 0;
    return fd;
}

static int probe_ip(esp_netif_t *sta, const char *ip, uint16_t port, int timeout_ms)
{
    if (!ip || !port || timeout_ms <= 0) return -1;
    struct in_addr addr;
    if (inet_pton(AF_INET, ip, &addr) != 1) return -1;
    int64_t prev = deadline, start = esp_timer_get_time();
    deadline = start + (int64_t)timeout_ms * 1000;
    int fd = timed_dial_v4(sta, addr.s_addr, port);
    int elapsed = (int)((esp_timer_get_time() - start) / 1000);
    deadline = prev;
    if (fd < 0) return -1;
    close(fd);
    return elapsed;
}

bool stream_probe_host_ip(const char *ip, uint16_t port, int timeout_ms)
{
    return probe_ip(NULL, ip, port, timeout_ms) >= 0;
}

bool stream_probe_due(uint32_t *token)
{
    egress_state_t s = snapshot();
    *token = s.generation;
    return egress_sample_due(s, esp_timer_get_time());
}

// Dedicated monitor only. Compare the same TCP endpoint without DNS. Retain
// the selected-node reachability test as a separate recovery prerequisite.
void stream_probe_paths(uint32_t token, const char *host, uint16_t port)
{
    egress_state_t s = snapshot();
    if (s.generation != token || !egress_sample_due(s, esp_timer_get_time())) return;
    // Don't spend the first minute with a missing STA sample during DHCP.
    if (!s.probe_at && !s.sample_at && !sta_ready()) return;
    int budget = egress_probe_primary_ms(HOST_PROBE_TIMEOUT_MS);
    int host_ms = probe_ip(NULL, HOST_PROBE_PRIMARY_IP, HOST_PROBE_PORT, budget);
    esp_netif_t *sta = sta_ready() ? esp_netif_get_handle_from_ifkey("WIFI_STA_DEF") : NULL;
    int sta_ms = sta ? probe_ip(sta, HOST_PROBE_PRIMARY_IP, HOST_PROBE_PORT, budget) : -1;
    bool node_ok = host_ms >= 0;
    if (s.probe_at && host && port) {
        int fd = try_host(host, port);
        node_ok = fd >= 0;
        if (node_ok) close(fd);
    }
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&egress_lock);
    bool current = egress.generation == token;
    egress = egress_sample(egress, token, host_ms, sta_ms, node_ok, now);
    egress_state_t next = egress;
    portEXIT_CRITICAL(&egress_lock);
    if (!current) return;
    ESP_LOGI("egress", "host_ms=%d sta_ms=%d reason=%s", host_ms, sta_ms, next.reason);
    if (next.confirming) ESP_LOGI("egress", "host probe OK, confirming");
    if (next.switches != s.switches) {
        interrupt_relays();
        if (next.probe_at) ESP_LOGI("egress", "RTT switch via=WIFI_STA");
        else ESP_LOGI("egress", "host recovered via=USB_NCM");
    }
}

bool stream_probe_host_uplink(int timeout_ms, int *rtt_ms)
{
    if (rtt_ms) *rtt_ms = 0;
    if (timeout_ms <= 0) return false;
    struct ifreq iface = {0};
    if (!usb_gadget_uplink(&iface)) return false;
    int64_t start = esp_timer_get_time();
    int primary_ms = egress_probe_primary_ms(timeout_ms);
    bool ok = stream_probe_host_ip(HOST_PROBE_PRIMARY_IP, HOST_PROBE_PORT, primary_ms);
    if (!ok && usb_gadget_link()) {
        int rem_ms = egress_probe_remaining_ms(start, esp_timer_get_time(), timeout_ms);
        if (rem_ms > 0)
            ok = stream_probe_host_ip(HOST_PROBE_BACKUP_IP, HOST_PROBE_PORT, rem_ms);
    }
    int64_t elapsed_ms = (esp_timer_get_time() - start) / 1000;
    if (rtt_ms) *rtt_ms = elapsed_ms > 0 ? (int)elapsed_ms : 0;
    return ok;
}
#else
void stream_deadline(int64_t us) { (void)us; }
static int wait_ready(int fd, int writing) { (void)fd; (void)writing; return 0; }
#endif

ssize_t stream_recv(int fd, void *data, size_t size)
{
    return wait_ready(fd, 0) ? -1 : recv(fd, data, size, 0);
}
ssize_t stream_send(int fd, const void *data, size_t size)
{
    return wait_ready(fd, 1) ? -1 : send(fd, data, size, 0);
}

static void relay_options(int fd)
{
    struct timeval t = {.tv_sec = 12};
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &t, sizeof t);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &t, sizeof t);
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
}

static int connect_stream(int fd, const struct sockaddr *addr, socklen_t len)
{
    if (fd < 0) return -1;
    relay_options(fd);
    if (!connect(fd, addr, len)) return fd;
    close(fd);
    return -1;
}

int stream_dial(const char *host, uint16_t port)
{
#ifdef ESP_PLATFORM
    if (deadline) return timed_dial(host, port);
    bool retry = path == HOST_FIRST;
    if (retry) {
        int fd = try_host(host, port);
        if (fd >= 0) {
            // timed_dial leaves independent probes nonblocking. Relays need
            // blocking sockets with the usual timeouts before any handshake.
            if (fcntl(fd, F_SETFL, 0) < 0) { close(fd); return -1; }
            relay_options(fd);
            return fd;
        }
        path = STA_ONLY;
    }
    if (path == STA_ONLY) {
        esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
        if (!sta) { errno = ENETDOWN; return -1; }
        struct sockaddr_in addr = {.sin_family = AF_INET, .sin_port = htons(port),
                                   .sin_addr.s_addr = sta_lookup(sta, host)};
        if (!addr.sin_addr.s_addr) {
            if (retry) ESP_LOGW("egress", "fallback STA DNS failed");
            return -1;
        }
        int fd = connect_stream(uplink_socket(sta, SOCK_STREAM), (struct sockaddr *)&addr, sizeof addr);
        if (retry) {
            int64_t now = esp_timer_get_time();
            portENTER_CRITICAL(&egress_lock);
            bool current = egress.generation == generation;
            egress = egress_fallback(egress, generation, fd >= 0, now);
            // The successful retry belongs to the new route, including
            // concurrent retries that reached STA just after the latch.
            if (fd >= 0 && egress.probe_at) relay.switches = egress.switches;
            portEXIT_CRITICAL(&egress_lock);
            if (fd < 0) ESP_LOGW("egress", "fallback STA connect failed");
            else if (current) {
                ESP_LOGI("egress", "host dial failed, fallback via=WIFI_STA");
                interrupt_relays();
            }
        }
        return fd;
    }
#endif
    char service[6];
    snprintf(service, sizeof service, "%u", port);
    struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = SOCK_STREAM}, *list;
    if (getaddrinfo(host, service, &hints, &list)) return -1;
    int fd = -1;
    for (struct addrinfo *a = list; a; a = a->ai_next) {
#ifdef ESP_PLATFORM
        fd = uplink_socket(NULL, SOCK_STREAM);
#else
        fd = socket(a->ai_family, SOCK_STREAM, 0);
#endif
        if (fd < 0) break;
        fd = connect_stream(fd, a->ai_addr, a->ai_addrlen);
        if (fd >= 0) break;
    }
    freeaddrinfo(list);
    return fd;
}
