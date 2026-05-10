#include "protocol.h"
#include <string.h>

uint16_t protocol_crc16(const uint8_t *data, size_t len)
{
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < len; i++) {
        crc ^= (uint16_t)data[i] << 8;
        for (int b = 0; b < 8; b++) {
            crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021)
                                 : (uint16_t)(crc << 1);
        }
    }
    return crc;
}

size_t protocol_pack_card_event(card_event_t *m, uint8_t *out)
{
    const size_t total = sizeof(*m);
    const size_t crc_offset = total - sizeof(uint16_t);
    m->crc16 = protocol_crc16((const uint8_t *)m, crc_offset);
    memcpy(out, m, total);
    return total;
}

int protocol_unpack_auth_response(const uint8_t *in, size_t len, auth_response_t *out)
{
    if (len < sizeof(*out)) return -1;
    if (in[0] != MSG_AUTH_RESPONSE) return -2;
    uint16_t got = (uint16_t)in[sizeof(*out) - 2] | ((uint16_t)in[sizeof(*out) - 1] << 8);
    uint16_t want = protocol_crc16(in, sizeof(*out) - 2);
    if (got != want) return -3;
    memcpy(out, in, sizeof(*out));
    return 0;
}

int protocol_unpack_time_sync(const uint8_t *in, size_t len, time_sync_t *out)
{
    if (len < sizeof(*out)) return -1;
    if (in[0] != MSG_TIME_SYNC) return -2;
    uint16_t got = (uint16_t)in[sizeof(*out) - 2] | ((uint16_t)in[sizeof(*out) - 1] << 8);
    uint16_t want = protocol_crc16(in, sizeof(*out) - 2);
    if (got != want) return -3;
    memcpy(out, in, sizeof(*out));
    return 0;
}

static inline char nibble_to_hex(uint8_t n)
{
    return (char)((n < 10) ? ('0' + n) : ('A' + n - 10));
}

static inline int hex_to_nibble(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

size_t protocol_to_hex(const uint8_t *in, size_t len, char *out)
{
    for (size_t i = 0; i < len; i++) {
        out[2 * i]     = nibble_to_hex((in[i] >> 4) & 0x0F);
        out[2 * i + 1] = nibble_to_hex(in[i] & 0x0F);
    }
    out[2 * len] = '\0';
    return 2 * len;
}

int protocol_from_hex(const char *in, size_t in_len, uint8_t *out, size_t out_max)
{
    if (in_len % 2) return -1;
    size_t bytes = in_len / 2;
    if (bytes > out_max) return -1;
    for (size_t i = 0; i < bytes; i++) {
        int hi = hex_to_nibble(in[2 * i]);
        int lo = hex_to_nibble(in[2 * i + 1]);
        if (hi < 0 || lo < 0) return -1;
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return (int)bytes;
}
