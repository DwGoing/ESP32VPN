#include "portal.h"
#include <string.h>
size_t portal_answer(uint8_t *data, size_t len, size_t capacity)
{
    if (len < 17 || len > capacity || (data[2] & 0xf8) || data[4] || data[5] != 1)
        return 0;
    size_t pos = 12;
    while (pos < len && data[pos]) {
        if (data[pos] > 63) return 0;
        pos += 1u + data[pos];
    }
    if (pos > 266 || pos + 5 > len || data[pos+3] || data[pos+4] != 1) return 0;
    int ipv4 = !data[pos+1] && data[pos+2] == 1;
    const uint8_t answer[] = {0xc0,12,0,1,0,1,0,0,0,0,0,4,192,168,4,1};
    pos += 5;
    if (ipv4 && pos + sizeof answer > capacity) return 0;
    data[2] = 0x84 | (data[2] & 1);
    data[3] = 0;
    memset(data+6, 0, 6);
    if (!ipv4) return pos;
    data[7] = 1;
    memcpy(data + pos, answer, sizeof answer);
    return pos + sizeof answer;
}
