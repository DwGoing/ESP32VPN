#pragma once
#include "ss_core.h"
#include <stdbool.h>

typedef enum { NODE_SS, NODE_VLESS, NODE_ANYTLS } node_type_t;
static inline const char *node_label(node_type_t type)
{
    switch (type) {
    case NODE_SS: return "SS";
    case NODE_VLESS: return "VLESS";
    case NODE_ANYTLS: return "AnyTLS";
    default: return "?";
    }
}
typedef struct {
    char name[96], host[256], password[256];
    char uuid[37], flow[32], sni[256], fingerprint[32];
    char public_key[45], short_id[17];
    uint16_t port;
    ss_cipher_t cipher;
    node_type_t type;
    bool tls, insecure;
} node_t;

// Zero-initialize before first use. The list owns items; release with free(list.items).
// Only the magic header, count, and used records are serialized, never the allocation metadata.
typedef struct {
    int count;
    node_t *items;
    size_t capacity;
} node_list_t;

bool node_list_reserve(node_list_t *list, size_t count);
void *node_list_pack(const node_list_t *list, size_t *size);
bool node_list_unpack(node_list_t *list, const void *data, size_t size);

// An otherwise valid subscription can contain zero compatible nodes.
esp_err_t subparse(const char *text, node_list_t *out);

// Caller may feed HTTP fragments of arbitrary length. Finish consumes the parser.
typedef struct sub_reader sub_reader_t;
sub_reader_t *sub_reader_new(node_list_t *out);
esp_err_t sub_reader_feed(sub_reader_t *r, const char *bytes, size_t size);
esp_err_t sub_reader_finish(sub_reader_t *r);
