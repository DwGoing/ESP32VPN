#include "rate.h"
#include <string.h>

static void update_dir(double *ema, uint8_t *idle, uint64_t delta, int64_t dt_us)
{
    if (delta > 0) {
        double inst = ((double)delta * 8.0) / (double)dt_us;
        *idle = 0;
        *ema = (*ema <= 0.0) ? inst : (0.5 * inst + 0.5 * (*ema));
        return;
    }
    uint8_t step = (dt_us >= 2000000) ? 2 : 1;
    *idle = (*idle < 255 - step) ? (uint8_t)(*idle + step) : 255;
    if (*idle >= 2) {
        *ema = 0.0;
    } else {
        *ema *= 0.5;
        if (*ema < 0.005) *ema = 0.0;
    }
}

void proxy_rate_reset(proxy_rate_t *r)
{
    if (!r) return;
    memset(r, 0, sizeof *r);
}

void proxy_rate_sample(proxy_rate_t *r, uint64_t total_up, uint64_t total_down, int64_t now_us)
{
    if (!r) return;
    if (!r->initialized) {
        memset(r, 0, sizeof *r);
        r->initialized = true;
        r->last_us = now_us;
        r->last_up = total_up;
        r->last_down = total_down;
        return;
    }
    if (now_us <= r->last_us) return;
    int64_t dt_us = now_us - r->last_us;
    uint64_t up_delta = total_up >= r->last_up ? total_up - r->last_up : 0;
    uint64_t down_delta = total_down >= r->last_down ? total_down - r->last_down : 0;
    r->last_us = now_us;
    r->last_up = total_up;
    r->last_down = total_down;
    update_dir(&r->up_mbps, &r->up_idle, up_delta, dt_us);
    update_dir(&r->down_mbps, &r->down_idle, down_delta, dt_us);
}

double proxy_rate_round2(double mbps)
{
    if (!(mbps > 0.0)) return 0.0;
    if (mbps > 1e6) mbps = 1e6;
    return (double)(uint64_t)(mbps * 100.0 + 0.5) / 100.0;
}
