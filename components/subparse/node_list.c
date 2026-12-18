#include "subparse.h"
#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif

// New wire format: [uint32_t NODES_MAGIC][int count][node_t items...]
// Legacy nodes_v2 format: [int count][int group_count][char groups[64][64]][old node_t (name[64])...]
#define NODES_MAGIC 0x4E4F4445u /* "NODE" */
enum {
    WIRE_HEADER = 8,
    LEGACY_PREFIX = 4104,
    LEGACY_NAME_LEN = 64,
    LEGACY_MAX_GROUPS = 64,
    LEGACY_NODE_SIZE = sizeof(node_t) - (sizeof(((node_t *)0)->name) - LEGACY_NAME_LEN),
};
_Static_assert(offsetof(node_t, host) == 96, "node_t layout changed");
_Static_assert(sizeof(uint32_t) + sizeof(int) == WIRE_HEADER, "wire header size changed");

static void *resize(void *p, size_t bytes)
{
#ifdef ESP_PLATFORM
    return heap_caps_realloc(p, bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    return realloc(p, bytes);
#endif
}

bool node_list_reserve(node_list_t *list, size_t count)
{
    if (count <= list->capacity) return true;
    if (count > INT_MAX || count > (SIZE_MAX - WIRE_HEADER) / sizeof(node_t)) return false;
    node_t *items = resize(list->items, count * sizeof *items);
    if (!items) return false;
    list->items = items;
    list->capacity = count;
    return true;
}

void *node_list_pack(const node_list_t *list, size_t *size)
{
    if (!list || !size || list->count <= 0 || (size_t)list->count > list->capacity) return NULL;
    size_t payload = (size_t)list->count * sizeof(node_t);
    *size = WIRE_HEADER + payload;
    unsigned char *buf = resize(NULL, *size);
    if (!buf) return NULL;
    uint32_t magic = NODES_MAGIC;
    memcpy(buf, &magic, sizeof magic);
    memcpy(buf + sizeof magic, &list->count, sizeof list->count);
    memcpy(buf + WIRE_HEADER, list->items, payload);
    return buf;
}

bool node_list_unpack(node_list_t *list, const void *data, size_t size)
{
    if (!list || !data || size < WIRE_HEADER) return false;
    uint32_t head;
    memcpy(&head, data, sizeof head);
    if (head == NODES_MAGIC) {
        size_t payload = size - WIRE_HEADER;
        if (!payload || payload % sizeof(node_t)) return false;
        int count;
        memcpy(&count, (const unsigned char *)data + sizeof head, sizeof count);
        if (count <= 0 || (size_t)count != payload / sizeof(node_t) ||
            !node_list_reserve(list, (size_t)count))
            return false;
        memcpy(list->items, (const unsigned char *)data + WIRE_HEADER, payload);
        for (int i = 0; i < count; i++)
            list->items[i].name[sizeof(list->items[i].name) - 1] = 0;
        list->count = count;
        return true;
    }
    if (size < LEGACY_PREFIX) return false;
    size_t payload = size - LEGACY_PREFIX;
    if (!payload || payload % LEGACY_NODE_SIZE) return false;
    int counts[2];
    memcpy(counts, data, sizeof counts);
    if (counts[0] <= 0 || (size_t)counts[0] != payload / LEGACY_NODE_SIZE ||
        counts[1] < 0 || counts[1] > LEGACY_MAX_GROUPS ||
        !node_list_reserve(list, (size_t)counts[0]))
        return false;
    const unsigned char *src = (const unsigned char *)data + LEGACY_PREFIX;
    size_t tail = sizeof(node_t) - offsetof(node_t, host);
    for (int i = 0; i < counts[0]; i++) {
        node_t *dst = &list->items[i];
        const unsigned char *o = src + (size_t)i * LEGACY_NODE_SIZE;
        memset(dst, 0, sizeof *dst);
        memcpy(dst->name, o, LEGACY_NAME_LEN);
        dst->name[LEGACY_NAME_LEN - 1] = 0;
        memcpy((unsigned char *)dst + offsetof(node_t, host), o + LEGACY_NAME_LEN, tail);
    }
    list->count = counts[0];
    return true;
}
