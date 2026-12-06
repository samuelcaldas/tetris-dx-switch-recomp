/**
 * @file link_net.h
 * @brief Canal confiável sobre UDP, comum aos transportes ldn e sockets.
 *
 * Este é o "fio" do link wireless: um socket UDP + endereço do oponente
 * viram o comportamento que o adaptador espera da vtable
 * serial_transport_t (transport.h) — send/recv não-bloqueantes,
 * peer_present() e o par signal_complete()/peer_completed().
 *
 * Os transportes (ldn_transport.c, socket_transport.c) só diferem em
 * COMO o socket e o endereço do oponente são obtidos (rede ldn formada
 * pelo sistema vs. descoberta por broadcast). Depois disso, tudo passa
 * por aqui: framing (link_packet.h), ACK + retransmissão, dedup,
 * heartbeat e detecção de perda. Um bug aqui afeta os dois transportes;
 * um acerto também.
 *
 * Protocolo no fio (ver link_config.h / link_packet.h):
 *   DATA     [adapter_seq, game_byte] — um byte do serial por pacote.
 *            Confirmado por ACK; reenviado a cada 10 ms sem ACK; a
 *            janela é de 8 pacotes — send() devolve 0 quando cheia.
 *   COMPLETE [adapter_seq] — o mestre completou um transfer. Vai num
 *            slot próprio (não consome a janela de DATA) e é reenviado
 *            até o ACK ou até ser substituído por um COMPLETE mais
 *            novo (só o mais recente importa). O lado receptor só
 *            entrega a borda a peer_completed() depois que o byte
 *            daquele adapter_seq já foi entregue via recv() — um
 *            COMPLETE que chega antes do DATA fica pendente, nunca
 *            completa o transfer com o byte errado.
 *   ACK      [pkt_seq] — confirma DATA ou COMPLETE.
 *   PING     heartbeat a cada 250 ms sem tráfego; mantém o
 *            peer_present() vivo nos intervalos sem transfers.
 *   BYE      saída limpa; o outro lado vê o cabo cair na hora.
 *
 * Perda do oponente: 2 s sem nenhum pacote válido -> peer_present()
 * lê 0, travado (não há reconexão no mesmo objeto; ver transport.h).
 * A fila de entrada é descartada nesse momento, como no disconnect.
 *
 * Relógio: link_now_ms() — CLOCK_MONOTONIC no host, armGetSystemTick/
 * armTicksToNs no Switch (libnx, switch/arm/counter.h). O canal é
 * dirigido pelas chamadas da vtable (cada função chama link_net_drive()
 * antes): não há thread própria. Isso significa que retransmissão,
 * heartbeat e detecção de perda só andam enquanto o adaptador é
 * tickado — no jogo, todo frame; fora da partida, não há o que manter.
 */

#ifndef TETRISDX_LINK_NET_H
#define TETRISDX_LINK_NET_H

#include <stddef.h>
#include <stdint.h>
#include <fcntl.h>
#include <sys/socket.h>

#ifdef __SWITCH__
#include <netinet/in.h>
#else
#include <netinet/in.h>
#endif

#include "transport.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Milissegundos monotônicos (host: CLOCK_MONOTONIC; Switch: ARM ticks). */
uint64_t link_now_ms(void);

/**
 * Marca `fd` como não-bloqueante com fcntl(F_SETFL, O_NONBLOCK).
 * 0 = ok, -1 = erro (errno).
 *
 * Por que não MSG_DONTWAIT no recvfrom: o MSG_DONTWAIT da libnx vive
 * em <sys/socket.h> sob `#if __BSD_VISIBLE`, e a newlib zera
 * __BSD_VISIBLE quando algum macro de feature-test estrito é definido
 * antes dos includes — link_net.c define _POSIX_C_SOURCE 199309L, o
 * que escondia o macro e quebrava a compilação no devkitA64
 * (CI run 47614456690: 'MSG_DONTWAIT' undeclared). O valor do macro
 * também varia entre versões da libnx, por isso o código não depende
 * mais dele: com o fd não-bloqueante, recvfrom(..., 0, ...) tem a
 * mesma semântica do dreno (retorna -1/EAGAIN com a fila vazia).
 *
 * O fcntl é a forma suportada no Switch: o serviço bsd implementa
 * fcntl limitado a F_GETFL e F_SETFL com O_NONBLOCK (switchbrew,
 * Sockets services), e a libnx exporta fcntl a partir do seu driver
 * de socket. No host é o fcntl POSIX usual. Verificado por
 * compilação com o devkitA64 local e pela doc citada acima — não é
 * um #define de contorno.
 */
static inline int link_socket_set_nonblocking(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) return -1;
    if (fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) return -1;
    return 0;
}

typedef struct link_net link_net_t;

/** Contadores do canal (diagnóstico / evidência). */
typedef struct LinkNetStats {
    uint32_t packets_sent;
    uint32_t packets_recv;
    uint32_t bytes_sent;     /* bytes do serial enviados */
    uint32_t bytes_recv;     /* bytes do serial recebidos */
    uint32_t acks_sent;
    uint32_t acks_recv;
    uint32_t retransmits;
    uint32_t duplicates;     /* pacotes repetidos descartados */
    uint32_t bad_packets;    /* pacotes inválidos descartados */
    uint32_t queue_full_drops; /* bytes descartados: fila de entrada cheia */
    uint32_t peer_lost_events;
} LinkNetStats;

/**
 * Cria o canal sobre um socket de datagramas já aberto (`fd`, dono
 * passa a ser o canal — fechado em link_net_destroy) e o endereço do
 * oponente (`peer`, copiado, com seu comprimento — AF_INET no Switch e
 * no uso real; AF_UNIX também é aceito no host, para os testes, quando
 * o sandbox bloqueia o loopback IPv4). Devolve NULL em erro. O canal
 * nasce "presente": last_rx = agora (a descoberta já provou que o
 * outro lado existe).
 */
link_net_t* link_net_create(int fd, const struct sockaddr* peer,
                            socklen_t peer_len);
void link_net_destroy(link_net_t* n);

/** Vtable do adaptador, delegada ao canal (ver transport.h). */
int link_net_send(link_net_t* n, serial_wire_byte_t byte);
int link_net_recv(link_net_t* n, serial_wire_byte_t* out);
int link_net_peer_present(link_net_t* n);
int link_net_peer_completed(link_net_t* n);
void link_net_signal_complete(link_net_t* n);
void link_net_disconnect(link_net_t* n);

/** Cópia das estatísticas acumuladas. */
void link_net_stats(link_net_t* n, LinkNetStats* out);

#ifdef TETRISDX_LINK_TEST_FAULTS
/**
 * Injeção de falha SÓ para testes host: descarta os próximos
 * `drop_next` pacotes de saída (finge que foram enviados). Usado para
 * provar que a retransmissão recupera a perda. Nunca ligar no Switch.
 */
void link_net_set_test_drop(link_net_t* n, int drop_next);
#endif

#ifdef __cplusplus
}
#endif

#endif /* TETRISDX_LINK_NET_H */
