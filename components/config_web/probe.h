#pragma once
#include "subparse.h"
enum { PROBE_FAILED = -2, PROBE_TIMEOUT = -1, PROBE_UNKNOWN = 0, PROBE_LIMIT = 3000 };
int probe_node(const node_t *node, int64_t (*now_us)(void));

typedef struct { uint32_t id; int32_t ms; } latency_t;
int cached_latency(uint32_t id, const latency_t *old, size_t count);
