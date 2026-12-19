#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef enum { USB_ONLY, HOST_FIRST, STA_ONLY } egress_path_t;

typedef struct {
    int64_t probe_at;   // monotonic us, zero when host is preferred
    bool confirming;
    uint32_t generation;
} egress_state_t;

static inline egress_path_t egress_path(egress_state_t s, bool wifi, bool usb_local, bool sta_up)
{
    if (usb_local) return USB_ONLY;
    if (wifi) return STA_ONLY;
    if (!sta_up) return USB_ONLY;
    return s.probe_at ? STA_ONLY : HOST_FIRST;
}

static inline bool egress_due(egress_state_t s, int64_t now)
{
    return s.probe_at && now >= s.probe_at;
}

static inline egress_state_t egress_reset(egress_state_t s)
{
    return (egress_state_t){.generation = s.generation + 1};
}

// Only latch after the same dial succeeds on STA. Late workers cannot extend
// the timer or re-arm a fallback after recovery or a manual mode change.
static inline egress_state_t egress_fallback(egress_state_t s, uint32_t generation,
                                           bool connected, int64_t now)
{
    if (connected && !s.probe_at && s.generation == generation) {
        s.probe_at = now + 60000000;
        s.generation++;
    }
    return s;
}

static inline egress_state_t egress_probed(egress_state_t s, uint32_t generation,
                                         bool success, int64_t now)
{
    if (s.generation != generation || !egress_due(s, now)) return s;
    if (success && s.confirming) return egress_reset(s);
    s.confirming = success;
    s.probe_at = now + (success ? 2000000 : 60000000);
    return s;
}

// Additive helpers for literal-IP host uplink probe (primary + backup within total budget).
static inline int egress_probe_primary_ms(int total_ms)
{
    return total_ms > 1 ? total_ms / 2 : (total_ms > 0 ? total_ms : 0);
}

static inline int egress_probe_remaining_ms(int64_t start_us, int64_t now_us, int total_ms)
{
    if (total_ms <= 0) return 0;
    int64_t elapsed_ms = now_us > start_us ? (now_us - start_us) / 1000 : 0;
    int64_t left = (int64_t)total_ms - elapsed_ms;
    return left > 0 ? (int)left : 0;
}
