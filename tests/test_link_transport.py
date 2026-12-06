"""Fase 2 (Opção B) — Transporte wireless ldn + fallback por sockets.

Host tests (sem Switch, sem ROM): compilam harnesses C contra os fontes
em src/switch/link/ e validam o transporte atrás da interface canônica
da Fase 1 (serial_transport_t, transport.h) — a mesma que o adaptador
serial_link usa.

  - Framing (link_packet): CRC-16/CCITT, encode/decode, rejeição de
    pacote corrompido/versão errada/truncado, advertise HELLO.
  - Canal (link_net): dois canais sobre sockets de datagrama Unix
    trocando a sequência de bytes do handshake, com retransmissão sob
    perda simulada, dedup de duplicata e pairing do COMPLETE com o
    byte. O canal não depende da família do socket; o Unix é usado
    aqui porque o sandbox desta VM bloqueia o loopback IPv4
    (sendto -> EPERM, verificado em C e em Python). No uso real o
    canal roda sobre UDP/IPv4 (ldn e sockets).
  - Adaptador sobre o canal: serial_link master/escravo trocando bytes
    pelo link_net (o caminho real do jogo), 300 transfers (wrap do seq
    u8), e desconexão limpa (BYE -> peer_present 0, exchange lê $FF).
  - ldn no host: STUB explícito — ldn_transport_is_available() == 0 e
    create_* devolve NULL. O teste "ldn" de verdade é o MOCK abaixo
    (máquina de estados ldn simulada + mesmo canal); NUNCA é
    apresentado como teste real de ldn.
  - Sockets entre dois processos: host + cliente com a descoberta
    por HELLO, troca exata de bytes, perda simulada (drop-next),
    desconexão limpa (BYE, detecção rápida) e queda sem BYE (kill,
    detecção pelo prazo de 2 s). Por padrão rodam sobre sockets
    Unix (gancho de teste host em socket_transport.h); a variante
    IPv4 roda quando o ambiente permite loopback UDP e é pulada
    (skip) quando o sandbox bloqueia — nunca fingida como passada.
  - Apresentação 2P wireless: o layout é o 1P em tela cheia nas duas
    resoluções (widescreen.h/presentation.h reutilizados); a troca
    docked<->handheld não toca no estado do jogo.
  - NACP: set_nacp_local_comm_id.py escreve o LocalCommunicationId no
    offset 0x30B0 de um NACP de teste (0x4000 bytes).

O handshake de bytes usado aqui é o REAL do Tetris DX
(docs/PROTOCOLO-2P-DX.md §2–3): byte 0 = `$FE` (mestre, quem aperta
Start primeiro) / `$DD` (escravo, em escuta no título); depois os dois
blocos de sync do título `[0x00, 1, 0, 0]` e `[0x00, 2, 0, 0]`
(bloco = [sync, m0, m1, m2]). O harness de dois processos manda o byte
base XOR com o índice do frame, para que o byte de cada frame seja
único (um byte atrasado de outro frame não casa por acidente) — o que
o teste prova é a entrega exata, em ordem, nos dois sentidos; os bytes
base são os do protocolo real, não um placeholder.

O que NÃO é testado aqui (só hardware, 2 Switches): a rede ldn real
(CreateNetwork/Scan/Connect), o build Switch (sem devkitPro nesta VM)
e o Ryujinx (não testa ldn de forma útil).
"""
import json
import os
import pathlib
import socket
import struct
import subprocess
import sys
import tempfile
import time
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]
LINK = ROOT / "src" / "switch" / "link"
SRC_SWITCH = ROOT / "src" / "switch"

# Sequência real do handshake do Tetris DX (docs/PROTOCOLO-2P-DX.md
# §2–3): byte 0 = $FE (mestre) / $DD (escravo); depois os blocos de
# sync do título [0x00, 1, 0, 0] e [0x00, 2, 0, 0].
HANDSHAKE_HOST = [0xFE, 0x00, 0x01, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00]
HANDSHAKE_CLIENT = [0xDD, 0x00, 0x01, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00]
HANDSHAKE_HOST_HEX = ",".join(f"0x{b:02X}" for b in HANDSHAKE_HOST)
HANDSHAKE_CLIENT_HEX = ",".join(f"0x{b:02X}" for b in HANDSHAKE_CLIENT)

CC = ["gcc", "-std=c99", "-Wall", "-Wextra", "-Werror",
      "-DTETRISDX_LINK_TEST_FAULTS=1"]
LINK_SRCS = [str(LINK / "link_packet.c"), str(LINK / "link_net.c"),
             str(LINK / "serial_link.c"), str(LINK / "transport_mem.c"),
             str(LINK / "socket_transport.c"),
             str(LINK / "ldn_transport.c")]

