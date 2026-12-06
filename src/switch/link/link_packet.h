/**
 * @file link_packet.h
 * @brief Framing puro dos pacotes do link 2P (host-testável, sem I/O).
 *
 * Layout no fio (todos os multi-byte em little-endian):
 *
 *   offset  size  campo
 *   0       4     magic "TDXL"
 *   4       1     versão do protocolo (TETRISDX_LINK_PROTOCOL_VERSION)
 *   5       1     tipo (DATA=1, HELLO=2, BYE=3, PING=4, ACK=5, COMPLETE=6)
 *   6       4     seq (u32 LE; número do pacote, para ACK/dedup)
 *   10      2     payload_len (u16 LE, 0..64)
 *   12      N     payload
 *   12+N    2     CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF) sobre os
 *                 bytes [0, 12+N)
 *
 * Payloads (ver link_net.h para o uso):
 *   DATA:     [adapter_seq u8, game_byte u8] — adapter_seq é o seq u8
 *             por direção do adaptador (transport.h); seq do cabeçalho
 *             é o número do pacote, usado para ACK e dedup.
 *   HELLO:    LinkAdvertise (14 bytes).
 *   ACK:      [pkt_seq u32 LE] — o pacote confirmado.
 *   COMPLETE: [adapter_seq u8] — o transfer que o mestre completou.
 *   BYE/PING: vazio.
 *
 * O mesmo framing é usado pelos dois transportes (ldn por cima de UDP e
 * sockets por Wi-Fi/LAN): o que muda é como os datagramas chegam, não o
 * que vai dentro deles. Por isso o ldn e o fallback interoperam no nível
 * do pacote — mas NÃO entre si numa mesma partida: os dois lados precisam
 * usar o mesmo transporte, escolhido antes de conectar.
 *
 * Payload do HELLO (LinkAdvertise, 14 bytes): session_id u32 LE,
 * scene_id u16 LE, comm_version u16 LE, role u8 (0=host, 1=client),
 * flags u8 (reservado, 0), reserved u32 (0). O host gera um session_id
 * aleatório por sessão para distinguir dois hosts do mesmo jogo por
 * perto; o cliente conecta no primeiro HELLO compatível que vir.
 */

#ifndef TETRISDX_LINK_PACKET_H
#define TETRISDX_LINK_PACKET_H

#include <stddef.h>
#include <stdint.h>

#include "link_config.h"

#ifdef __cplusplus
extern "C" {
#endif

/** CRC-16/CCITT-FALSE. Vetor conhecido: "123456789" -> 0x29B1. */
uint16_t link_crc16_ccitt(const uint8_t* data, size_t len);

/**
 * Codifica um pacote em `out` (capacidade `cap`).
 * Retorna o tamanho total (12 + len + 2), ou 0 em erro (payload > 64,
 * tipo inválido, buffer curto). Nunca escreve além de `cap`.
 */
size_t link_packet_encode(uint8_t type, uint32_t seq,
                          const uint8_t* payload, size_t payload_len,
                          uint8_t* out, size_t cap);

/**
 * Decodifica e valida um pacote recebido.
 * Retorna 0 e preenche os outs em sucesso; < 0 em erro:
 *   -1 curto demais (< 14 bytes), -2 magic inválido, -3 versão
 *   incompatível, -4 tipo desconhecido, -5 payload_len inconsistente
 *   com o tamanho, -6 CRC inválido.
 * Em sucesso, `*payload` aponta para dentro de `buf` (sem cópia).
 */
int link_packet_decode(const uint8_t* buf, size_t len,
                        uint8_t* type_out, uint32_t* seq_out,
                        const uint8_t** payload_out, size_t* payload_len_out);

/** Papel do nó no link (também usado no advertise). */
typedef enum LinkAdvertiseRole {
    LINK_ADVERTISE_ROLE_HOST = 0,
    LINK_ADVERTISE_ROLE_CLIENT = 1,
} LinkAdvertiseRole;

/** Payload do HELLO / advertise data ldn. */
typedef struct LinkAdvertise {
    uint32_t session_id;   /* aleatório por sessão do host */
    uint16_t scene_id;     /* TETRISDX_LINK_LDN_SCENE_ID */
    uint16_t comm_version; /* TETRISDX_LINK_LDN_COMM_VERSION */
    uint8_t role;          /* LinkAdvertiseRole */
    uint8_t flags;         /* reservado, 0 */
    uint32_t reserved;     /* 0 */
} LinkAdvertise;

/** Codifica um LinkAdvertise (sempre 14 bytes). 0 em erro. */
size_t link_advertise_encode(const LinkAdvertise* adv,
                             uint8_t* out, size_t cap);
/** Decodifica um LinkAdvertise. 0 ok, < 0 erro (curto / magic de cena
 *  incompatível não é erro aqui: o chamador compara scene/version). */
int link_advertise_decode(const uint8_t* buf, size_t len,
                          LinkAdvertise* adv_out);

/** Dois advertises são o mesmo jogo/versão/cena? (session_id ignorado:
 *  é o que distingue dois hosts.) */
int link_advertise_matches(const LinkAdvertise* a, const LinkAdvertise* b);

#ifdef __cplusplus
}
#endif

#endif /* TETRISDX_LINK_PACKET_H */
