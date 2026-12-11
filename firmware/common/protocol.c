#include "protocol.h"
#include <string.h>

uint16_t crc16_ccitt(const uint8_t *data, size_t len)
{
    /* CRC-16/CCITT-FALSE: poly 0x1021, init 0xFFFF, no reflection.
     * Check value: "123456789" -> 0x29B1. Bitwise: small and slow is fine
     * at serial speeds; a 512-byte table makes it ~8x faster if needed. */
    uint16_t crc = 0xFFFF;
    while (len--) {
        crc ^= (uint16_t)(*data++) << 8;
        for (int i = 0; i < 8; i++)
            crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
    }
    return crc;
}

size_t cobs_encode(const uint8_t *in, size_t len, uint8_t *out)
{
    /* Each block starts with a code byte: the distance to the next zero
     * (or 0xFF for 254 non-zero bytes with no zero). The output contains
     * no 0x00 at all, so 0x00 can mark the end of a frame. */
    size_t code_pos = 0, o = 1;
    uint8_t code = 1;
    for (size_t i = 0; i < len; i++) {
        if (in[i] == 0) {
            out[code_pos] = code;
            code_pos = o++;
            code = 1;
        } else {
            out[o++] = in[i];
            if (++code == 0xFF) {
                out[code_pos] = code;
                code_pos = o++;
                code = 1;
            }
        }
    }
    out[code_pos] = code;
    return o;
}

int cobs_decode(const uint8_t *in, size_t len, uint8_t *out, size_t out_max)
{
    size_t i = 0, o = 0;
    while (i < len) {
        uint8_t code = in[i++];
        if (code == 0) return -1;                    /* zero inside a frame */
        for (uint8_t k = 1; k < code; k++) {
            if (i >= len || o >= out_max) return -1; /* truncated or too long */
            if (in[i] == 0) return -1;
            out[o++] = in[i++];
        }
        if (code != 0xFF && i < len) {               /* implied zero between blocks */
            if (o >= out_max) return -1;
            out[o++] = 0;
        }
    }
    return (int)o;
}

size_t frame_encode(const msg_t *m, uint8_t out[FRAME_MAX_WIRE])
{
    uint8_t raw[FRAME_MAX_RAW];
    raw[0] = m->version;
    raw[1] = m->type;
    put_u16(&raw[2], m->seq);
    memcpy(&raw[MSG_HEADER_LEN], m->payload, m->payload_len);
    size_t n = MSG_HEADER_LEN + m->payload_len;
    put_u16(&raw[n], crc16_ccitt(raw, n));
    n += 2;
    size_t w = cobs_encode(raw, n, out);
    out[w++] = 0x00;                                 /* end of frame */
    return w;
}

void frame_rx_init(frame_rx_t *rx) { memset(rx, 0, sizeof *rx); }

bool frame_rx_byte(frame_rx_t *rx, uint8_t byte, msg_t *m)
{
    if (byte != 0x00) {                              /* still inside a frame */
        if (rx->n < sizeof rx->buf) rx->buf[rx->n++] = byte;
        else rx->overflow = true;                    /* keep going until the 0x00 */
        return false;
    }
    /* 0x00: end of frame. Whatever happens, start afresh afterwards:
     * this is what lets the receiver resynchronise after garbage. */
    size_t n = rx->n;
    bool overflow = rx->overflow;
    rx->n = 0;
    rx->overflow = false;
    if (n == 0) return false;                        /* empty frame: ignore */
    if (overflow) { rx->too_long++; return false; }

    uint8_t raw[FRAME_MAX_RAW];
    int len = cobs_decode(rx->buf, n, raw, sizeof raw);
    if (len < MSG_HEADER_LEN + 2) { rx->bad_cobs++; return false; }
    if (crc16_ccitt(raw, len - 2) != get_u16(&raw[len - 2])) { rx->bad_crc++; return false; }

    m->version = raw[0];
    m->type = raw[1];
    m->seq = get_u16(&raw[2]);
    m->payload_len = (uint8_t)(len - 2 - MSG_HEADER_LEN);
    memcpy(m->payload, &raw[MSG_HEADER_LEN], m->payload_len);
    rx->good++;
    return true;
}

void msg_telemetry(msg_t *m, uint16_t seq, uint32_t t_ms,
                   int32_t temperature_centi_c)
{
    m->version = PROTO_VERSION;
    m->type = MSG_TELEMETRY;
    m->seq = seq;
    put_u32(&m->payload[0], t_ms);
    put_i32(&m->payload[4], temperature_centi_c);
    m->payload_len = MSG_TELEMETRY_PAYLOAD_LEN;
}

void msg_set_threshold(msg_t *m, uint16_t seq, int32_t threshold_centi_c)
{
    m->version = PROTO_VERSION;
    m->type = MSG_SET_THRESHOLD;
    m->seq = seq;
    put_i32(&m->payload[0], threshold_centi_c);
    m->payload_len = MSG_SET_THRESHOLD_PAYLOAD_LEN;
}

void msg_ack(msg_t *m, uint16_t seq, uint16_t acked_seq, uint8_t status)
{
    m->version = PROTO_VERSION;
    m->type = MSG_ACK;
    m->seq = seq;
    put_u16(&m->payload[0], acked_seq);
    m->payload[2] = status;
    m->payload_len = MSG_ACK_PAYLOAD_LEN;
}
