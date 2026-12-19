#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { STA_DNS_QUERY = 12 + 255 + 4 };
size_t sta_dns_query(uint8_t *query, uint16_t id, const char *host);
// Return an IPv4 address in network byte order, or zero on failure.
uint32_t sta_dns_answer(const uint8_t *query, size_t qlen, const uint8_t *reply, size_t len);
// Parse a 48-byte SNTP v4 server reply into Unix epoch seconds (>= 1700000000).
bool sta_ntp_parse(const uint8_t *pkt, size_t len, uint32_t *unix_sec);
