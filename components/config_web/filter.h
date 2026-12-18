#pragma once
#include <stdbool.h>
typedef struct { char type[16], q[128]; bool audit; } node_filter_t;
bool parse_filter(node_filter_t *filter, const char *uri);
bool matches_filter(const node_filter_t *filter, const char *type, const char *name);
