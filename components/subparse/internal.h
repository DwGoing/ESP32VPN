#pragma once
#include "subparse.h"
#include <stdbool.h>
#include <string.h>

typedef struct {
    unsigned char group[4];
    int used;
    bool ended;
} decoder_t;

int decode_char(decoder_t *state, int c, unsigned char bytes[3]);
bool parse_uri(char *line, node_t *node);

static inline bool copy_field(char *dst, size_t capacity, const char *value)
{
    size_t n = strlen(value);
    if (!n || n >= capacity) return false;
    for (size_t i = 0; i < n; i++) if ((unsigned char)value[i] < 32) return false;
    memcpy(dst, value, n+1);
    return true;
}

#define field(dst, value) copy_field(dst, sizeof(dst), value)

static inline uint16_t port_number(const char *s)
{
    unsigned n = 0;
    while (*s) {
        if (*s < '0' || *s > '9') return 0;
        n = n*10 + (*s++ - '0');
        if (n > 65535) return 0;
    }
    return n;
}
