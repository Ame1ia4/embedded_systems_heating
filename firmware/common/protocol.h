/*
 * L15 device-to-host protocol: framing, integrity and message packing.
 *
 * Frame on the wire:   COBS( message bytes + CRC-16 ) followed by 0x00
 * Message bytes:       version(1) type(1) seq(2, LE) payload(0..MSG_MAX_PAYLOAD)
 * CRC:                 CRC-16/CCITT-FALSE over the message bytes, little-endian
 *
 * Pure C, no ESP-IDF: the same file builds on a laptop (test/test_proto.c),
 * and host/agent.py implements the same rules in Python.
 */
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#define PROTO_VERSION     1
#define MSG_HEADER_LEN    4
#define MSG_MAX_PAYLOAD   32
#define MSG_MAX_LEN       (MSG_HEADER_LEN + MSG_MAX_PAYLOAD)
#define FRAME_MAX_RAW     (MSG_MAX_LEN + 2)                  /* + CRC */
#define FRAME_MAX_WIRE    (FRAME_MAX_RAW + FRAME_MAX_RAW / 254 + 2)  /* COBS overhead + 0x00 */

/* Message payloads use little-endian integers. Temperatures are signed
 * centi-degrees Celsius. */
#define MSG_TELEMETRY_PAYLOAD_LEN  8  /* u32 t_ms, i32 temperature_centi_c */
#define MSG_SET_THRESHOLD_PAYLOAD_LEN 4 /* i32 threshold_centi_c */
#define MSG_ACK_PAYLOAD_LEN        3  /* u16 acked_seq, u8 status */

/* message types */
enum {
    MSG_TELEMETRY     = 0x01, /* device -> host: timestamp and temperature */
    MSG_SET_THRESHOLD = 0x02, /* host -> device: i32 threshold_centi_c     */
    MSG_ACK           = 0x03, /* either way:     u16 acked_seq, u8 status  */
};

enum {                       /* ACK status */
    ACK_OK          = 0,
    ACK_BAD_VERSION = 1,
    ACK_BAD_TYPE    = 2,
    ACK_BAD_VALUE   = 3,
};

typedef struct {
    uint8_t  version;
    uint8_t  type;
    uint16_t seq;
    uint8_t  payload[MSG_MAX_PAYLOAD];
    uint8_t  payload_len;
} msg_t;

/* ---- building blocks ---- */
uint16_t crc16_ccitt(const uint8_t *data, size_t len);
size_t   cobs_encode(const uint8_t *in, size_t len, uint8_t *out);
int      cobs_decode(const uint8_t *in, size_t len, uint8_t *out, size_t out_max);

/* ---- explicit little-endian serialisation ---- */
static inline void put_u16(uint8_t *p, uint16_t v) { p[0] = v; p[1] = v >> 8; }
static inline void put_u32(uint8_t *p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
static inline uint16_t get_u16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static inline uint32_t get_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static inline void put_i32(uint8_t *p, int32_t v) { put_u32(p, (uint32_t)v); }
static inline int32_t get_i32(const uint8_t *p)
{
    uint32_t value = get_u32(p);
    return value <= INT32_MAX
               ? (int32_t)value
               : (int32_t)((int64_t)value - INT64_C(0x100000000));
}

/* ---- whole frames ---- */
/* msg -> wire bytes (COBS, CRC, trailing 0x00). Returns bytes written. */
size_t frame_encode(const msg_t *m, uint8_t out[FRAME_MAX_WIRE]);

/* Byte-at-a-time receiver: feed every received byte in. */
typedef struct {
    uint8_t  buf[FRAME_MAX_WIRE];
    size_t   n;
    bool     overflow;
    /* statistics: worth reporting, they show link quality */
    uint32_t good, bad_crc, bad_cobs, too_long;
} frame_rx_t;

void frame_rx_init(frame_rx_t *rx);
/* Returns true when *m holds a complete, CRC-checked message. */
bool frame_rx_byte(frame_rx_t *rx, uint8_t byte, msg_t *m);

/* ---- typed helpers for this project's messages ---- */
void msg_telemetry(msg_t *m, uint16_t seq, uint32_t t_ms,
                   int32_t temperature_centi_c);
void msg_set_threshold(msg_t *m, uint16_t seq, int32_t threshold_centi_c);
void msg_ack(msg_t *m, uint16_t seq, uint16_t acked_seq, uint8_t status);
