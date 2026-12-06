/**
 * @file link_packet.c
 * @brief Framing dos pacotes do link 2P — ver link_packet.h.
 *
 * Puro: sem I/O, sem libnx, sem alocação. Compila no host e no Switch.
 */

#include "link_packet.h"

#include <string.h>

uint16_t link_crc16_ccitt(const uint8_t* data, size_t len) {
    uint16_t crc = 0xFFFFu;
    size_t i;
    int bit;
    if (!data) return crc;
    for (i = 0; i < len; i++) {
        crc ^= (uint16_t)data[i] << 8;
        for (bit = 0; bit < 8; bit++) {
            if (crc & 0x8000u) {
                crc = (uint16_t)((crc << 1) ^ 0x1021u);
            } else {
                crc = (uint16_t)(crc << 1);
            }
        }
    }
    return crc;
}

static void put_u16le(uint8_t* p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void put_u32le(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static uint16_t get_u16le(const uint8_t* p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t get_u32le(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

size_t link_packet_encode(uint8_t type, uint32_t seq,
                          const uint8_t* payload, size_t payload_len,
                          uint8_t* out, size_t cap) {
    uint16_t crc;
    size_t total;
    if (!out) return 0;
    if (type < TETRISDX_LINK_PKT_DATA ||
        type > TETRISDX_LINK_PKT_COMPLETE) {
        return 0;
    }
    if (payload_len > TETRISDX_LINK_MAX_PAYLOAD) return 0;
    if (payload_len > 0 && !payload) return 0;
    total = (size_t)TETRISDX_LINK_PACKET_HEADER_SIZE + payload_len +
            (size_t)TETRISDX_LINK_PACKET_CRC_SIZE;
    if (cap < total) return 0;
    out[0] = (uint8_t)TETRISDX_LINK_PACKET_MAGIC_0;
    out[1] = (uint8_t)TETRISDX_LINK_PACKET_MAGIC_1;
    out[2] = (uint8_t)TETRISDX_LINK_PACKET_MAGIC_2;
    out[3] = (uint8_t)TETRISDX_LINK_PACKET_MAGIC_3;
    out[4] = (uint8_t)TETRISDX_LINK_PROTOCOL_VERSION;
    out[5] = type;
    put_u32le(out + 6, seq);
    put_u16le(out + 10, (uint16_t)payload_len);
    if (payload_len > 0) {
        memcpy(out + TETRISDX_LINK_PACKET_HEADER_SIZE, payload, payload_len);
    }
    crc = link_crc16_ccitt(out,
                           (size_t)TETRISDX_LINK_PACKET_HEADER_SIZE +
                               payload_len);
    put_u16le(out + TETRISDX_LINK_PACKET_HEADER_SIZE + payload_len, crc);
    return total;
}

int link_packet_decode(const uint8_t* buf, size_t len,
                        uint8_t* type_out, uint32_t* seq_out,
                        const uint8_t** payload_out,
                        size_t* payload_len_out) {
    size_t payload_len;
    uint16_t want_crc, got_crc;
    if (!buf || len < (size_t)TETRISDX_LINK_PACKET_HEADER_SIZE +
                        (size_t)TETRISDX_LINK_PACKET_CRC_SIZE) {
        return -1;
    }
    if (buf[0] != (uint8_t)TETRISDX_LINK_PACKET_MAGIC_0 ||
        buf[1] != (uint8_t)TETRISDX_LINK_PACKET_MAGIC_1 ||
        buf[2] != (uint8_t)TETRISDX_LINK_PACKET_MAGIC_2 ||
        buf[3] != (uint8_t)TETRISDX_LINK_PACKET_MAGIC_3) {
        return -2;
    }
    if (buf[4] != (uint8_t)TETRISDX_LINK_PROTOCOL_VERSION) return -3;
    if (buf[5] < TETRISDX_LINK_PKT_DATA ||
        buf[5] > TETRISDX_LINK_PKT_COMPLETE) {
        return -4;
    }
    payload_len = get_u16le(buf + 10);
    if (payload_len > TETRISDX_LINK_MAX_PAYLOAD) return -5;
    if (len != (size_t)TETRISDX_LINK_PACKET_HEADER_SIZE + payload_len +
                    (size_t)TETRISDX_LINK_PACKET_CRC_SIZE) {
        return -5;
    }
    want_crc = link_crc16_ccitt(
        buf, (size_t)TETRISDX_LINK_PACKET_HEADER_SIZE + payload_len);
    got_crc = get_u16le(buf + TETRISDX_LINK_PACKET_HEADER_SIZE + payload_len);
    if (want_crc != got_crc) return -6;
    if (type_out) *type_out = buf[5];
    if (seq_out) *seq_out = get_u32le(buf + 6);
    if (payload_out) *payload_out = buf + TETRISDX_LINK_PACKET_HEADER_SIZE;
    if (payload_len_out) *payload_len_out = payload_len;
    return 0;
}

size_t link_advertise_encode(const LinkAdvertise* adv,
                             uint8_t* out, size_t cap) {
    if (!adv || !out || cap < TETRISDX_LINK_ADVERTISE_SIZE) return 0;
    put_u32le(out + 0, adv->session_id);
    put_u16le(out + 4, adv->scene_id);
    put_u16le(out + 6, adv->comm_version);
    out[8] = adv->role;
    out[9] = adv->flags;
    put_u32le(out + 10, adv->reserved);
    return TETRISDX_LINK_ADVERTISE_SIZE;
}

int link_advertise_decode(const uint8_t* buf, size_t len,
                          LinkAdvertise* adv_out) {
    if (!buf || !adv_out || len < TETRISDX_LINK_ADVERTISE_SIZE) return -1;
    adv_out->session_id = get_u32le(buf + 0);
    adv_out->scene_id = get_u16le(buf + 4);
    adv_out->comm_version = get_u16le(buf + 6);
    adv_out->role = buf[8];
    adv_out->flags = buf[9];
    adv_out->reserved = get_u32le(buf + 10);
    return 0;
}

int link_advertise_matches(const LinkAdvertise* a, const LinkAdvertise* b) {
    if (!a || !b) return 0;
    return a->scene_id == b->scene_id &&
           a->comm_version == b->comm_version &&
           a->role == LINK_ADVERTISE_ROLE_HOST;
}
