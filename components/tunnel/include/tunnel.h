#pragma once
#include "subparse.h"

// A control frame was consumed. Resume the duplex select loop.
enum { TUNNEL_CONTROL = -2 };
typedef struct tunnel tunnel_t;
// destination encodes SOCKS ATYP, address and network-order port.
tunnel_t *tunnel_open(const node_t *, const uint8_t *destination, size_t size);
int tunnel_fd(const tunnel_t *);
bool tunnel_pending(tunnel_t *);
ssize_t tunnel_read(tunnel_t *, void *, size_t);
ssize_t tunnel_write(tunnel_t *, const void *, size_t);
void tunnel_close(tunnel_t *);
