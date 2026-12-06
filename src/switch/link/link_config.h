/**
 * @file link_config.h
 * @brief Constantes do transporte 2P wireless (Opção B, PLANO-2P.md §3/§4).
 *
 * Um único lugar para tudo o que os dois consoles precisam concordar:
 * identidade da rede ldn, porta UDP do fallback, formato dos pacotes e
 * timeouts do canal. Mudar qualquer valor aqui muda o protocolo no fio;
 * os dois lados precisam rodar o mesmo conjunto (a versão do protocolo é
 * verificada no pacote — ver link_packet.h).
 *
 * O transporte implementa a interface canônica da Fase 1
 * (src/switch/link/transport.h): vtable serial_transport_t, byte a byte,
 * não-bloqueante, com signal_complete()/peer_completed() para o relógio
 * do mestre. O adaptador (serial_link.h/.c) é quem modela SB/SC, IRQ
 * $0058 e mestre/escravo; o transporte só move bytes. NADA neste arquivo
 * muda o jogo — só o fio.
 *
 * DECISÕES REGISTRADAS (a validar contra o trace do protocolo do jogo,
 * docs/PROTOCOLO-2P-DX.md, Fase 0 — ainda não existe quando este arquivo
 * foi escrito):
 *
 *  1. Sem stall, sem lockstep no transporte. O adaptador NUNCA espera:
 *     um byte que não chegou quando o relógio do mestre expira é lido
 *     como $FF, e o byte tardio é descartado (serial_link.h). O
 *     transporte, portanto, não segura o frame: ele entrega cada byte
 *     o mais rápido possível (UDP imediato, sem batch) e confia no
 *     protocolo do jogo para tolerar perdas ocasionais — exatamente o
 *     que a vtable da Fase 1 prevê (dropped_idle / dropped_out_of_order
 *     / missed_late_peer). O custo real: a janela de um transfer DMG
 *     é ~1 ms (4096 ciclos) e o RTT do Wi-Fi local costuma ser 2–5 ms,
 *     então um byte enviado no início de um transfer raramente chega
 *     a tempo de ser lido NELE — mas o byte do escravo, enviado quando
 *     ele armou (em geral no frame anterior), já está no socket do
 *     mestre quando o tick do fim do frame drena a fila. Se o trace
 *     da Fase 0 mostrar rajadas de transfers back-to-back a 1 ms, o
 *     jogo vai ler $FF com frequência e o modo wireless precisa de
 *     outra estratégia (ex.: o adaptador segurar o relógio — fora do
 *     escopo desta fase).
 *  2. Confiabilidade best-effort no transporte, não TCP. Cada pacote
 *     DATA/COMPLETE é confirmado (ACK) e reenviado a cada
 *     LINK_NET_RETRANSMIT_MS até o ACK ou o prazo de perda. A janela
 *     de envio é LINK_NET_WINDOW (8 pacotes): send() devolve 0 quando
 *     cheia — o adaptador conta como dropped_send_full, como prevê a
 *     vtable ("não bufferizar silenciosamente"). Duplicatas são
 *     descartadas pelo número de sequência do pacote.
 *  3. Perda do oponente: LINK_NET_PEER_LOST_MS (2 s) sem nenhum pacote
 *     válido (dado, ACK, COMPLETE ou PING de heartbeat). Depois disso
 *     peer_present() lê 0 — o adaptador passa a completar transfers
 *     com $FF, como cabo puxado — e o runtime volta ao menu após o
 *     flush atômico do save (contrato em docs/LDN-TRANSPORTE.md). 2 s
 *     é UX ("o oponente saiu"), não um timeout medido no jogo.
 *  4. O canal é o MESMO nos dois transportes (link_net.c): ldn e
 *     sockets só diferem em como a rede é formada e como o endereço
 *     do oponente é descoberto. O framing (link_packet.h) é idêntico,
 *     mas os dois lados de uma partida precisam usar o MESMO
 *     transporte — não há interoperabilidade ldn<->sockets.
 *  5. Papel serial: quem CRIA a rede (host) é o mestre do serial
 *     (clock interno); quem ENTRA (client) é o escravo. Convenção
 *     deste adaptador; se o trace da Fase 0 disser que o DX espera o
 *     contrário no handshake, inverter é trocar o papel de lado.
 */

