#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef enum { USB_ONLY, HOST_FIRST, STA_ONLY } egress_path_t;

#define EGRESS_PERIOD_US 60000000LL
#define EGRESS_CONFIRM_US 2000000LL
#define EGRESS_TOLERANCE_MS 50

typedef struct {
    int64_t probe_at;   // monotonic us, zero when host is preferred
    bool confirming;
    uint32_t generation;
    uint32_t switches;   // distinct from generation: mode changes can keep the same route
    int64_t sample_at;
    bool sta_by_rtt;
    int host_ms, sta_ms;
    const char *reason;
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
    return (egress_state_t){.generation = s.generation + 1, .switches = s.switches,
                            .host_ms = -1, .sta_ms = -1};
}

// Called only on a committed change of the configured mode.
static inline egress_state_t egress_mode_changed(egress_state_t s, bool wifi)
{
    bool was_sta = !wifi || s.probe_at;
    s = egress_reset(s);
    if (was_sta != wifi) s.switches++;
    return s;
}

static inline bool egress_interrupt(uint32_t started, uint32_t current, bool usb_local)
{
    return !usb_local && started != current;
}

// Only latch after the same dial succeeds on STA. Late workers cannot extend
// the timer or re-arm a fallback after recovery or a manual mode change.
static inline egress_state_t egress_fallback(egress_state_t s, uint32_t generation,
                                           bool connected, int64_t now)
{
    if (connected && !s.probe_at && s.generation == generation) {
        s.probe_at = now + EGRESS_PERIOD_US;
        s.reason = "dial_fallback";
        s.switches++;
        s.generation++;
    }
    return s;
}

static inline egress_state_t egress_probed(egress_state_t s, uint32_t generation,
                                         bool success, int64_t now)
{
    if (s.generation != generation || !egress_due(s, now)) return s;
    if (success && s.confirming) {
        s.switches++;
        return egress_reset(s);
    }
    s.confirming = success;
    s.probe_at = now + (success ? EGRESS_CONFIRM_US : EGRESS_PERIOD_US);
    return s;
}

static inline bool egress_sample_due(egress_state_t s, int64_t now)
{
    return s.probe_at ? egress_due(s, now) : now >= s.sample_at;
}

// A failed literal probe alone never latches STA. A real dial failure still
// needs a successful STA retry. Only compare samples from this round.
static inline egress_state_t egress_sample(egress_state_t s, uint32_t generation,
                                          int host_ms, int sta_ms, bool node_ok, int64_t now)
{
    if (s.generation != generation || !egress_sample_due(s, now)) return s;
    bool both = host_ms >= 0 && sta_ms >= 0;
    bool sta_wins = both && host_ms - sta_ms >= EGRESS_TOLERANCE_MS;
    bool host_wins = both && sta_ms - host_ms >= EGRESS_TOLERANCE_MS;
    if (!s.probe_at) {
        if (sta_wins) {
            s = egress_fallback(s, generation, true, now);
            s.sta_by_rtt = true;
            s.reason = "sta_faster";
        } else {
            s.reason = !both ? "host_first" : host_wins ? "host_faster" : "tolerance";
        }
    } else {
        // A failover latch returns to the host default on a tie. A speed
        // selection holds the winner until the other path beats tolerance.
        bool recover = node_ok && (s.sta_by_rtt ? host_wins || (host_ms >= 0 && sta_ms < 0)
                                              : !sta_wins);
        s = egress_probed(s, generation, recover, now);
        if (!s.probe_at) s.reason = host_wins ? "host_faster" : "host_recovered";
        else if (s.confirming) s.reason = "host_confirming";
        else if (!node_ok) s.reason = "node_unreachable";
        else if (sta_wins) s.reason = "sta_faster";
        else s.reason = both ? "tolerance" : "sta_hold";
    }
    s.host_ms = host_ms;
    s.sta_ms = sta_ms;
    s.sample_at = now + EGRESS_PERIOD_US;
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
