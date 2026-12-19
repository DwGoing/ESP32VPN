#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    BOOT_EGRESS_RETRY_DELAY_MS = 30000,
    BOOT_EGRESS_MAX_ATTEMPTS = 2,
};

typedef struct {
    bool usb_link;
    bool host_ok;
} boot_egress_probe_t;

typedef enum {
    BOOT_EGRESS_PENDING = 0,
    BOOT_EGRESS_RETRY,
    BOOT_EGRESS_HOST,
    BOOT_EGRESS_WIFI,
} boot_egress_action_t;

typedef struct {
    boot_egress_action_t action;
    bool wifi_egress;      // false=host, true=wifi (valid when action is HOST or WIFI)
    int64_t next_retry_ms; // valid when action is RETRY, else 0
} boot_egress_decision_t;

static inline const char *boot_egress_action_str(boot_egress_action_t a)
{
    switch (a) {
    case BOOT_EGRESS_PENDING: return "pending";
    case BOOT_EGRESS_RETRY:   return "retrying";
    case BOOT_EGRESS_HOST:    return "host";
    case BOOT_EGRESS_WIFI:    return "wifi";
    }
    return "pending";
}

// Pure boot egress decision function.
// Probes are ordered chronologically (0..count-1).
// A probe succeeds only when both usb_link and host_ok are true.
// Attempt 1 OK -> HOST; Attempt 1 fail -> RETRY at now_ms + 30000 ms;
// Attempt 2 OK -> HOST; Attempt 2 fail -> WIFI.
static inline boot_egress_decision_t boot_egress_decide(const boot_egress_probe_t *probes,
                                                        size_t count, int64_t now_ms)
{
    if (!probes || count == 0)
        return (boot_egress_decision_t){.action = BOOT_EGRESS_PENDING};
    size_t limit = count < BOOT_EGRESS_MAX_ATTEMPTS ? count : BOOT_EGRESS_MAX_ATTEMPTS;
    for (size_t i = 0; i < limit; ++i) {
        if (probes[i].usb_link && probes[i].host_ok)
            return (boot_egress_decision_t){.action = BOOT_EGRESS_HOST, .wifi_egress = false};
    }
    if (count < BOOT_EGRESS_MAX_ATTEMPTS)
        return (boot_egress_decision_t){
            .action = BOOT_EGRESS_RETRY,
            .next_retry_ms = now_ms + BOOT_EGRESS_RETRY_DELAY_MS,
        };
    return (boot_egress_decision_t){.action = BOOT_EGRESS_WIFI, .wifi_egress = true};
}
