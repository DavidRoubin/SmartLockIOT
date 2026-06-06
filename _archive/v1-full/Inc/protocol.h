#ifndef PROTOCOL_H
#define PROTOCOL_H

#include <stdint.h>
#include <stddef.h>

#define PROTOCOL_UID_MAX_LEN     10

typedef enum {
    MSG_CARD_EVENT    = 0x01,    /* device → gateway: tap or outcome */
    MSG_AUTH_RESPONSE = 0x02,    /* gateway → device: decision */
    MSG_TIME_SYNC     = 0x04,    /* gateway → device: RTC update */
} msg_type_t;

/* Same struct serves both the initial "card tapped, please authorize" message
 * and the follow-up "this is what we did" audit log. They share the same `seq`
 * so the gateway can correlate the request with its outcome.
 *
 *   InternalTask: ──REQUEST(seq=N)──►
 *                                     gateway
 *                 ◄──RESPONSE(seq=N)─
 *   InternalTask: ──GRANTED|DENIED|TIMEOUT(seq=N)──►
 */
typedef enum {
    EVENT_REQUEST = 0,    /* card just tapped, awaiting decision */
    EVENT_GRANTED = 1,    /* lock opened */
    EVENT_DENIED  = 2,    /* gateway said no */
    EVENT_TIMEOUT = 3,    /* no response from gateway in time */
    EVENT_OFFLINE = 4,    /* couldn't even send (queue overflow) */
} access_event_t;

#pragma pack(push, 1)

typedef struct {
    uint8_t  msg_type;       /* MSG_CARD_EVENT */
    uint16_t seq;            /* unique per scan; the REQUEST + outcome share it */
    uint32_t device_id;      /* derived from MCU UID */
    uint32_t timestamp;      /* unix epoch (UTC), 0 if RTC unset */
    uint8_t  uid_length;     /* 4, 7 or 10 */
    uint8_t  uid[PROTOCOL_UID_MAX_LEN];
    uint8_t  event;          /* access_event_t */
    uint16_t crc16;          /* CRC-16/CCITT-FALSE over preceding bytes */
} card_event_t;               /* 24 bytes */

typedef struct {
    uint8_t  msg_type;       /* MSG_AUTH_RESPONSE */
    uint16_t seq;            /* echoed from request */
    uint8_t  decision;       /* 0 = denied, 1 = granted */
    uint16_t open_ms;        /* how long to keep the lock open; 0 → use default */
    uint16_t crc16;
} auth_response_t;            /* 8 bytes */

typedef struct {
    uint8_t  msg_type;       /* MSG_TIME_SYNC */
    uint32_t timestamp;      /* unix epoch the device should adopt */
    uint16_t crc16;
} time_sync_t;                /* 7 bytes */

#pragma pack(pop)

/* CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF, no reflect, no xorout). */
uint16_t protocol_crc16(const uint8_t *data, size_t len);

/* Fills .crc16, then memcpy into out. Returns total byte count. */
size_t protocol_pack_card_event(card_event_t *m, uint8_t *out);

/* Verify length + CRC + msg_type. Returns 0 on success, <0 on error. */
int protocol_unpack_auth_response(const uint8_t *in, size_t len, auth_response_t *out);
int protocol_unpack_time_sync(const uint8_t *in, size_t len, time_sync_t *out);

/* Hex codec for AT+TEST=TXLRPKT="…" payloads. Uppercase, no separator. */
size_t protocol_to_hex(const uint8_t *in, size_t len, char *out);
int    protocol_from_hex(const char *in, size_t in_len, uint8_t *out, size_t out_max);

#endif /* PROTOCOL_H */
