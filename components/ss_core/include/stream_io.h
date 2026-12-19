#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <sys/types.h>

// Absolute monotonic deadline, local to the probing task. Zero restores relay defaults.
void stream_deadline(int64_t deadline_us);
#ifdef ESP_PLATFORM
// Task-local. Only relay workers opt in, and only around tunnel_open().
void stream_use_wifi(bool enable);
bool stream_resolve_v4(const char *host, uint8_t out_ip[4], int timeout_ms);
bool stream_sta_sync_time(void);
#endif
int stream_dial(const char *host, uint16_t port);
ssize_t stream_recv(int fd, void *data, size_t size);
ssize_t stream_send(int fd, const void *data, size_t size);