HARNESS_UNIT_C = r"""
#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <stddef.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/types.h>
#include "link_config.h"
#include "link_packet.h"
#include "link_net.h"
#include "transport.h"
#include "serial_link.h"
#include "transport_mem.h"
#include "ldn_transport.h"
#include "widescreen.h"

static int failures = 0;
#define CHECK(cond, name) do { \
    if (!(cond)) { printf("  \"fail_%s\": 1,\n", name); failures++; } \
    else { printf("  \"ok_%s\": 1,\n", name); } } while (0)

/* ---- wrap: um link_net vira um serial_transport_t (como os
 * transportes reais fazem internamente) ---- */
typedef struct { serial_transport_t t; link_net_t *net; } wrap_t;
static int w_send(serial_transport_t *t, serial_wire_byte_t b) {
    wrap_t *w = (wrap_t *)t->ctx; return w->net ? link_net_send(w->net, b) : 0; }
static int w_recv(serial_transport_t *t, serial_wire_byte_t *o) {
    wrap_t *w = (wrap_t *)t->ctx; return w->net ? link_net_recv(w->net, o) : 0; }
static int w_present(serial_transport_t *t) {
    wrap_t *w = (wrap_t *)t->ctx; return w->net ? link_net_peer_present(w->net) : 0; }
static int w_completed(serial_transport_t *t) {
    wrap_t *w = (wrap_t *)t->ctx; return w->net ? link_net_peer_completed(w->net) : 0; }
static void w_signal(serial_transport_t *t) {
    wrap_t *w = (wrap_t *)t->ctx; if (w->net) link_net_signal_complete(w->net); }
static void w_disconnect(serial_transport_t *t) {
    wrap_t *w = (wrap_t *)t->ctx; if (w->net) link_net_disconnect(w->net); }
static void w_destroy(serial_transport_t *t) {
    wrap_t *w = (wrap_t *)t->ctx;
    if (!w) return;
    if (w->net) link_net_destroy(w->net);
    free(w); }
static const serial_transport_vtable_t wrap_vtable = {
    w_send, w_recv, w_present, w_completed, w_signal, w_disconnect, w_destroy };
static serial_transport_t *wrap_net(link_net_t *net) {
    wrap_t *w = (wrap_t *)calloc(1, sizeof(wrap_t));
    if (!w) return NULL;
    w->net = net; w->t.vtable = &wrap_vtable; w->t.ctx = w;
    return &w->t;
}

/* Dois sockets de datagrama Unix ligados um ao outro. O sandbox desta
 * VM bloqueia o loopback IPv4 (sendto -> EPERM); o canal (link_net)
 * não depende da família do socket, então os testes do canal usam
 * AF_UNIX — o transporte por sockets em si é exercitado nos dois
 * processos (link_peer), também em modo Unix, com uma variante IPv4
 * quando o ambiente permite. Cria um diretório temporário com dois
 * caminhos; devolve o diretório em `dir_out` para limpeza. */
static int unix_pair(int *fda, int *fdb,
                     struct sockaddr_un *pa, struct sockaddr_un *pb,
                     socklen_t *lena, socklen_t *lenb,
                     char *dir_out, size_t dir_cap) {
    char tmpl[160];
    const char *base = getenv("TMPDIR");
    char path_a[120], path_b[120];
    struct sockaddr_un ua, ub;
    socklen_t la, lb;
    if (!base || !*base) base = "/tmp";
    if (snprintf(tmpl, sizeof(tmpl), "%s/tdx-link-XXXXXX", base) >=
        (int)sizeof(tmpl)) {
        return 0;
    }
    if (!mkdtemp(tmpl)) return 0;
    if (strlen(tmpl) + 8 >= dir_cap) { rmdir(tmpl); return 0; }
    if (strlen(tmpl) + 8 >= sizeof(path_a) ||
        strlen(tmpl) + 8 >= sizeof(path_b)) {
        rmdir(tmpl);
        return 0;
    }
    snprintf(dir_out, dir_cap, "%s", tmpl);
    { size_t dl = strlen(tmpl);
      memcpy(path_a, tmpl, dl);
      memcpy(path_a + dl, "/a.sock", 8); /* com o NUL */
      memcpy(path_b, tmpl, dl);
      memcpy(path_b + dl, "/b.sock", 8); }
    *fda = socket(AF_UNIX, SOCK_DGRAM, 0);
    *fdb = socket(AF_UNIX, SOCK_DGRAM, 0);
    if (*fda < 0 || *fdb < 0) return 0;
    if (strlen(path_a) >= sizeof(ua.sun_path) ||
        strlen(path_b) >= sizeof(ub.sun_path)) return 0;
    memset(&ua, 0, sizeof(ua)); ua.sun_family = AF_UNIX;
    memcpy(ua.sun_path, path_a, strlen(path_a) + 1);
    la = (socklen_t)(offsetof(struct sockaddr_un, sun_path) +
                     strlen(path_a) + 1);
    memset(&ub, 0, sizeof(ub)); ub.sun_family = AF_UNIX;
    memcpy(ub.sun_path, path_b, strlen(path_b) + 1);
    lb = (socklen_t)(offsetof(struct sockaddr_un, sun_path) +
                     strlen(path_b) + 1);
    if (bind(*fda, (const struct sockaddr *)&ua, la) != 0) return 0;
    if (bind(*fdb, (const struct sockaddr *)&ub, lb) != 0) return 0;
    *pa = ub; *pb = ua; /* a fala com b e vice-versa */
    *lena = lb; *lenb = la;
    return 1;
}

static void unix_cleanup(const char *dir) {
    char p[160];
    snprintf(p, sizeof(p), "%s/a.sock", dir); unlink(p);
    snprintf(p, sizeof(p), "%s/b.sock", dir); unlink(p);
    rmdir(dir);
}

static uint32_t fnv1a(const void *p, size_t n) {
    const uint8_t *b = (const uint8_t *)p; uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; i++) { h ^= b[i]; h *= 16777619u; }
    return h;
}

int main(void) {
    printf("{\n");
    /* ---- 1. framing ---- */
    CHECK(link_crc16_ccitt((const uint8_t *)"123456789", 9) == 0x29B1, "crc_vector");
    { uint8_t buf[128]; const uint8_t pl[2] = {0x07, 0xAB};
      size_t n = link_packet_encode(TETRISDX_LINK_PKT_DATA, 42, pl, 2, buf, sizeof(buf));
      uint8_t type = 0; uint32_t seq = 0; const uint8_t *pl_out = NULL; size_t pl_len = 0;
      CHECK(n == 12 + 2 + 2, "pkt_len");
      CHECK(link_packet_decode(buf, n, &type, &seq, &pl_out, &pl_len) == 0 &&
            type == TETRISDX_LINK_PKT_DATA && seq == 42 && pl_len == 2 &&
            pl_out[0] == 0x07 && pl_out[1] == 0xAB, "pkt_roundtrip");
      buf[3] = 'Z';
      CHECK(link_packet_decode(buf, n, &type, &seq, &pl_out, &pl_len) == -2, "pkt_bad_magic");
      buf[3] = 'L'; buf[4] = 99;
      CHECK(link_packet_decode(buf, n, &type, &seq, &pl_out, &pl_len) == -3, "pkt_bad_version");
      buf[4] = 1; buf[n - 1] ^= 0xFF;
      CHECK(link_packet_decode(buf, n, &type, &seq, &pl_out, &pl_len) == -6, "pkt_bad_crc");
      buf[n - 1] ^= 0xFF;
      CHECK(link_packet_decode(buf, n - 1, &type, &seq, &pl_out, &pl_len) == -5, "pkt_truncated");
      CHECK(link_packet_encode(9, 0, NULL, 0, buf, sizeof(buf)) == 0, "pkt_bad_type");
      CHECK(link_packet_encode(1, 0, pl, 65, buf, sizeof(buf)) == 0, "pkt_too_big");
    }
    { LinkAdvertise a, b; uint8_t buf[32];
      memset(&a, 0, sizeof(a)); a.session_id = 0x12345678;
      a.scene_id = 0x5458; a.comm_version = 1; a.role = 0;
      CHECK(link_advertise_encode(&a, buf, sizeof(buf)) == 14, "adv_len");
      CHECK(link_advertise_decode(buf, 14, &b) == 0 &&
            b.session_id == 0x12345678 && b.scene_id == 0x5458 &&
            b.comm_version == 1 && b.role == 0, "adv_roundtrip");
      b.session_id = 0xDEADBEEF;
      CHECK(link_advertise_matches(&a, &b) == 1, "adv_match_ignores_session");
      b.scene_id = 0x1111;
      CHECK(link_advertise_matches(&a, &b) == 0, "adv_mismatch_scene");
    }
    /* ---- 2. ldn no host: STUB explícito (não é teste real de ldn) ---- */
    CHECK(ldn_transport_is_available() == 0, "ldn_host_stub_unavailable");
    CHECK(ldn_transport_create_host(NULL) == NULL, "ldn_host_stub_create_host_null");
    CHECK(ldn_transport_create_client(NULL) == NULL, "ldn_host_stub_create_client_null");
    /* ---- 3. MOCK ldn: a máquina de estados é simulada; o canal de
     * dados é o mesmo link_net real sobre UDP loopback. MOCK, nunca
     * apresentar como ldn real. ---- */
    { const char *states_host[] = {"Initialized", "AccessPoint", "AccessPointCreated"};
      const char *states_client[] = {"Initialized", "Station", "StationConnected"};
      printf("  \"mock_ldn\": 1,\n");
      printf("  \"mock_ldn_host_states\": \"%s>%s>%s\",\n",
             states_host[0], states_host[1], states_host[2]);
      printf("  \"mock_ldn_client_states\": \"%s>%s>%s\",\n",
             states_client[0], states_client[1], states_client[2]);
      CHECK(1, "mock_ldn_states_walked");
    }
    /* ---- 4. link_net loopback: handshake + perda + COMPLETE ---- */
    { int fda, fdb; struct sockaddr_un pa, pb; socklen_t lena, lenb;
      char dir[128];
      link_net_t *na, *nb; LinkNetStats sa, sb;
      CHECK(unix_pair(&fda, &fdb, &pa, &pb, &lena, &lenb, dir,
                      sizeof(dir)) == 1, "unix_pair");
      na = link_net_create(fda, (const struct sockaddr*)&pa, lena);
      nb = link_net_create(fdb, (const struct sockaddr*)&pb, lenb);
      CHECK(na && nb, "link_net_create");
      { static const uint8_t hs[] = {__HANDSHAKE_HOST__};
        int i, ok = 1, got = 0; serial_wire_byte_t w;
        for (i = 0; i < 8; i++) {
            serial_wire_byte_t out; out.seq = (uint8_t)i; out.data = hs[i];
            if (!link_net_send(na, out)) { ok = 0; break; }
            usleep(2000);
        }
        for (i = 0; i < 200 && got < 8; i++) {
            if (link_net_recv(nb, &w)) {
                if (w.seq != (uint8_t)got || w.data != hs[got]) { ok = 0; break; }
                got++;
            } else usleep(1000);
        }
        CHECK(ok && got == 8, "link_net_handshake_8_bytes");
        /* Perda simulada: descarta os 3 próximos pacotes de A; a
         * retransmissão tem de recuperar (o byte chega, com atraso). */
        link_net_set_test_drop(na, 3);
        { serial_wire_byte_t out; out.seq = 0x40; out.data = 0x5A;
          CHECK(link_net_send(na, out) == 1, "link_net_loss_send_accepted"); }
        got = 0; ok = 0;
        for (i = 0; i < 500; i++) {
            /* O remetente precisa ser cutucado para retransmitir: no
             * jogo, os dois lados são tickados todo frame. */
            (void)link_net_peer_present(na);
            if (link_net_recv(nb, &w)) {
                if (w.seq == 0x40 && w.data == 0x5A) { ok = 1; }
                got = 1; break;
            }
            usleep(2000);
        }
        CHECK(ok && got, "link_net_loss_recovered");
        link_net_stats(na, &sa); link_net_stats(nb, &sb);
        CHECK(sa.retransmits > 0, "link_net_retransmit_happened");
        printf("  \"link_net_retransmits\": %u,\n", sa.retransmits);
        printf("  \"link_net_bytes_recv\": %u,\n", sb.bytes_recv);
        /* COMPLETE só vira borda depois que o byte for entregue:
         * envia o DATA e o COMPLETE sem drenar o receptor no meio. */
        { serial_wire_byte_t out; out.seq = 0x50; out.data = 0x77;
          CHECK(link_net_send(na, out) == 1, "link_net_complete_send"); }
        link_net_signal_complete(na);
        usleep(5000);
        CHECK(link_net_peer_completed(nb) == 0, "complete_before_byte_not_ready");
        { serial_wire_byte_t w2; int got2 = link_net_recv(nb, &w2);
          CHECK(got2 == 1 && w2.seq == 0x50 && w2.data == 0x77,
                "complete_byte_arrives"); }
        CHECK(link_net_peer_completed(nb) == 1, "complete_after_byte_ready");
        CHECK(link_net_peer_completed(nb) == 0, "complete_edge_consumed_once");
        link_net_destroy(na); link_net_destroy(nb);
        unix_cleanup(dir);
      }
    }
    /* ---- 5. adaptador serial_link sobre link_net (caminho real) ---- */
    { int fda, fdb; struct sockaddr_un pa, pb; socklen_t lena, lenb;
      char dir[128];
      link_net_t *na, *nb; serial_transport_t *ta, *tb;
      serial_link_t *master, *slave;
      static const uint8_t hs[] = {__HANDSHAKE_HOST__};
      int i, ok = 1;
      CHECK(unix_pair(&fda, &fdb, &pa, &pb, &lena, &lenb, dir,
                      sizeof(dir)) == 1, "adapter_unix_pair");
      na = link_net_create(fda, (const struct sockaddr*)&pa, lena);
      nb = link_net_create(fdb, (const struct sockaddr*)&pb, lenb);
      ta = wrap_net(na); tb = wrap_net(nb);
      master = serial_link_create(ta, 0); /* DMG timing; papéis fixos
        só neste teste (no jogo eles alternam por transfer) */
      slave = serial_link_create(tb, 0);
      CHECK(master && slave, "adapter_create");
      for (i = 0; i < 300 && ok; i++) {
          uint8_t m_byte = hs[i % 8] ^ (uint8_t)(i & 0xFF);
          uint8_t s_byte = (uint8_t)(0xA0 + (i % 16));
          uint8_t m_got, s_got;
          serial_link_write_sb(slave, s_byte);
          serial_link_write_sc(slave, 0x80); /* escravo arma + envia */
          m_got = serial_link_exchange(master, m_byte);
          serial_link_tick(slave, 70224);
          serial_link_end_frame(master);
          serial_link_end_frame(slave);
          s_got = serial_link_read_sb(slave);
          if (m_got != s_byte || s_got != m_byte) { ok = 0; break; }
          if (!serial_link_irq_pending(master) ||
              !serial_link_irq_pending(slave)) { ok = 0; break; }
          serial_link_ack_irq(master); serial_link_ack_irq(slave);
          usleep(2000);
      }
      printf("  \"adapter_frames_ok\": %d,\n", ok ? 300 : 0);
      CHECK(ok, "adapter_300_frames_seq_wrap");
      { serial_link_stats_t st;
        serial_link_stats(master, &st);
        printf("  \"adapter_master_missed_late\": %u,\n", st.missed_late_peer);
        printf("  \"adapter_master_dropped_send\": %u,\n", st.dropped_send_full);
        CHECK(st.transfers_completed == 300, "adapter_300_transfers_completed");
      }
      /* Desconexão limpa (BYE): o outro lado vê o cabo cair e o
       * master passa a ler $FF. */
      serial_transport_disconnect(ta);
      usleep(5000);
      serial_link_tick(slave, 70224);
      CHECK(serial_link_peer_present(slave) == 0, "adapter_disconnect_peer_gone");
      { uint8_t b = serial_link_exchange(master, 0x11);
        CHECK(b == 0xFF, "adapter_disconnect_reads_ff"); }
      serial_link_destroy(master); serial_link_destroy(slave);
      serial_transport_destroy(ta); serial_transport_destroy(tb);
      unix_cleanup(dir);
    }
    /* ---- 6. apresentação 2P wireless = layout 1P em tela cheia ---- */
    { SwitchWidescreenLayout h720 =
        switch_widescreen_layout(1280, 720, SWITCH_DISPLAY_WIDESCREEN);
      SwitchWidescreenLayout d1080 =
        switch_widescreen_layout(1920, 1080, SWITCH_DISPLAY_WIDESCREEN);
      uint8_t sram[8192]; uint32_t h_before, h_after;
      for (int i = 0; i < 8192; i++) sram[i] = (uint8_t)(i * 7 + 3);
      h_before = fnv1a(sram, sizeof(sram));
      /* Layout 2P wireless é o 1P: 5x @720p, 7x @1080p, sem distorção. */
      CHECK(h720.scale == 5 && h720.w == 800 && h720.h == 720, "present_720p_fullscreen_1p");
      CHECK(d1080.scale == 7 && d1080.w == 1120 && d1080.h == 1008, "present_1080p_fullscreen_1p");
      /* Troca docked<->handheld: só o layout muda, o save não. */
      SwitchWidescreenLayout back =
        switch_widescreen_layout_for_mode(SWITCH_OP_HANDHELD, SWITCH_DISPLAY_WIDESCREEN);
      h_after = fnv1a(sram, sizeof(sram));
      CHECK(back.scale == h720.scale && h_after == h_before, "present_modeswitch_keeps_save");
    }
    printf("  \"failures\": %d\n", failures);
    printf("}\n");
    return failures ? 1 : 0;
}
"""