#ifndef TETRISDX_LINK_CONFIG_H
#define TETRISDX_LINK_CONFIG_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ */
/* Identidade do jogo na rede (os dois lados precisam ser idênticos)  */
/* ------------------------------------------------------------------ */

/** Versão do protocolo no fio. Incompatível -> pacote rejeitado. */
#define TETRISDX_LINK_PROTOCOL_VERSION 1

/**
 * LocalCommunicationId ldn (NACP offset 0x30B0, 8× u64; switchbrew NACP).
 * Valor arbitrário escolhido para este homebrew ("TDXL" embutido:
 * 0x01 0x00 'T' 'D' 'X' 'L' 0x00 0x00); não é um title id da Nintendo.
 * O mesmo valor é escrito no NACP do NRO por
 * tools/set_nacp_local_comm_id.py e usado como
 * LdnNetworkConfig.intent_id.local_communication_id — quando o valor é
 * explícito (não -1), o ldn exige que ele conste no NACP do processo
 * (switchbrew, LDN services, IntentId). Os dois consoles precisam rodar
 * o NRO com este NACP; rodar via hbmenu com outro NACP (ex.: o do
 * hbmenu) quebra a validação — ver docs/LDN-TRANSPORTE.md.
 */
#define TETRISDX_LINK_LOCAL_COMMUNICATION_ID 0x01005444584C0000ULL

/** SceneId ldn: dado arbitrário usado como filtro no Scan (0x5458="TX"). */
#define TETRISDX_LINK_LDN_SCENE_ID 0x5458

/** LocalCommunicationVersion ldn (passada a ldnConnect e guardada no
 *  NetworkConfig; os dois lados precisam concordar). */
#define TETRISDX_LINK_LDN_COMM_VERSION 1

/** Máximo de nós na rede ldn: exatamente 2 (VS é 2P, PLANO-2P §8). */
#define TETRISDX_LINK_LDN_NODE_COUNT_MAX 2

/**
 * Canal ldn pedido no NetworkConfig. 0 = deixar o sistema escolher.
 * Em retail o ldnCreateNetwork sobrescreve o canal com 0 de qualquer
 * forma (switchbrew, CreateNetwork); o valor aqui é só o pedido inicial.
 */
#define TETRISDX_LINK_LDN_CHANNEL 0

/**
 * Passphrase ldn (16 bytes, mínimo exigido: 0x10–0x40, ldn.h
 * LdnSecurityConfig). É a chave da rede ldn, não uma credencial de
 * usuário: quem tem o NRO consegue lê-la, como no exemplo oficial
 * switch-examples/network/ldn (que também embute a sua). Serve para
 * que só consoles rodando este jogo entrem na rede, não para sigilo.
 * SecurityMode Product (abaixo) cifra os data frames (switchbrew,
 * SecurityMode: modo 1 = data frames cifrados). Trocar a passphrase
 * exige trocar nos dois lados ao mesmo tempo.
 */
#define TETRISDX_LINK_LDN_PASSPHRASE_LEN 16
static const uint8_t TETRISDX_LINK_LDN_PASSPHRASE[16] = {
    'T', 'D', 'X', 'L', '-', '2', 'P', '-',
    'l', 'i', 'n', 'k', '-', 'v', '1', 0x00
};

/** SecurityMode ldn: Product (1) é o padrão recomendado (ldn.h). */
#define TETRISDX_LINK_LDN_SECURITY_MODE 1 /* LdnSecurityMode_Product */

/* ------------------------------------------------------------------ */
/* Pacotes no fio (ver link_packet.h para o layout byte a byte)        */
/* ------------------------------------------------------------------ */

/** Magic de 4 bytes no início de todo pacote ("TDXL"). */
#define TETRISDX_LINK_PACKET_MAGIC_0 'T'
#define TETRISDX_LINK_PACKET_MAGIC_1 'D'
#define TETRISDX_LINK_PACKET_MAGIC_2 'X'
#define TETRISDX_LINK_PACKET_MAGIC_3 'L'

