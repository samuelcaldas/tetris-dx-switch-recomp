/**
 * @file socket_transport.h
 * @brief Transporte fallback por sockets UDP (Wi-Fi/LAN) — Opção B.
 *
 * Implementa serial_transport_t (transport.h) sobre UDP, atrás do MESMO
 * canal confiável do ldn (link_net.h). É o fallback para o caso de o
 * ldn se mostrar inviável no homebrew — e é também o único transporte
 * testável no host sem hardware Switch.
 *
 * Descoberta (o host anuncia, o cliente escuta):
 *   host:   bind na porta local -> envia HELLO (advertise) em broadcast
 *           a cada 250 ms -> quando chega um HELLO de um cliente, o
 *           endereço do remetente vira o oponente.
 *   client: bind na porta local -> escuta HELLOs; no modo direto
 *           (peer_host setado, usado nos testes host) envia HELLO
 *           direto ao host. Quando chega um HELLO de um host compatível
 *           (mesma scene/versão), responde com HELLO e o endereço do
 *           remetente vira o oponente.
 * Depois da descoberta, os dois lados trocam datagramas unicast com o
 * oponente. A descoberta é SÍNCRONA (bloqueia até
 * discover_timeout_ms): chamar a partir do menu / thread de setup,
 * NUNCA de dentro do tick do jogo.
 *
 * REGRA DE ATIVAÇÃO (não trocar silenciosamente): o socket SÓ vira
 * primário se houver evidência de que o ldn falhou (ex.: ldnInitialize
 * retorna erro no hardware, ou a rede ldn não forma entre os dois
 * consoles). Registrar o motivo com a evidência em
 * tests/evidence/ e em docs/LDN-TRANSPORTE.md antes de trocar.
 * Por padrão o primário é o ldn; o socket é fallback documentado.
 *
 * No Switch usa bsd:s (socketInitializeDefault/socketExit, libnx); no
 * host, sockets POSIX. A API de sockets é a mesma nos dois casos.
 */

#ifndef TETRISDX_SOCKET_TRANSPORT_H
#define TETRISDX_SOCKET_TRANSPORT_H

#include <stdint.h>

#include "transport.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Opções da descoberta / conexão por sockets. */
typedef struct LinkSocketOptions {
    uint16_t local_port;   /* 0 = TETRISDX_LINK_SOCKET_PORT */
    uint16_t remote_port;  /* porta de destino dos beacons; 0 = padrão */
    const char* broadcast_addr; /* NULL = 255.255.255.255 */
    /* Modo direto (testes host / IP conhecido): pula o broadcast. */
    const char* peer_host; /* NULL = descoberta por broadcast */
    uint16_t peer_port;    /* porta do oponente no modo direto */
    int discover_timeout_ms; /* 0 = TETRISDX_LINK_DISCOVER_TIMEOUT_MS */
    uint32_t session_id;   /* 0 = aleatório por processo */
    /* Gancho SÓ para testes host: quando setado, usa sockets de
     * domínio Unix no lugar de UDP/IPv4 (o sandbox desta VM bloqueia
     * o loopback IPv4 com EPERM; ver tests/test_link_transport.py).
     * Ignorado no Switch. `unix_local_path` é o caminho onde este
     * lado faz bind; `unix_peer_path` é o caminho do oponente (usado
     * como destino dos beacons HELLO pelo host e do HELLO direto
     * pelo cliente em modo direto). */
    const char* unix_local_path; /* NULL = UDP/IPv4 */
    const char* unix_peer_path;  /* NULL = sem destino Unix direto */
} LinkSocketOptions;

/** Preenche as opções com os padrões de link_config.h. */
void socket_transport_default_options(LinkSocketOptions* opts);

/**
 * Cria o lado host: anuncia a rede e espera um cliente.
 * Devolve o transporte conectado, ou NULL em erro/timeout.
 * Bloqueia até discover_timeout_ms.
 */
serial_transport_t* socket_transport_create_host(
    const LinkSocketOptions* opts);

/**
 * Cria o lado cliente: procura um host e conecta.
 * Devolve o transporte conectado, ou NULL em erro/timeout.
 * Bloqueia até discover_timeout_ms.
 */
serial_transport_t* socket_transport_create_client(
    const LinkSocketOptions* opts);

#ifdef TETRISDX_LINK_TEST_FAULTS
/**
 * Injeção de falha SÓ para testes host (ver link_net.h): descarta os
 * próximos `drop_next` pacotes de saída do transporte.
 */
void socket_transport_set_test_drop(serial_transport_t* t, int drop_next);
#endif

#ifdef __cplusplus
}
#endif

#endif /* TETRISDX_SOCKET_TRANSPORT_H */