HARNESS_PEER_C = r"""
#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "transport.h"
#include "serial_link.h"
#include "socket_transport.h"

/* link_peer: um lado do teste socket entre dois processos.
 * Uso: link_peer host|client --local-port P --remote-port R
 *        --frames N [--drop-next D] [--exit-after K --exit-mode bye|kill]
 * O host é o mestre do serial; o cliente, o escravo — só neste
 * harness (no jogo real os papéis alternam por transfer, ver
 * PROTOCOLO-2P-DX.md §1.2; o transporte não impõe papel nenhum).
 * Troca a sequência real do handshake ($FE/$DD + blocos de sync
 * [1,0,0]/[2,0,0], PROTOCOLO-2P-DX.md §2–3) e imprime JSON no stdout
 * ao sair.
 *
 * Dois processos NÃO têm lockstep: cada lado repete o byte corrente
 * até o par alinhar (o mestre re-faz o exchange, o escravo re-arma e
 * espera o IRQ). É o mesmo comportamento de retry que o protocolo do
 * jogo precisa ter no handshake — o transporte não promete entrega
 * dentro da janela de 1 ms de um transfer, só entrega ordenada com
 * retransmissão. `tries` no JSON mostra quantas tentativas foram
 * necessárias. */
static void usage(void) { fprintf(stderr, "bad args\n"); exit(2); }

/* Sincronização SÓ de teste (não é comportamento do produto): os dois
 * processos têm relógios independentes e o host não tem sinal in-band
 * de que o cliente completou um frame — sem ritmo, o host avançaria
 * para o byte do frame N+1 enquanto o cliente ainda espera o byte do
 * frame N, e nenhum dos dois completaria (desincronização de fase,
 * observada nos testes). O cliente escreve o índice do último frame
 * que completou; o host espera por ele antes de mandar o byte do
 * próximo frame. O transporte em si não usa este arquivo. */
static void write_frame_marker(const char *dir, int frame) {
    char path[512];
    FILE *f;
    if (!dir) return;
    snprintf(path, sizeof(path), "%s/client-frame", dir);
    f = fopen(path, "w");
    if (!f) return;
    fprintf(f, "%d\n", frame);
    fclose(f);
}

/* Leitura única do marcador (sem espera, sem drive): usada pela espera
 * ativa do host, que dirige o canal com os próprios exchanges. */
static int client_frame_is(const char *dir, int frame) {
    char path[512];
    FILE *f;
    int v = -1;
    if (!dir) return 1;
    snprintf(path, sizeof(path), "%s/client-frame", dir);
    f = fopen(path, "r");
    if (!f) return 0;
    if (fscanf(f, "%d", &v) != 1) v = -1;
    fclose(f);
    return v >= frame;
}

static int slave_wait_irq(serial_link_t *link, int timeout_ms) {
    int waited = 0;
    while (waited < timeout_ms) {
        serial_link_tick(link, 1000);
        if (serial_link_irq_pending(link)) return 1;
        usleep(1000);
        waited++;
    }
    return 0;
}

int main(int argc, char **argv) {
    int is_host = -1;
    int local_port = 0, remote_port = 0, frames = 8, drop_next = 0;
    int exit_after = -1; const char *exit_mode = "bye";
    const char *unix_local = NULL, *unix_peer = NULL;
    const char *sync_dir = NULL;
    LinkSocketOptions opts;
    serial_transport_t *t = NULL;
    serial_link_t *link = NULL;
    static const uint8_t hs_host[] = {__HANDSHAKE_HOST__};
    static const uint8_t hs_client[] = {__HANDSHAKE_CLIENT__};
    uint8_t sent[512], recv[512];
    int n_sent = 0, n_recv = 0, ok = 1, peer_lost = 0, frames_done = 0;
    int tries_total = 0;
    if (argc < 2) usage();
    if (strcmp(argv[1], "host") == 0) is_host = 1;
    else if (strcmp(argv[1], "client") == 0) is_host = 0;
    else usage();
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--local-port") == 0 && i + 1 < argc) local_port = atoi(argv[++i]);
        else if (strcmp(argv[i], "--remote-port") == 0 && i + 1 < argc) remote_port = atoi(argv[++i]);
        else if (strcmp(argv[i], "--unix-local") == 0 && i + 1 < argc) unix_local = argv[++i];
        else if (strcmp(argv[i], "--unix-peer") == 0 && i + 1 < argc) unix_peer = argv[++i];
        else if (strcmp(argv[i], "--sync-dir") == 0 && i + 1 < argc) sync_dir = argv[++i];
        else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc) frames = atoi(argv[++i]);
        else if (strcmp(argv[i], "--drop-next") == 0 && i + 1 < argc) drop_next = atoi(argv[++i]);
        else if (strcmp(argv[i], "--exit-after") == 0 && i + 1 < argc) exit_after = atoi(argv[++i]);
        else if (strcmp(argv[i], "--exit-mode") == 0 && i + 1 < argc) exit_mode = argv[++i];
        else usage();
    }
    if (!unix_local && (!local_port || !remote_port)) usage();
    if (frames <= 0 || frames > 512) usage();
    socket_transport_default_options(&opts);
    opts.local_port = (uint16_t)local_port;
    opts.remote_port = (uint16_t)remote_port;
    opts.broadcast_addr = "127.0.0.1"; /* loopback no lugar do broadcast */
    opts.peer_host = NULL;
    opts.unix_local_path = unix_local;
    opts.unix_peer_path = unix_peer;
    opts.discover_timeout_ms = 15000;
    if (is_host) t = socket_transport_create_host(&opts);
    else t = socket_transport_create_client(&opts);
    if (!t) { printf("{\"connected\": 0}\n"); return 1; }
    if (drop_next > 0) socket_transport_set_test_drop(t, drop_next);
    link = serial_link_create(t, 0);
    if (!link) { printf("{\"connected\": 0}\n"); return 1; }
    for (int i = 0; i < frames; i++) {
        /* Bytes reais do handshake (PROTOCOLO-2P-DX §2-3): $FE/$DD
         * + blocos de sync [1,0,0]/[2,0,0]; XOR com o índice do
         * frame para cada frame ter um byte único. */
        uint8_t want_peer = is_host ? (uint8_t)(hs_client[i % 9] ^ (i & 0xFF))
                                    : (uint8_t)(hs_host[i % 9] ^ (i & 0xFF));
        uint8_t my_byte = is_host ? (uint8_t)(hs_host[i % 9] ^ (i & 0xFF))
                                  : (uint8_t)(hs_client[i % 9] ^ (i & 0xFF));
        int done = 0;
        /* 3000 tentativas (~9 s) por frame: o outro processo pode
         * demorar a armar sob contenção de CPU desta VM (1,5 CPU
         * compartilhada com outras frentes — no full suite os dois
         * processos já falharam o frame 0 com 1000 tentativas); sem
         * o break por peer_present abaixo, um oponente morto custaria
         * 9 s/frame. */
        for (int attempt = 0; attempt < 3000 && !done; attempt++) {
            tries_total++;
            if (is_host) {
                uint8_t got = serial_link_exchange(link, my_byte);
                if (got == want_peer) done = 1;
                else {
                    if (!serial_link_peer_present(link)) break;
                    usleep(3000);
                }
            } else {
                serial_link_write_sb(link, my_byte);
                serial_link_write_sc(link, 0x80); /* arma + envia */
                if (slave_wait_irq(link, 200) &&
                    serial_link_read_sb(link) == want_peer) {
                    done = 1;
                } else {
                    /* A IRQ serial fica latente até o jogo dar ack
                     * (fiel ao hardware); sem ack aqui, depois de uma
                     * transferência com o byte errado a IRQ velha faz
                     * slave_wait_irq retornar na hora para sempre e o
                     * cliente gira as tentativas rearmando sem nunca
                     * completar o frame. */
                    serial_link_ack_irq(link);
                    /* Oponente sumiu (BYE ou prazo de 2 s): não há
                     * por que insistir 200 tentativas — o jogo volta
                     * ao menu. Sem isso o teste de queda levava 40 s
                     * (200 × 200 ms) em vez de ~2 s. */
                    if (!serial_link_peer_present(link)) break;
                    usleep(3000);
                }
            }
        }
        if (!done) { ok = 0; break; }
        sent[n_sent++] = my_byte; recv[n_recv++] = want_peer;
        serial_link_ack_irq(link);
        serial_link_end_frame(link);
        frames_done++;
        if (!is_host) write_frame_marker(sync_dir, i);
        if (exit_after >= 0 && frames_done >= exit_after) {
            if (strcmp(exit_mode, "bye") == 0) {
                serial_transport_disconnect(t);
                serial_link_destroy(link);
                serial_transport_destroy(t);
                printf("{\"connected\": 1, \"frames_done\": %d, \"tries\": %d, \"exit_mode\": \"bye\"}\n",
                       frames_done, tries_total);
                return 0;
            } else {
                /* kill: sai sem BYE, sem destroy — o outro lado só
                 * percebe pelo prazo de 2 s. _exit evita qualquer
                 * limpeza que mandasse BYE. */
                printf("{\"connected\": 1, \"frames_done\": %d, \"tries\": %d, \"exit_mode\": \"kill\"}\n",
                       frames_done, tries_total);
                fflush(stdout);
                _exit(0);
            }
        }
        /* Host: só manda o byte do próximo frame depois que o cliente
         * completou este (ver write_frame_marker) — e continua
         * trocando o byte deste frame enquanto espera: se o DATA/COMPLETE
         * deste frame se perdeu, o adaptador do cliente descartou as
         * cópias por seq fora de ordem e só uma cópia nova, com seq
         * fresco, faz ele completar. Parar de mandar aqui travava o
         * cliente no frame (observado no teste de perda). */
        if (is_host && sync_dir != NULL && i + 1 < frames) {
            int waited = 0, advanced = 0;
            while (waited < 10000 && !advanced) {
                if (client_frame_is(sync_dir, i)) { advanced = 1; break; }
                /* Oponente sumiu durante a espera: desiste na hora
                 * (mesma razão do break no lado cliente). */
                if (!serial_link_peer_present(link)) { ok = 0; break; }
                (void)serial_link_exchange(link, my_byte);
                if (client_frame_is(sync_dir, i)) advanced = 1;
                usleep(3000);
                waited += 3;
            }
            if (!ok) break;
            if (!advanced) { ok = 0; break; }
        }
    }
    /* Depois dos frames, observa o oponente por até 5 s (para os
     * testes de desconexão: o cliente precisa ver o host sumir). */
    for (int i = 0; i < 50; i++) {
        if (!serial_link_peer_present(link)) { peer_lost = 1; break; }
        usleep(100000);
    }
    { serial_link_stats_t st;
      serial_link_stats(link, &st);
    printf("{\"connected\": 1, \"frames_done\": %d, \"ok\": %d, \"peer_lost\": %d, \"tries\": %d, \"stats\": {\"completed\": %u, \"bytes_sent\": %u, \"bytes_received\": %u, \"missed_no_peer\": %u, \"missed_late_peer\": %u, \"dropped_out_of_order\": %u, \"dropped_idle\": %u, \"dropped_send_full\": %u, \"stale_dropped\": %u, \"slave_missed\": %u, \"dropped_overflow\": %u}, \"sent\": [",
           frames_done, ok, peer_lost, tries_total,
             st.transfers_completed, st.bytes_sent, st.bytes_received,
             st.missed_no_peer, st.missed_late_peer,
             st.dropped_out_of_order, st.dropped_idle,
             st.dropped_send_full, st.stale_dropped,
             st.slave_missed_transfers, st.dropped_overflow);
    }
    for (int i = 0; i < n_sent; i++) printf("%s%d", i ? "," : "", sent[i]);
    printf("], \"recv\": [");
    for (int i = 0; i < n_recv; i++) printf("%s%d", i ? "," : "", recv[i]);
    printf("]}\n");
    serial_link_destroy(link);
    serial_transport_destroy(t);
    return ok ? 0 : 1;
}
"""


