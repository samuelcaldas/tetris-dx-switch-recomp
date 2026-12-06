/**
 * @file link_net.c
 * @brief Canal confiável sobre UDP — ver link_net.h.
 *
 * Compila no host (POSIX) e no Switch (bsd:s via libnx; os headers de
 * socket são os mesmos que o exemplo oficial switch-examples/network/ldn
 * usa: <sys/socket.h>, <arpa/inet.h>, <unistd.h>).
 */

#define _POSIX_C_SOURCE 199309L /* clock_gettime / CLOCK_MONOTONIC */

#include "link_net.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#ifdef __SWITCH__
#include <switch.h>
#include <sys/socket.h>
#include <unistd.h>
#else
#include <sys/socket.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#endif

#include "link_config.h"
#include "link_packet.h"

uint64_t link_now_ms(void) {
#ifdef __SWITCH__
    /* armGetSystemTick / armTicksToNs: libnx, switch/arm/counter.h. */
    return armTicksToNs(armGetSystemTick()) / 1000000ULL;
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000ULL +
           (uint64_t)ts.tv_nsec / 1000000ULL;
#endif
}

/* Uma entrada da janela de envio (DATA ou COMPLETE). */
typedef struct {
    int used;
    uint32_t pkt_seq;
    uint8_t type;          /* DATA ou COMPLETE */
    uint8_t adapter_seq;
    uint8_t data;          /* só DATA */
    uint64_t last_sent_ms;
} net_window_t;

struct link_net {
    int fd;
    struct sockaddr_storage peer;
    socklen_t peer_len;
    int connected;         /* 0 após disconnect() / BYE / perda travada */
    int peer_left;         /* BYE recebido */
    int peer_lost;         /* prazo de 2 s estourado (travado) */
    uint32_t next_pkt_seq; /* próximo seq de pacote a enviar */
    uint64_t created_ms;
    uint64_t last_rx_ms;   /* último pacote válido recebido */
    uint64_t last_tx_ms;   /* último pacote enviado (qualquer tipo) */
    /* Janela de DATA (8) + slot próprio do COMPLETE mais recente. */
    net_window_t window[TETRISDX_LINK_NET_WINDOW];
    net_window_t complete; /* o COMPLETE pendente de ACK (latest wins) */
    uint8_t last_sent_adapter_seq; /* seq do último DATA aceito */
    int has_last_sent;
    /* Fila de entrada (bytes do oponente, ordem de chegada). */
    serial_wire_byte_t in_queue[TETRISDX_LINK_NET_IN_QUEUE];
    size_t in_head, in_tail, in_count;
    /* Dedup: últimos pkt_seqs recebidos. */
    uint32_t seen[TETRISDX_LINK_NET_SEEN_RING];
    size_t seen_pos;
    /* Borda de completion: só vira peer_completed() depois que o byte
     * daquele adapter_seq já foi entregue ao adaptador. */
    int complete_pending;
    uint8_t complete_pending_seq;
    int complete_ready;    /* borda disponível para peer_completed() */
    uint8_t delivered_seq; /* adapter_seq do último byte entregue */
    int has_delivered;
    LinkNetStats stats;
#ifdef TETRISDX_LINK_TEST_FAULTS
    int test_drop_next;
#endif
};

/* ------------------------------------------------------------------ */
/* Envio bruto (com injeção de falha de teste)                         */
/* ------------------------------------------------------------------ */

static int net_send_raw(link_net_t* n, const uint8_t* buf, size_t len) {
    ssize_t rc;
    if (!n || n->fd < 0) return -1;
#ifdef TETRISDX_LINK_TEST_FAULTS
    if (n->test_drop_next > 0) {
        n->test_drop_next--;
        /* Finge que enviou: o pacote some, a retransmissão terá de
         * recuperá-lo. */
        n->stats.packets_sent++;
        n->last_tx_ms = link_now_ms();
        return (int)len;
    }
#endif
    rc = sendto(n->fd, buf, len, 0, (const struct sockaddr*)&n->peer,
                n->peer_len);
    if (rc < 0) return -1;
    n->stats.packets_sent++;
    n->last_tx_ms = link_now_ms();
    return (int)rc;
}

static int net_send_packet(link_net_t* n, uint8_t type, uint32_t pkt_seq,
                           const uint8_t* payload, size_t payload_len) {
    uint8_t buf[TETRISDX_LINK_MAX_PACKET_SIZE];
    size_t len = link_packet_encode(type, pkt_seq, payload, payload_len,
                                    buf, sizeof(buf));
    if (len == 0) return -1;
    return net_send_raw(n, buf, len);
}

