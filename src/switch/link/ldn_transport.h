/**
 * @file ldn_transport.h
 * @brief Transporte primário por local wireless (ldn) — Opção B.
 *
 * Implementa serial_transport_t (transport.h) sobre a rede local do
 * sistema: o serviço ldn forma a rede (um console cria, o outro entra)
 * e os bytes do serial viajam como datagramas UDP por cima dela, no
 * MESMO canal confiável do fallback (link_net.h). O ldn em si NÃO
 * transfere dados de jogo — não existe SendData/ReceiveData no
 * serviço ldn. O que o ldn faz é: criar a rede Wi-Fi ad-hoc entre os
 * consoles, dar um IPv4 a cada nó (169.254.x.x, sem DHCP) e anunciar
 * a rede para descoberta. Os dados vão por sockets comuns (bsd:s),
 * exatamente como o exemplo oficial switch-examples/network/ldn faz
 * (UDP broadcast no exemplo; aqui, unicast ao IP do outro nó, com o
 * canal link_net por cima).
 *
 * Fluxo (todas as chamadas libnx verificadas — ver
 * docs/LDN-TRANSPORTE.md para as fontes):
 *   host:   ldnInitialize(ldn:u) -> ldnOpenAccessPoint ->
 *           ldnCreateNetwork(sec, user, netcfg) ->
 *           ldnSetAdvertiseData(advert) -> espera node_count == 2
 *           (ldnGetNetworkInfoAndHistory) -> IP do oponente =
 *           nodes[1].ip_addr -> socket UDP -> link_net.
 *   client: ldnInitialize(ldn:u) -> ldnOpenStation ->
 *           ldnScan(0, filter, list, 0x18, &total) -> casa o
 *           advertise_data -> ldnConnect(sec, user, versão, 0, info)
 *           -> espera StationConnected -> IP do oponente =
 *           nodes[0].ip_addr (o AccessPoint) -> socket UDP -> link_net.
 *
 * Serviço: ldn:u (LdnServiceType_User). ldn:s é só do sistema e NÃO é
 * usado. O NACP do NRO precisa carregar o LocalCommunicationId
 * (TETRISDX_LINK_LOCAL_COMMUNICATION_ID, escrito por
 * tools/set_nacp_local_comm_id.py no offset 0x30B0): com o valor
 * explícito, o ldn exige que ele conste no NACP; com -1 ele usaria o
 * primeiro do NACP — e o NACP do hbmenu não é o nosso. Os dois
 * consoles precisam rodar o mesmo NRO (mesmo host de lançamento).
 *
 * Host: este arquivo compila um stub (ldn_transport_is_available() = 0,
 * create_* devolve NULL). Teste de ldn no host é MOCK, nunca real —
 * ver tests/test_link_transport.py.
 */

#ifndef TETRISDX_LDN_TRANSPORT_H
#define TETRISDX_LDN_TRANSPORT_H

#include "transport.h"

#ifdef __cplusplus
extern "C" {
#endif

/** 1 no Switch (ldn real), 0 no host (stub). */
int ldn_transport_is_available(void);

/** Opções da formação da rede ldn. */
typedef struct LinkLdnOptions {
    const char* user_name; /* NULL = nickname da conta / "Player" */
    int discover_timeout_ms; /* 0 = TETRISDX_LINK_DISCOVER_TIMEOUT_MS */
    uint32_t session_id;   /* 0 = aleatório por sessão */
} LinkLdnOptions;

/** Preenche as opções com os padrões de link_config.h. */
void ldn_transport_default_options(LinkLdnOptions* opts);

/**
 * Cria o lado host: cria a rede ldn e espera um cliente entrar.
 * Devolve o transporte conectado, ou NULL em erro/timeout.
 * Bloqueia até discover_timeout_ms. No host devolve NULL.
 */
serial_transport_t* ldn_transport_create_host(const LinkLdnOptions* opts);

/**
 * Cria o lado cliente: escaneia, encontra o host e conecta.
 * Devolve o transporte conectado, ou NULL em erro/timeout.
 * Bloqueia até discover_timeout_ms. No host devolve NULL.
 */
serial_transport_t* ldn_transport_create_client(const LinkLdnOptions* opts);

#ifdef __cplusplus
}
#endif

#endif /* TETRISDX_LDN_TRANSPORT_H */
