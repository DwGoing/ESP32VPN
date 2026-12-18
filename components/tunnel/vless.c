#include "stream_io.h"
#include "wire.h"
#include <string.h>
#include <sodium.h>
#include <sys/socket.h>

int vless_header(const node_t *node, const uint8_t *addr, size_t len, uint8_t out[320])
{
    if (!wire_destination(addr, len)) return -1;
    size_t n;
    out[0] = 0;
    if (sodium_hex2bin(out + 1, 16, node->uuid, strlen(node->uuid), "-", &n, NULL) || n != 16)
        return -1;
    uint8_t *p = out + 17;
    if (*node->flow) {
        if (!node->tls || strcmp(node->flow, "xtls-rprx-vision")) return -1;
        *p++ = 18;
        *p++ = 0x0a; // Addons.Flow (protobuf field 1)
        *p++ = 16;
        memcpy(p, node->flow, 16);
        p += 16;
    } else
        *p++ = 0;
    *p++ = 1;
    *p++ = addr[len - 2];
    *p++ = addr[len - 1];
    *p++ = addr[0] == 1 ? 1 : addr[0] == 3 ? 2 : 3;
    memcpy(p, addr + 1, len - 3);
    return (int)(p - out + len - 3);
}

int vless_start(tunnel_t *t, const node_t *node, const uint8_t *addr, size_t len)
{
    uint8_t request[320 + 21 + 64];
    int size = vless_header(node, addr, len, request);
    if (size < 0) return -1;
    t->response = true;
    if (*node->flow) {
        t->first_block = t->vision = true;
        memcpy(t->id, request + 1, 16);
        // End uplink padding immediately. Keep the outer TLS layer for every
        // upload, regardless of whether the peer switches its download path.
        memcpy(request + size, t->id, 16);
        size += 16;
        request[size++] = 1;
        put16(request + size, 0);
        put16(request + size + 2, 64);
        size += 4;
        if (wire_random(NULL, request + size, 64)) return -1;
        size += 64;
    }
    return wire_write(t, request, size);
}

int vless_read(tunnel_t *t, void *dst, size_t size)
{
    if (t->response) {
        uint8_t h[2];
        if (wire_take(t, h, 2) || h[0] || wire_skip(t, h[1])) return -1;
        t->response = false;
        if (!tunnel_pending(t)) return TUNNEL_CONTROL;
    }
    while (t->vision) {
        if (t->left) {
            int n = wire_read(t, dst, size < t->left ? size : t->left);
            if (n <= 0) return -1;
            t->left -= n;
            return n;
        }
        // If this record ends with padding, the next message can depend on
        // the client's TLS Finished. Yield to the duplex loop before reading it.
        bool consumed = t->padding != 0;
        if (wire_skip(t, t->padding)) return -1;
        t->padding = 0;
        if (t->command) {
            t->direct = t->command == 2;
            t->vision = false;
            if (consumed && !tunnel_pending(t)) return TUNNEL_CONTROL;
            break;
        }
        if (consumed && !tunnel_pending(t)) return TUNNEL_CONTROL;
        if (t->first_block) {
            uint8_t id[16];
            if (wire_take(t, id, 16) || memcmp(t->id, id, 16)) return -1;
            t->first_block = false;
        }
        uint8_t h[5];
        if (wire_take(t, h, 5) || h[0] > 2) return -1;
        t->command = h[0];
        t->left = be16(h + 1);
        t->padding = be16(h + 3);
        if (!t->left && !t->padding && !tunnel_pending(t)) return TUNNEL_CONTROL;
    }
    return t->direct ? (int)stream_recv(t->fd, dst, size) : wire_read(t, dst, size);
}