static void net_send_ack(link_net_t* n, uint32_t pkt_seq) {
    uint8_t payload[4];
    payload[0] = (uint8_t)(pkt_seq & 0xFFu);
    payload[1] = (uint8_t)((pkt_seq >> 8) & 0xFFu);
    payload[2] = (uint8_t)((pkt_seq >> 16) & 0xFFu);
    payload[3] = (uint8_t)((pkt_seq >> 24) & 0xFFu);
    if (net_send_packet(n, TETRISDX_LINK_PKT_ACK, n->next_pkt_seq++,
                        payload, sizeof(payload)) >= 0) {
        n->stats.acks_sent++;
    }
}

/* ------------------------------------------------------------------ */
/* Recepção e processamento de pacotes                                 */
/* ------------------------------------------------------------------ */

static int net_seen_before(link_net_t* n, uint32_t pkt_seq) {
    size_t i;
    for (i = 0; i < TETRISDX_LINK_NET_SEEN_RING; i++) {
        if (n->seen[i] == pkt_seq) return 1;
    }
    return 0;
}

static void net_mark_seen(link_net_t* n, uint32_t pkt_seq) {
    n->seen[n->seen_pos] = pkt_seq;
    n->seen_pos = (n->seen_pos + 1) % TETRISDX_LINK_NET_SEEN_RING;
}

static void net_handle_packet(link_net_t* n, const uint8_t* buf,
                              size_t len) {
    uint8_t type = 0;
    uint32_t pkt_seq = 0;
    const uint8_t* payload = NULL;
    size_t payload_len = 0;
    if (link_packet_decode(buf, len, &type, &pkt_seq, &payload,
                           &payload_len) != 0) {
        n->stats.bad_packets++;
        return;
    }
    n->stats.packets_recv++;
    n->last_rx_ms = link_now_ms();

    switch (type) {
        case TETRISDX_LINK_PKT_ACK: {
            uint32_t acked;
            size_t i;
            if (payload_len != 4) return;
            acked = (uint32_t)payload[0] |
                    ((uint32_t)payload[1] << 8) |
                    ((uint32_t)payload[2] << 16) |
                    ((uint32_t)payload[3] << 24);
            n->stats.acks_recv++;
            for (i = 0; i < TETRISDX_LINK_NET_WINDOW; i++) {
                if (n->window[i].used &&
                    n->window[i].pkt_seq == acked) {
                    n->window[i].used = 0;
                }
            }
            if (n->complete.used && n->complete.pkt_seq == acked) {
                n->complete.used = 0;
            }
            return;
        }
        case TETRISDX_LINK_PKT_BYE:
            /* O outro lado saiu limpo: cabo cai na hora. */
            n->peer_left = 1;
            n->connected = 0;
            n->in_count = 0;
            n->in_head = 0;
            n->in_tail = 0;
            n->complete_pending = 0;
            n->complete_ready = 0;
            return;
        case TETRISDX_LINK_PKT_PING:
            return; /* heartbeat: só atualiza last_rx (feito acima) */
        case TETRISDX_LINK_PKT_HELLO:
            /* HELLO fora da descoberta é ignorado (o canal já existe). */
            return;
        case TETRISDX_LINK_PKT_DATA:
        case TETRISDX_LINK_PKT_COMPLETE: {
            int duplicate;
            if (type == TETRISDX_LINK_PKT_DATA && payload_len != 2) return;
            if (type == TETRISDX_LINK_PKT_COMPLETE &&
                payload_len != 1) {
                return;
            }
            duplicate = net_seen_before(n, pkt_seq);
            /* ACK sempre, inclusive duplicata (a perda do ACK é a
             * causa mais comum de duplicata). */
            net_send_ack(n, pkt_seq);
            if (duplicate) {
                n->stats.duplicates++;
                return;
            }
            net_mark_seen(n, pkt_seq);
            if (type == TETRISDX_LINK_PKT_DATA) {
                serial_wire_byte_t wire;
                wire.seq = payload[0];
                wire.data = payload[1];
                if (n->in_count >= TETRISDX_LINK_NET_IN_QUEUE) {
                    n->stats.queue_full_drops++;
                    return;
                }
                n->in_queue[n->in_tail] = wire;
                n->in_tail = (n->in_tail + 1) %
                             TETRISDX_LINK_NET_IN_QUEUE;
                n->in_count++;
                n->stats.bytes_recv++;
            } else {
                /* COMPLETE mais recente vence; a borda só fica
                 * disponível quando o byte daquele seq for entregue. */
                n->complete_pending = 1;
                n->complete_pending_seq = payload[0];
                n->complete_ready =
                    (n->has_delivered &&
                     n->delivered_seq == payload[0]) ? 1 : 0;
            }
            return;
        }
        default:
            n->stats.bad_packets++;
            return;
    }
}

