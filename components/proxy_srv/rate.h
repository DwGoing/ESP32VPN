#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    bool initialized;
    int64_t last_us;
    uint64_t last_up;
    uint64_t last_down;
    double up_mbps;
    double down_mbps;
    uint8_t up_idle;
    uint8_t down_idle;
} proxy_rate_t;

void proxy_rate_reset(proxy_rate_t *r);
void proxy_rate_sample(proxy_rate_t *r, uint64_t total_up, uint64_t total_down, int64_t now_us);
double proxy_rate_round2(double mbps);
