#pragma once
#include <stddef.h>
#include <stdint.h>

enum { STA_DNS_QUERY = 12 + 255 + 4 };
size_t sta_dns_query(uint8_t *query, uint16_t id, const char *host);
// Return an IPv4 address in network byte order, or zero on failure.
uint32_t sta_dns_answer(const uint8_t *query, size_t qlen, const uint8_t *reply, size_t len);
