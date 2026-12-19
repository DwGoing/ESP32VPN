#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static inline bool gproxy_decode(const void *blob, size_t size)
{
    return blob && size == 1 && (*(const uint8_t *)blob) != 0;
}

static inline bool parse_egress(const char *name, bool *wifi)
{
    if (!strcmp(name, "host")) *wifi = false;
    else if (!strcmp(name, "wifi")) *wifi = true;
    else return false;
    return true;
}

typedef struct { char ssid[33], password[64]; } network_t;
typedef struct {
    network_t saved[4];
    unsigned count, active;
} networks_t;

static inline bool networks_valid(const networks_t *n, size_t size)
{
    return size == sizeof *n && n->count <= 4 && n->active < n->count;
}

// Stage changes separately. Publish to readers only after the NVS commit.
static inline networks_t network_update(networks_t current, const char *ssid, const char *password)
{
    unsigned i = 0;
    while (i < current.count && strcmp(current.saved[i].ssid, ssid)) ++i;
    if (i == 4) i = (current.active + 1) % 4;
    if (i == current.count) current.count++;
    current.active = i;
    network_t *entry = &current.saved[i];
    memset(entry, 0, sizeof *entry);
    // join_wifi validated both lengths before staging.
    strcpy(entry->ssid, ssid);
    strcpy(entry->password, password);
    return current;
}

static inline networks_t network_remove(networks_t current, const char *ssid)
{
    if (!ssid || current.count > 4) return current;
    unsigned i = 0;
    while (i < current.count && strcmp(current.saved[i].ssid, ssid)) ++i;
    if (i == current.count) return current;
    for (unsigned j = i + 1; j < current.count; ++j)
        current.saved[j - 1] = current.saved[j];
    memset(&current.saved[current.count - 1], 0, sizeof current.saved[0]);
    current.count--;
    if (current.count == 0 || i == current.active) current.active = 0;
    else if (i < current.active) current.active--;
    return current;
}

typedef enum {
    WIFI_ACTION_NONE = 0,
    WIFI_ACTION_JOIN,
    WIFI_ACTION_START_AP,
} wifi_idle_action_t;

static inline wifi_idle_action_t wifi_idle_action(unsigned saved_count, bool ap_manual_off, bool sta_manual_off)
{
    if (saved_count > 0) return sta_manual_off ? WIFI_ACTION_NONE : WIFI_ACTION_JOIN;
    return ap_manual_off ? WIFI_ACTION_NONE : WIFI_ACTION_START_AP;
}

static inline bool wifi_should_auto_join(bool portal, bool ap_manual_on, bool sta_auto_failed,
                                         unsigned saved_count, bool sta_manual_off)
{
    if (saved_count == 0 || sta_manual_off) return false;
    if (!portal) return true;
    return ap_manual_on && !sta_auto_failed;
}

static inline const char *active_wifi_ssid(bool sta_up, const char *connected, const networks_t *n)
{
    if (!sta_up) return "";
    if (connected && *connected) return connected;
    return (n && n->count && n->active < n->count) ? n->saved[n->active].ssid : "";
}

static inline void clear_removed_ssid(char *connected, const char *removed)
{
    if (connected && removed && !strcmp(connected, removed)) connected[0] = '\0';
}

static inline bool ap_key_valid(const char *s)
{
    if (!s) return false;
    for (int i = 0; i < 8; ++i)
        if (s[i] < '0' || s[i] > '9') return false;
    return s[8] == '\0';
}

static inline void ap_key_format(char out[16], uint32_t rnd)
{
    snprintf(out, 16, "%08u", (unsigned)(rnd % 100000000u));
}

typedef bool (*ap_key_store_fn)(const char *key, void *ctx);

static inline bool ap_key_rotate(char out[16], uint32_t rnd, ap_key_store_fn save, void *ctx)
{
    ap_key_format(out, rnd);
    return save && save(out, ctx);
}
