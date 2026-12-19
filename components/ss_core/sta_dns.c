#include "sta_dns.h"
#include <string.h>

// lwIP's normal resolver uses the global NCM route. Only a STA tunnel needs
// a separate IPv4 question, sent to the STA DHCP resolver on a bound socket.
size_t sta_dns_query(uint8_t *query, uint16_t id, const char *host)
{
    memset(query, 0, STA_DNS_QUERY);
    query[0] = id >> 8;
    query[1] = id;
    query[2] = 1; // recursion desired
    query[5] = 1;
    size_t pos = 12;
    while (*host) {
        size_t n = strcspn(host, ".");
        if (!n || n > 63 || pos+1+n+5 > STA_DNS_QUERY) return 0;
        query[pos++] = n;
        memcpy(query+pos, host, n);
        pos += n;
        host += n;
        if (*host) ++host;
    }
    if (pos == 12) return 0;
    query[pos+2] = 1; // A
    query[pos+4] = 1; // IN
    return pos+5;
}

static unsigned word(const uint8_t *p)
{
    return ((unsigned)p[0] << 8) | p[1];
}

// Expand into DNS label format. Limit pointer hops and reject forward jumps.
static size_t name_at(const uint8_t *pkt, size_t len, size_t pos, uint8_t *out, size_t *next)
{
    size_t used = 0;
    unsigned jumps = 0;
    while (pos < len) {
        uint8_t n = pkt[pos++];
        if ((n & 0xc0) == 0xc0) {
            if (pos >= len || jumps >= 16) return 0;
            size_t offset = word(pkt+pos-1) & 0x3fff;
            if (offset < 12 || offset >= pos-1) return 0;
            if (!jumps) *next = pos+1;
            ++jumps;
            pos = offset;
            continue;
        }
        if (n > 63 || pos+n > len || used+1+n > 255) return 0;
        out[used++] = n;
        if (!n) {
            if (!jumps) *next = pos;
            return used;
        }
        memcpy(out+used, pkt+pos, n);
        pos += n;
        used += n;
    }
    return 0;
}

uint32_t sta_dns_answer(const uint8_t *query, size_t qlen, const uint8_t *pkt, size_t len)
{
    // Require a complete standard response, success, and the echoed question.
    if (qlen < 17 || qlen > STA_DNS_QUERY || len < qlen ||
        word(pkt) != word(query) || (word(pkt+2) & 0xfa0f) != 0x8000 ||
        word(pkt+4) != 1 || memcmp(pkt+12, query+12, qlen-12)) return 0;
    uint8_t expected[255], owner[255];
    size_t want = qlen-16, pos = qlen;
    memcpy(expected, query+12, want);
    for (unsigned i = 0; i < word(pkt+6); ++i) {
        size_t n = name_at(pkt, len, pos, owner, &pos);
        if (!n || pos+10 > len) return 0;
        unsigned type = word(pkt+pos), cls = word(pkt+pos+2), bytes = word(pkt+pos+8);
        pos += 10;
        if (pos+bytes > len) return 0;
        if (cls == 1 && n == want && !memcmp(owner, expected, n)) {
            if (type == 1 && bytes == 4) {
                uint32_t ip;
                memcpy(&ip, pkt+pos, sizeof ip);
                return ip;
            }
            if (type == 5) {
                size_t next;
                want = name_at(pkt, len, pos, expected, &next);
                if (!want || next != pos+bytes) return 0;
            }
        }
        pos += bytes;
    }
    return 0;
}

bool sta_ntp_parse(const uint8_t *pkt, size_t len, uint32_t *unix_sec)
{
    if (!pkt || !unix_sec || len < 48) return false;
    uint8_t li = pkt[0] >> 6;
    uint8_t mode = pkt[0] & 0x07;
    if (li == 3 || mode != 4 || pkt[1] == 0) return false;
    uint32_t ntp_sec = ((uint32_t)pkt[40] << 24) | ((uint32_t)pkt[41] << 16) |
                       ((uint32_t)pkt[42] << 8) | (uint32_t)pkt[43];
    const uint32_t NTP_UNIX_DELTA = 2208988800u;
    const uint32_t MIN_VALID_UNIX = 1700000000u;
    if (ntp_sec < NTP_UNIX_DELTA + MIN_VALID_UNIX) return false;
    *unix_sec = ntp_sec - NTP_UNIX_DELTA;
    return true;
}