static void net_drain_socket(link_net_t* n) {
    int i;
    for (i = 0; i < 64; i++) {
        uint8_t buf[TETRISDX_LINK_MAX_PACKET_SIZE];
        ssize_t rc = recvfrom(n->fd, buf, sizeof(buf), 0, NULL, NULL);
        if (rc < 0) {
            /* EAGAIN/EWOULDBLOCK = fila vazia; outro erro = ignora e
             * tenta de novo na próxima chamada (o peer-lost cobre a
             * falha persistente). */
            return;
        }
        if (rc == 0) return;
        net_handle_packet(n, buf, (size_t)rc);
        if (!n->connected) return;
    }
}

/* Tempo decorrido em ms, à prova de underflow: `now` é capturado no
 * início do drive, ANTES do drain; se o relógio avançar durante o
 * drain, um pacote pode carimbar last_rx/last_tx com um valor maior
 * que `now`, e `now - then` sem guarda viraria ~2^64 ms — o que já
 * disparou o peer-lost espuriamente nos testes host (a fila e a borda
 * COMPLETE eram descartadas no meio de um frame). */
static uint64_t elapsed_ms(uint64_t now, uint64_t then) {
    return now >= then ? now - then : 0;
}

static void net_retransmit(link_net_t* n, uint64_t now) {
    size_t i;
    for (i = 0; i < TETRISDX_LINK_NET_WINDOW; i++) {
        net_window_t* w = &n->window[i];
        uint8_t payload[2];
        if (!w->used) continue;
        if (elapsed_ms(now, w->last_sent_ms) <
            TETRISDX_LINK_NET_RETRANSMIT_MS) {
            continue;
        }
        payload[0] = w->adapter_seq;
        payload[1] = w->data;
        if (net_send_packet(n, TETRISDX_LINK_PKT_DATA, w->pkt_seq,
                            payload, sizeof(payload)) >= 0) {
            w->last_sent_ms = now;
            n->stats.retransmits++;
        }
    }
    if (n->complete.used &&
        elapsed_ms(now, n->complete.last_sent_ms) >=
            TETRISDX_LINK_NET_RETRANSMIT_MS) {
        uint8_t payload[1];
        payload[0] = n->complete.adapter_seq;
        if (net_send_packet(n, TETRISDX_LINK_PKT_COMPLETE,
                            n->complete.pkt_seq, payload,
                            sizeof(payload)) >= 0) {
            n->complete.last_sent_ms = now;
            n->stats.retransmits++;
        }
    }
}

static void net_heartbeat(link_net_t* n, uint64_t now) {
    if (elapsed_ms(now, n->last_tx_ms) < TETRISDX_LINK_NET_HEARTBEAT_MS) {
        return;
    }
    (void)net_send_packet(n, TETRISDX_LINK_PKT_PING, n->next_pkt_seq++,
                          NULL, 0);
}

static void net_check_peer_lost(link_net_t* n, uint64_t now) {
    if (!n->connected || n->peer_lost) return;
    if (elapsed_ms(now, n->last_rx_ms) < TETRISDX_LINK_NET_PEER_LOST_MS) {
        return;
    }
    n->peer_lost = 1;
    n->connected = 0;
    n->in_count = 0;
    n->in_head = 0;
    n->in_tail = 0;
    n->complete_pending = 0;
    n->complete_ready = 0;
    n->stats.peer_lost_events++;
}

/* Dirige o canal: drena o socket, retransmite, heartbeat, perda. */
static void link_net_drive(link_net_t* n) {
    uint64_t now;
    if (!n) return;
    now = link_now_ms();
    if (n->connected) {
        net_drain_socket(n);
        if (!n->connected) return; /* BYE recebido no drain */
        net_retransmit(n, now);
        net_heartbeat(n, now);
    }
    net_check_peer_lost(n, now);
}

/* ------------------------------------------------------------------ */
/* API pública                                                         */
/* ------------------------------------------------------------------ */

link_net_t* link_net_create(int fd, const struct sockaddr* peer,
                            socklen_t peer_len) {
    link_net_t* n;
    uint64_t now;
    if (fd < 0 || !peer || peer_len == 0 ||
        peer_len > sizeof(n->peer)) {
        return NULL;
    }
    n = (link_net_t*)calloc(1, sizeof(link_net_t));
    if (!n) return NULL;
    /* O dreno (net_drain_socket) chama recvfrom sem select antes:
     * o fd TEM de ser não-bloqueante. Não usar MSG_DONTWAIT no
     * recvfrom — ver link_socket_set_nonblocking em link_net.h (o
     * macro some quando _POSIX_C_SOURCE é definido, e varia entre
     * versões da libnx). */
    if (link_socket_set_nonblocking(fd) != 0) {
        free(n);
        return NULL;
    }
    n->fd = fd;
    memcpy(&n->peer, peer, peer_len);
    n->peer_len = peer_len;
    n->connected = 1;
    n->next_pkt_seq = 1; /* 0 é reservado: nunca é um seq válido */
    now = link_now_ms();
    n->created_ms = now;
    n->last_rx_ms = now;
    n->last_tx_ms = now;
    /* Anel de dedup: 0 nunca é emitido, então zerar é "vazio". */
    memset(n->seen, 0, sizeof(n->seen));
    return n;
}

