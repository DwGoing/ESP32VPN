#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <sys/types.h>

// Absolute monotonic deadline, local to the probing task. Zero restores relay defaults.
void stream_deadline(int64_t deadline_us);
#ifdef ESP_PLATFORM
// Task-local scope for a relay dial or GEOIP lookup. End returns the actual path.
void stream_relay_begin(bool wifi, bool usb_local);
bool stream_relay_end(void);
bool stream_prefer_wifi(bool wifi);
// Attach only established relays. Detach before closing either fd.
void stream_relay_attach(int client, int upstream, bool via_wifi);
void stream_relay_detach(void);
void stream_egress_reset(bool wifi);
typedef struct {
    int host_ms, sta_ms;
    bool via_wifi;
    const char *reason;
} stream_egress_status_t;
stream_egress_status_t stream_egress_status(bool wifi);
#define HOST_PROBE_PRIMARY_IP "223.5.5.5"
#define HOST_PROBE_BACKUP_IP  "1.1.1.1"
#define HOST_PROBE_PORT       53
#define HOST_PROBE_TIMEOUT_MS 3000
bool stream_probe_due(uint32_t *generation);
void stream_probe_paths(uint32_t generation, const char *host, uint16_t port);
bool stream_probe_host_ip(const char *ip, uint16_t port, int timeout_ms);
bool stream_probe_host_uplink(int timeout_ms, int *rtt_ms);
bool stream_resolve_v4(const char *host, uint8_t out_ip[4], int timeout_ms);
bool stream_sta_sync_time(void);
#endif
int stream_dial(const char *host, uint16_t port);
ssize_t stream_recv(int fd, void *data, size_t size);
ssize_t stream_send(int fd, const void *data, size_t size);
