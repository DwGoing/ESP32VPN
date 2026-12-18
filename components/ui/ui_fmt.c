#include "ui.h"
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

void ui_format_mbps(double mbps, char *out, size_t size)
{
    if (!out || !size) return;
    if (!(mbps > 0.0) || mbps < 0.05) mbps = 0.0;
    else if (mbps > 999.9) mbps = 999.9;
    snprintf(out, size, "%.1f", mbps);
}

void ui_format_uptime(uint32_t sec, char *out, size_t size)
{
    if (!out || !size) return;
    if (sec < 60) {
        snprintf(out, size, "%us", (unsigned)sec);
    } else if (sec < 3600) {
        snprintf(out, size, "%um", (unsigned)(sec / 60));
    } else if (sec < 86400) {
        snprintf(out, size, "%uh%02um", (unsigned)(sec / 3600), (unsigned)((sec % 3600) / 60));
    } else {
        snprintf(out, size, "%ud%02uh", (unsigned)(sec / 86400), (unsigned)((sec % 86400) / 3600));
    }
}

void ui_format_rtt(int latency_ms, char *out, size_t size)
{
    if (!out || !size) return;
    if (latency_ms > 0) snprintf(out, size, "%d ms", latency_ms);
    else if (latency_ms == -1) snprintf(out, size, "Timeout");
    else if (latency_ms < 0) snprintf(out, size, "Failed");
    else snprintf(out, size, "RTT --");
}

void ui_format_usb_addr(const char *usb_ip, uint16_t port, char *out, size_t size)
{
    if (!out || !size) return;
    if (!usb_ip || !*usb_ip) snprintf(out, size, "--");
    else if (port > 0) snprintf(out, size, "%s:%u", usb_ip, (unsigned)port);
    else snprintf(out, size, "%s", usb_ip);
}

void ui_format_wifi_status(bool ap, bool sta_up, char *out, size_t size)
{
    if (!out || !size) return;
    snprintf(out, size, "AP %s | STA %s", ap ? "ON" : "OFF", sta_up ? "UP" : "OFF");
}

static bool is_emoji_codepoint(uint32_t cp)
{
    if (cp == 0x200D || cp == 0xFE0E || cp == 0xFE0F || cp == 0x20E3) return true;
    if (cp >= 0x1F000 && cp <= 0x1FAFF) return true;
    if (cp >= 0xE0020 && cp <= 0xE007F) return true;
    if (cp >= 0x2600 && cp <= 0x27BF) return true;
    if (cp == 0x231A || cp == 0x231B || cp == 0x2328 || cp == 0x23CF ||
        (cp >= 0x23E9 && cp <= 0x23FA)) return true;
    if (cp >= 0x2B05 && cp <= 0x2B55) return true;
    return false;
}

static size_t decode_utf8(const char *s, uint32_t *cp)
{
    const unsigned char *u = (const unsigned char *)s;
    if (u[0] < 0x80) {
        *cp = u[0];
        return 1;
    }
    if ((u[0] & 0xE0) == 0xC0 && (u[1] & 0xC0) == 0x80) {
        *cp = ((uint32_t)(u[0] & 0x1F) << 6) | (u[1] & 0x3F);
        return 2;
    }
    if ((u[0] & 0xF0) == 0xE0 && (u[1] & 0xC0) == 0x80 && (u[2] & 0xC0) == 0x80) {
        *cp = ((uint32_t)(u[0] & 0x0F) << 12) | ((uint32_t)(u[1] & 0x3F) << 6) | (u[2] & 0x3F);
        return 3;
    }
    if ((u[0] & 0xF8) == 0xF0 && (u[1] & 0xC0) == 0x80 &&
        (u[2] & 0xC0) == 0x80 && (u[3] & 0xC0) == 0x80) {
        *cp = ((uint32_t)(u[0] & 0x07) << 18) | ((uint32_t)(u[1] & 0x3F) << 12) |
              ((uint32_t)(u[2] & 0x3F) << 6) | (u[3] & 0x3F);
        return 4;
    }
    *cp = 0xFFFD;
    return 1;
}

void ui_format_node_name(const char *in, char *out, size_t size)
{
    if (!out || !size) return;
    if (!in) {
        out[0] = '\0';
        return;
    }
    size_t pos = 0;
    bool pending_space = false;
    const char *p = in;
    while (*p) {
        uint32_t cp = 0;
        size_t seq_len = decode_utf8(p, &cp);
        const char *seq = p;
        p += seq_len;
        if (cp == 0xFFFD) continue;
        if (cp < 0x20 || cp == ' ') {
            if (pos > 0) pending_space = true;
            continue;
        }
        if (is_emoji_codepoint(cp)) continue;
        size_t need = seq_len + (pending_space ? 1 : 0);
        if (pos + need >= size) break;
        if (pending_space) {
            out[pos++] = ' ';
            pending_space = false;
        }
        memcpy(out + pos, seq, seq_len);
        pos += seq_len;
    }
    out[pos] = '\0';
}
