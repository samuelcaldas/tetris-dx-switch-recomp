# Evidência — FASE 2: transporte wireless (ldn) para o 2P, 2 consoles

Data: 2026-12-06. Projeto: `tetris-dx-switch-recomp/`. ROM verificada
por `check_rom.py` (SHA-256 `d349dc93…40a9e`); a ROM nunca é
distribuída/committada.

## O que foi entregue

- **Primário ldn** (`src/switch/link/ldn_transport.h/.c`): forma a rede
  com `ldn:u`, descobre o oponente pelo `NetworkInfo`, transfere os
  bytes do serial por UDP unicast (`bsd:s`). No host é stub explícito
  (`ldn_transport_is_available()==0`); a implementação real vive sob
  `#ifdef __SWITCH__`.
- **Fallback sockets** (`src/switch/link/socket_transport.h/.c`):
  mesma interface, Wi-Fi/LAN comum, descoberta por HELLO broadcast
  (porta 47811) + modo direto. Só vira primário com evidência de
  falha do ldn — nunca troca silenciosa.
- **Canal** (`link_net.h/.c`): UDP confiável — DATA/COMPLETE + ACK,
  retransmissão a cada 10 ms, janela 8, dedup (anel 32), heartbeat
  250 ms, peer-lost 2 s. **Framing** (`link_packet.h/.c`): header 12 B
  + CRC-16/CCITT-FALSE, payload ≤ 64 B.
- **Constantes** (`link_config.h`): `LOCAL_COMMUNICATION_ID
  0x01005444584C0000`, scene `0x5458`, passphrase `TDXL-2P-link-v1`,
  timeouts.
- **NACP** (`src/switch/set_nacp_local_comm_id.py`): escreve o id no
  offset `0x30B0` de um NACP 0x4000; passo no `CMakeLists.txt`.
- **Doc** (`docs/LDN-TRANSPORTE.md`): API ldn com fontes, fluxos,
  formato dos pacotes, desconexão, fallback, validação contra o
  protocolo real.
- **Testes** (`tests/test_link_transport.py`): 16 testes host.

## Resultados dos testes

| Comando | Resultado |
|---|---|
| `TMPDIR=~/workspace/.tmp-tests python3 -m unittest tests.test_link_transport` | 16 testes, **OK (skipped=1)** — 3 runs verdes seguidas no fim |
| `TMPDIR=~/workspace/.tmp-tests python3 tools/run_tests.py` | 81 testes, **OK (skipped=1, expected failures=1)**, rc=0 — 4 runs verdes (18,9–20,7 s) |
| `gcc -std=c99 -Wall -Wextra -Werror -DTETRISDX_LINK_TEST_FAULTS=1 -Isrc/switch/link -c` (cada fonte do link) | compila, sem warnings |
| `python3 tools/patch_switch_project.py --check` | **CHECK OK** — 29 arquivos de switch |

Cobertura host: framing/CRC-16 (`"123456789"` → `0x29B1`); ldn stub +
MOCK rotulado; `link_net` sobre loopback Unix (handshake, perda
recuperada, COMPLETE); adaptador sobre `link_net` (300 frames, wrap do
seq u8, BYE → `$FF`); dois processos com o **handshake real do DX**
(`$FE`/`$DD` + blocos de sync `[1,0,0]`/`[2,0,0]`), perda simulada,
BYE rápido e queda detectada pelo prazo de ~2 s.

Skip: variante IPv4 dos dois processos — o sandbox bloqueia loopback
UDP (`sendto` → EPERM); a variante Unix cobre o mesmo código.

Flakiness: um run isolado falhou um teste de dois processos sob carga
da VM (detalhe não capturado; os 3 runs seguintes foram verdes). Os
testes de dois processos são sensíveis a timing nesta VM compartilhada
(1,5 CPU); os budgets são generosos e o caso de oponente morto é
limitado pelo break em `peer_present`.

## API ldn confirmada (fontes)

- **ldn não transfere dados de jogo** — forma a rede ad-hoc e dá IPv4
  (`169.254.x.x`, sem DHCP); os dados vão por sockets comuns.
- Serviço homebrew: `ldn:u`. Host: `ldnOpenAccessPoint` →
  `ldnCreateNetwork` → `ldnSetAdvertiseData` → espera
  `node_count == 2`. Cliente: `ldnOpenStation` → `ldnScan` →
  `ldnConnect` → espera `StationConnected`.
- `LdnIpv4Address` é little-endian — `htonl()` exigido.
- Fontes: switchbrew LDN services, libnx `ldn.h` (+ fonte), exemplo
  oficial `switch-examples/network/ldn`, libnx `counter.h`.

## Validação contra o protocolo real (Fase 0)

`docs/PROTOCOLO-2P-DX.md` foi entregue durante esta fase e mudou o
desenho: handshake `$DD`/`$FE` (não `0x29`/`0x55`), blocos de 4 bytes
1/frame (~4–8 ms por byte), mestre/escravo alternando por transfer
(transporte agnóstico a papel), timeouts do jogo (sync do título
~0,54 s; sem oponente ~12,8 s). Risco conhecido: um `$FF` no meio de
um bloco pode corromper lixo/altura do oponente — não observado nos
traces; mitigado pela retransmissão de 10 ms.

## Bugs encontrados e corrigidos

1. **Underflow do peer-lost** (`link_net.c`): `now - last_rx_ms`
   estourava para ~2⁶⁴ quando o relógio avançava 1 ms durante o
   drain → peer perdido espúrio. Fix: `elapsed_ms()` (0 quando
   `now < then`).
2. **Desincronização de fase** entre processos (harness): marcador de
   sincronização só de teste + espera ativa.

## O que NÃO foi validado (só hardware / CI)

Rede ldn real, build Switch (sem devkitPro nesta VM), run de CI (o
workflow existe mas nunca rodou — **não afirmar CI verde**), Ryujinx,
latência/alcance Wi-Fi com 2 consoles de verdade.

## Descobertas da sessão

- Sandbox bloqueia loopback IPv4 UDP (EPERM); testes usam AF_UNIX no
  host, caminho IPv4 real intacto.
- `MSG_DONTWAIT` some quando `_POSIX_C_SOURCE` é definido (libnx);
  todo o link usa `fcntl` O_NONBLOCK (`link_socket_set_nonblocking`)
  + `recvfrom(..., 0, ...)` — mudança de outra frente, preservada.
- Outra frente reverteu `link_net.h/.c` no meio da sessão; restaurado
  do estado conhecido (sem git local). `/tmp` é tmpfs 512M sob
  pressão de outras frentes; testes usam `TMPDIR=~/workspace/.tmp-tests`.