void link_net_destroy(link_net_t* n) {
    if (!n) return;
    if (n->fd >= 0) {
        close(n->fd);
        n->fd = -1;
    }
    free(n);
}

int link_net_send(link_net_t* n, serial_wire_byte_t byte) {
    size_t i;
    net_window_t* slot = NULL;
    uint8_t payload[2];
    if (!n || !n->connected) return 0;
    link_net_drive(n);
    if (!n->connected) return 0;
    for (i = 0; i < TETRISDX_LINK_NET_WINDOW; i++) {
        if (!n->window[i].used) {
            slot = &n->window[i];
            break;
        }
    }
    if (!slot) return 0; /* janela cheia: o adaptador conta a perda */
    payload[0] = byte.seq;
    payload[1] = byte.data;
    slot->used = 1;
    slot->pkt_seq = n->next_pkt_seq++;
    slot->type = TETRISDX_LINK_PKT_DATA;
    slot->adapter_seq = byte.seq;
    slot->data = byte.data;
    slot->last_sent_ms = link_now_ms();
    if (net_send_packet(n, TETRISDX_LINK_PKT_DATA, slot->pkt_seq,
                        payload, sizeof(payload)) < 0) {
        slot->used = 0;
        return 0;
    }
    n->last_sent_adapter_seq = byte.seq;
    n->has_last_sent = 1;
    n->stats.bytes_sent++;
    return 1;
}

int link_net_recv(link_net_t* n, serial_wire_byte_t* out) {
    serial_wire_byte_t wire;
    if (!n || !out) return 0;
    link_net_drive(n);
    if (n->in_count == 0) return 0;
    wire = n->in_queue[n->in_head];
    n->in_head = (n->in_head + 1) % TETRISDX_LINK_NET_IN_QUEUE;
    n->in_count--;
    *out = wire;
    n->delivered_seq = wire.seq;
    n->has_delivered = 1;
    if (n->complete_pending &&
        n->complete_pending_seq == wire.seq) {
        n->complete_ready = 1;
    }
    return 1;
}

int link_net_peer_present(link_net_t* n) {
    if (!n) return 0;
    link_net_drive(n);
    return n->connected ? 1 : 0;
}

int link_net_peer_completed(link_net_t* n) {
    if (!n) return 0;
    link_net_drive(n);
    if (!n->complete_ready) return 0;
    n->complete_ready = 0;
    n->complete_pending = 0;
    return 1;
}

void link_net_signal_complete(link_net_t* n) {
    uint8_t payload[1];
    if (!n || !n->connected || !n->has_last_sent) return;
    link_net_drive(n);
    if (!n->connected) return;
    /* Latest wins: um COMPLETE anterior sem ACK é substituído. */
    n->complete.used = 1;
    n->complete.pkt_seq = n->next_pkt_seq++;
    n->complete.type = TETRISDX_LINK_PKT_COMPLETE;
    n->complete.adapter_seq = n->last_sent_adapter_seq;
    n->complete.last_sent_ms = link_now_ms();
    payload[0] = n->complete.adapter_seq;
    (void)net_send_packet(n, TETRISDX_LINK_PKT_COMPLETE,
                          n->complete.pkt_seq, payload, sizeof(payload));
}

void link_net_disconnect(link_net_t* n) {
    int i;
    if (!n) return;
    if (n->connected) {
        /* BYE em rajada curta (best effort, sem ACK). */
        for (i = 0; i < 3; i++) {
            (void)net_send_packet(n, TETRISDX_LINK_PKT_BYE,
                                  n->next_pkt_seq++, NULL, 0);
        }
    }
    n->connected = 0;
    n->in_count = 0;
    n->in_head = 0;
    n->in_tail = 0;
    n->complete_pending = 0;
    n->complete_ready = 0;
}

void link_net_stats(link_net_t* n, LinkNetStats* out) {
    if (!n || !out) return;
    memcpy(out, &n->stats, sizeof(n->stats));
}

#ifdef TETRISDX_LINK_TEST_FAULTS
void link_net_set_test_drop(link_net_t* n, int drop_next) {
    if (!n) return;
    n->test_drop_next = drop_next > 0 ? drop_next : 0;
}
#endif