/** Tipos de pacote. */
#define TETRISDX_LINK_PKT_DATA     1 /* 1 byte do serial: [seq, data] */
#define TETRISDX_LINK_PKT_HELLO    2 /* descoberta / apresentação */
#define TETRISDX_LINK_PKT_BYE      3 /* saída limpa: o outro lado vê o cabo cair */
#define TETRISDX_LINK_PKT_PING     4 /* heartbeat (payload vazio) */
#define TETRISDX_LINK_PKT_ACK      5 /* confirma pacote: [pkt_seq u32 LE] */
#define TETRISDX_LINK_PKT_COMPLETE 6 /* mestre completou transfer: [seq u8] */

/** Tamanho do cabeçalho do pacote: magic(4) + ver(1) + tipo(1) +
 *  seq LE u32(4) + payload_len LE u16(2). */
#define TETRISDX_LINK_PACKET_HEADER_SIZE 12
/** Rodapé: CRC-16/CCITT-FALSE sobre tudo antes dele. */
#define TETRISDX_LINK_PACKET_CRC_SIZE 2

/** Maior payload aceito num pacote (DATA usa 2 bytes; HELLO usa 14). */
#define TETRISDX_LINK_MAX_PAYLOAD 64
/** Maior pacote possível: cabeçalho + payload + CRC. */
#define TETRISDX_LINK_MAX_PACKET_SIZE \
    (TETRISDX_LINK_PACKET_HEADER_SIZE + TETRISDX_LINK_MAX_PAYLOAD + \
     TETRISDX_LINK_PACKET_CRC_SIZE)

/** Payload do HELLO / advertise data: session_id u32 + scene u16 +
 *  comm_version u16 + role u8 + flags u8 + reservado u32. */
#define TETRISDX_LINK_ADVERTISE_SIZE 14
/** AdvertiseData ldn aceita até 0x180 bytes; usamos 14. */
#define TETRISDX_LINK_LDN_ADVERTISE_MAX 0x180

/* ------------------------------------------------------------------ */
/* Canal confiável sobre UDP (link_net.c, comum a ldn e sockets)       */
/* ------------------------------------------------------------------ */

/** Pacotes DATA/COMPLETE sem ACK simultâneos (janela de envio). */
#define TETRISDX_LINK_NET_WINDOW 8
/** Bytes do oponente enfileirados para o adaptador drenar. */
#define TETRISDX_LINK_NET_IN_QUEUE 64
/** Últimos pkt_seqs recebidos lembrados para descartar duplicatas. */
#define TETRISDX_LINK_NET_SEEN_RING 32
/** Intervalo entre reenvios de um pacote sem ACK. */
#define TETRISDX_LINK_NET_RETRANSMIT_MS 10
/** Intervalo do heartbeat quando não há tráfego. */
#define TETRISDX_LINK_NET_HEARTBEAT_MS 250
/**
 * Sem nenhum pacote válido por este tempo, o oponente é dado como
 * perdido (ver decisão 3). ~120 frames.
 */
#define TETRISDX_LINK_NET_PEER_LOST_MS 2000

/* ------------------------------------------------------------------ */
/* Transporte fallback por sockets (bsd:s no Switch, POSIX no host)    */
/* ------------------------------------------------------------------ */

/** Porta UDP do fallback (e dos datagramas por cima do ldn). */
#define TETRISDX_LINK_SOCKET_PORT 47811
/** Endereço de broadcast para a descoberta no fallback. */
#define TETRISDX_LINK_SOCKET_BROADCAST_ADDR "255.255.255.255"

/* ------------------------------------------------------------------ */
/* Tempos da descoberta                                                */
/* ------------------------------------------------------------------ */

/** Período de um frame do GB: 59,73 Hz -> ~16,74 ms (referência). */
#define TETRISDX_LINK_FRAME_PERIOD_MS 16.74
/** Prazo da descoberta: quanto tempo o host espera um joiner e o
 *  cliente escaneia redes antes de desistir. */
#define TETRISDX_LINK_DISCOVER_TIMEOUT_MS 30000
/** Intervalo entre beacons HELLO do host no fallback por sockets. */
#define TETRISDX_LINK_BEACON_INTERVAL_MS 250
/** Intervalo entre scans ldn do cliente. */
#define TETRISDX_LINK_LDN_SCAN_INTERVAL_MS 200

#ifdef __cplusplus
}
#endif

#endif /* TETRISDX_LINK_CONFIG_H */
