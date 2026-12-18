#include "probe.h"
#include "tunnel.h"
#include "stream_io.h"
#include <errno.h>
#include <string.h>

int probe_node(const node_t *node, int64_t (*now_us)(void))
{
    static const uint8_t dest[] = "\x03\x0f" "www.gstatic.com" "\x00\x50";
    static const char get[] = "GET /generate_204 HTTP/1.1\r\nHost: www.gstatic.com\r\nConnection: close\r\n\r\n";
    const int64_t start = now_us();
    // Budget for non-interruptible crypto, TCP close and scheduler latency on S3.
    const int64_t end = start + (PROBE_LIMIT - 150)*1000;
    stream_deadline(end);
    errno = 0;
    tunnel_t *t = tunnel_open(node, dest, sizeof dest-1);
    char line[256] = {0};
    size_t used = 0;
    bool success = false;
    if (t && tunnel_write(t, get, sizeof get-1) == sizeof get-1) {
        while (used < sizeof line-1 && now_us() < end) {
            ssize_t n = tunnel_read(t, line+used, sizeof line-1-used);
            if (n == TUNNEL_CONTROL) continue;
            if (n <= 0) break;
            used += n;
            if (strstr(line, "\r\n")) {
                success = (!strncmp(line, "HTTP/1.1 204 ", 13) || !strncmp(line, "HTTP/1.0 204 ", 13));
                break;
            }
        }
    }
    int64_t elapsed = now_us() - start;
    bool timeout = start + elapsed >= end || (!success && errno == ETIMEDOUT);
    tunnel_close(t);
    stream_deadline(0);
    if (timeout) return PROBE_TIMEOUT;
    if (!success) return PROBE_FAILED;
    return elapsed > 0 ? (int)((elapsed+999)/1000) : 1;
}

int cached_latency(uint32_t id, const latency_t *old, size_t count)
{
    for (size_t i = 0; old && i < count; i++)
        if (old[i].id == id && old[i].ms >= PROBE_FAILED && old[i].ms <= PROBE_LIMIT)
            return old[i].ms;
    return PROBE_UNKNOWN;
}
