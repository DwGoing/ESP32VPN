#pragma once
#include <stdbool.h>
#include <stddef.h>

static inline bool board_psram_ok(size_t bytes)
{
    return bytes == 8u * 1024u * 1024u;
}