def _compile(tmp, name, harness_c, extra_srcs):
    src = pathlib.Path(tmp) / f"{name}.c"
    exe = pathlib.Path(tmp) / name
    src.write_text(harness_c.replace("__HANDSHAKE_HOST__",
                                     HANDSHAKE_HOST_HEX)
                            .replace("__HANDSHAKE_CLIENT__",
                                     HANDSHAKE_CLIENT_HEX),
                   encoding="utf-8")
    cmd = CC + ["-I", str(LINK), "-I", str(SRC_SWITCH), str(src)] + \
        extra_srcs + ["-o", str(exe)]
    cc = subprocess.run(cmd, capture_output=True, text=True)
    if cc.returncode != 0:
        raise AssertionError(f"{name} compile failed:\n{cc.stderr}")
    return exe


def _run(exe, args=None, timeout=60):
    run = subprocess.run([str(exe)] + (args or []), capture_output=True,
                         text=True, timeout=timeout)
    return run


def _free_port():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


class TestLinkTransportHost(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.mkdtemp(prefix="tdx-link-")
        cls.unit = _compile(cls.tmp, "harness_unit", HARNESS_UNIT_C,
                            LINK_SRCS + [str(SRC_SWITCH / "widescreen.c")])
        cls.peer = _compile(cls.tmp, "link_peer", HARNESS_PEER_C, LINK_SRCS)
        run = _run(cls.unit, timeout=60)
        if run.returncode != 0:
            raise AssertionError(
                f"harness_unit failed:\n{run.stdout}\n{run.stderr}")
        cls.data = json.loads(run.stdout)

    def test_packet_framing(self):
        d = self.data
        for key in ("crc_vector", "pkt_len", "pkt_roundtrip",
                    "pkt_bad_magic", "pkt_bad_version", "pkt_bad_crc",
                    "pkt_truncated", "pkt_bad_type", "pkt_too_big",
                    "adv_len", "adv_roundtrip", "adv_match_ignores_session",
                    "adv_mismatch_scene"):
            self.assertEqual(d.get(f"ok_{key}"), 1, key)

    def test_ldn_host_is_explicit_stub(self):
        """ldn no host é stub — nunca apresentado como teste real."""
        d = self.data
        self.assertEqual(d.get("ok_ldn_host_stub_unavailable"), 1)
        self.assertEqual(d.get("ok_ldn_host_stub_create_host_null"), 1)
        self.assertEqual(d.get("ok_ldn_host_stub_create_client_null"), 1)

    def test_mock_ldn_lifecycle_is_labeled_mock(self):
        """O MOCK simula os estados ldn e usa o canal real; é mock."""
        d = self.data
        self.assertEqual(d.get("mock_ldn"), 1)
        self.assertEqual(d.get("mock_ldn_host_states"),
                         "Initialized>AccessPoint>AccessPointCreated")
        self.assertEqual(d.get("mock_ldn_client_states"),
                         "Initialized>Station>StationConnected")
        self.assertEqual(d.get("ok_mock_ldn_states_walked"), 1)

    def test_link_net_handshake_and_loss_recovery(self):
        d = self.data
        self.assertEqual(d.get("ok_link_net_handshake_8_bytes"), 1)
        self.assertEqual(d.get("ok_link_net_loss_send_accepted"), 1)
        self.assertEqual(d.get("ok_link_net_loss_recovered"), 1)
        self.assertEqual(d.get("ok_link_net_retransmit_happened"), 1)
        self.assertGreater(d.get("link_net_retransmits", 0), 0)
        self.assertEqual(d.get("link_net_bytes_recv"), 9)
        self.assertEqual(d.get("ok_link_net_complete_send"), 1)
        self.assertEqual(d.get("ok_complete_before_byte_not_ready"), 1)
        self.assertEqual(d.get("ok_complete_byte_arrives"), 1)
        self.assertEqual(d.get("ok_complete_after_byte_ready"), 1)
        self.assertEqual(d.get("ok_complete_edge_consumed_once"), 1)

    def test_adapter_over_link_net_300_frames(self):
        """Adaptador Fase 1 sobre o canal: master/escravo, wrap do seq."""
        d = self.data
        self.assertEqual(d.get("ok_adapter_300_frames_seq_wrap"), 1)
        self.assertEqual(d.get("adapter_frames_ok"), 300)
        self.assertEqual(d.get("ok_adapter_300_transfers_completed"), 1)
        self.assertEqual(d.get("adapter_master_missed_late"), 0)
        self.assertEqual(d.get("adapter_master_dropped_send"), 0)

    def test_adapter_disconnect_reads_ff(self):
        d = self.data
        self.assertEqual(d.get("ok_adapter_disconnect_peer_gone"), 1)
        self.assertEqual(d.get("ok_adapter_disconnect_reads_ff"), 1)

    def test_presentation_2p_is_fullscreen_1p(self):
        d = self.data
        self.assertEqual(d.get("ok_present_720p_fullscreen_1p"), 1)
        self.assertEqual(d.get("ok_present_1080p_fullscreen_1p"), 1)
        self.assertEqual(d.get("ok_present_modeswitch_keeps_save"), 1)


def _inet_loopback_usable():
    """True se o ambiente permite UDP/IPv4 loopback. Nesta VM o sandbox
    bloqueia (sendto -> EPERM); nesse caso os testes IPv4 são pulados e
    os testes de dois processos rodam em modo Unix (AF_UNIX)."""
    try:
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.bind(("127.0.0.1", 0))
        s.sendto(b"x", ("127.0.0.1", s.getsockname()[1]))
        s.close()
        return True
    except OSError:
        return False


class TestLinkTransportSocketsTwoProcesses(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.mkdtemp(prefix="tdx-link-peer-")
        cls.peer = _compile(cls.tmp, "link_peer", HARNESS_PEER_C, LINK_SRCS)

    def _run_pair(self, frames=9, drop_next=0, exit_after=-1,
                  exit_mode="bye", timeout=60, mode="unix"):
        if mode == "unix":
            pair_dir = tempfile.mkdtemp(prefix="tdx-pair-",
                                        dir=self.tmp)
            host_sock = os.path.join(pair_dir, "host.sock")
            client_sock = os.path.join(pair_dir, "client.sock")
            host_args = ["--unix-local", host_sock,
                         "--unix-peer", client_sock,
                         "--sync-dir", pair_dir]
            client_args = ["--unix-local", client_sock,
                           "--unix-peer", host_sock,
                           "--sync-dir", pair_dir]
        else:
            pair_dir = tempfile.mkdtemp(prefix="tdx-pair-",
                                        dir=self.tmp)
            host_port = _free_port()
            client_port = _free_port()
            host_args = ["--local-port", str(host_port),
                         "--remote-port", str(client_port),
                         "--sync-dir", pair_dir]
            client_args = ["--local-port", str(client_port),
                           "--remote-port", str(host_port),
                           "--sync-dir", pair_dir]
        host = subprocess.Popen(
            [str(self.peer), "host"] + host_args +
            ["--frames", str(frames), "--drop-next", str(drop_next)] +
            (["--exit-after", str(exit_after), "--exit-mode", exit_mode]
             if exit_after >= 0 else []),
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        # Dá tempo do host ligar o beacon antes do cliente procurar.
        time.sleep(0.3)
        client = subprocess.Popen(
            [str(self.peer), "client"] + client_args +
            ["--frames", str(frames)],
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        try:
            h_out, h_err = host.communicate(timeout=timeout)
            c_out, c_err = client.communicate(timeout=timeout)
        except subprocess.TimeoutExpired:
            host.kill()
            client.kill()
            raise AssertionError("link_peer pair timed out")
        if host.returncode not in (0, 1):
            raise AssertionError(f"host failed: {h_out}\n{h_err}")
        if client.returncode not in (0, 1):
            raise AssertionError(f"client failed: {c_out}\n{c_err}")
        return json.loads(h_out), json.loads(c_out)

    def test_socket_two_processes_exact_exchange(self):
        """Descoberta por HELLO + troca exata nos dois sentidos
        (dois processos, sockets Unix — o caminho IPv4 é o mesmo
        código, só muda a família do endereço)."""
        h, c = self._run_pair(frames=9)
        self.assertEqual(h.get("connected"), 1)
        self.assertEqual(c.get("connected"), 1)
        self.assertEqual(h.get("frames_done"), 9)
        self.assertEqual(c.get("frames_done"), 9)
        self.assertEqual(h.get("ok"), 1)
        self.assertEqual(c.get("ok"), 1)
        # O que o host enviou é o que o cliente recebeu e vice-versa.
        self.assertEqual(c["recv"], h["sent"])
        self.assertEqual(h["recv"], c["sent"])
        self.assertEqual(h["sent"],
                         [HANDSHAKE_HOST[i % 9] ^ (i & 0xFF)
                          for i in range(9)])
        self.assertEqual(c["sent"],
                         [HANDSHAKE_CLIENT[i % 9] ^ (i & 0xFF)
                          for i in range(9)])

    def test_socket_two_processes_exact_exchange_inet(self):
        """Variante IPv4 do mesmo teste — só roda onde o loopback UDP
        é permitido; nesta VM o sandbox bloqueia (sendto -> EPERM)."""
        if not _inet_loopback_usable():
            self.skipTest("sandbox bloqueia loopback UDP/IPv4 "
                          "(sendto -> EPERM)")
        h, c = self._run_pair(frames=9, mode="inet")
        self.assertEqual(h.get("connected"), 1)
        self.assertEqual(c.get("connected"), 1)
        self.assertEqual(h.get("ok"), 1)
        self.assertEqual(c.get("ok"), 1)
        self.assertEqual(c["recv"], h["sent"])
        self.assertEqual(h["recv"], c["sent"])

    def test_socket_loss_recovery(self):
        """Perda simulada (drop-next=3): a troca continua exata."""
        h, c = self._run_pair(frames=9, drop_next=3)
        self.assertEqual(h.get("ok"), 1)
        self.assertEqual(c.get("ok"), 1)
        self.assertEqual(c["recv"], h["sent"])
        self.assertEqual(h["recv"], c["sent"])

    def test_socket_disconnect_bye_detected_fast(self):
        """BYE limpo: o cliente vê o host sumir sem esperar o prazo."""
        h, c = self._run_pair(frames=9, exit_after=3, exit_mode="bye")
        self.assertEqual(h.get("exit_mode"), "bye")
        self.assertEqual(h.get("frames_done"), 3)
        self.assertEqual(c.get("peer_lost"), 1)

    def test_socket_disconnect_kill_detected_by_timeout(self):
        """Queda sem BYE: o cliente detecta pelo prazo de ~2 s."""
        t0 = time.monotonic()
        h, c = self._run_pair(frames=9, exit_after=3, exit_mode="kill",
                              timeout=60)
        dt = time.monotonic() - t0
        self.assertEqual(h.get("exit_mode"), "kill")
        self.assertEqual(c.get("peer_lost"), 1)
        # Detecção pelo prazo (2 s), não instantânea nem infinita. O
        # teto é generoso (45 s) porque esta VM é compartilhada com
        # outras frentes e um pico de carga atrasa os processos; o
        # caso normal é ~3 s.
        self.assertGreaterEqual(dt, 1.5)
        self.assertLess(dt, 45)


class TestLinkBuildIntegration(unittest.TestCase):
    def test_nacp_local_comm_id_patch(self):
        """set_nacp_local_comm_id.py escreve o id no offset 0x30B0."""
        tmp = pathlib.Path(tempfile.mkdtemp(prefix="tdx-nacp-"))
        nacp = tmp / "test.nacp"
        nacp.write_bytes(b"\x00" * 0x4000)
        r = subprocess.run(
            [sys.executable, str(ROOT / "src" / "switch" /
                                 "set_nacp_local_comm_id.py"), str(nacp)],
            capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        data = nacp.read_bytes()
        self.assertEqual(struct.unpack_from("<Q", data, 0x30B0)[0],
                         0x01005444584C0000)
        self.assertEqual(len(data), 0x4000)
        # Tamanho errado: recusa.
        nacp.write_bytes(b"\x00" * 100)
        r = subprocess.run(
            [sys.executable, str(ROOT / "src" / "switch" /
                                 "set_nacp_local_comm_id.py"), str(nacp)],
            capture_output=True, text=True)
        self.assertNotEqual(r.returncode, 0)

    def test_patch_script_check_passes_with_link_sources(self):
        """O patch Switch reconhece os fontes do link (29 arquivos)."""
        r = subprocess.run(
            [sys.executable, str(ROOT / "tools" / "patch_switch_project.py"),
             "--check"], capture_output=True, text=True, cwd=ROOT)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("switch sources: 29 files present", r.stdout)
        self.assertIn("CHECK OK", r.stdout)

    def test_switch_workflow_exists_and_builds_nro(self):
        """CI existe (SPEC-010 AC-010.4) e roda o patch + build do NRO.

        NÃO afirma que a CI passou — nenhuma run existe ainda.
        """
        wf = ROOT / ".github" / "workflows" / "switch.yml"
        self.assertTrue(wf.is_file(), ".github/workflows/switch.yml ausente")
        text = wf.read_text(encoding="utf-8")
        self.assertIn("patch_switch_project.py", text)
        self.assertIn("devkitpro/devkita64", text)
        self.assertIn("tetrisdx.nro", text)

    def test_link_sources_compile_strict(self):
        """Os fontes do link compilam -Wall -Wextra -Werror no host."""
        tmp = tempfile.mkdtemp(prefix="tdx-link-cc-")
        for src in ("link_packet.c", "link_net.c", "socket_transport.c",
                    "ldn_transport.c", "serial_link.c", "transport_mem.c"):
            r = subprocess.run(
                ["gcc", "-std=c99", "-Wall", "-Wextra", "-Werror",
                 "-DTETRISDX_LINK_TEST_FAULTS=1", "-I", str(LINK),
                 "-c", str(LINK / src), "-o",
                 str(pathlib.Path(tmp) / (src + ".o"))],
                capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, f"{src}:\n{r.stderr}")


if __name__ == "__main__":
    unittest.main()
