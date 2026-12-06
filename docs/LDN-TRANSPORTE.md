# Transporte wireless (ldn) — VS 2P do Tetris DX, 2 consoles

> **FASE 2 — Opção B (docs/PLANO-2P.md §3–4).** Primário: ldn
> (`ldn:u`) + sockets comuns (`bsd:s`) para os dados. Fallback:
> sockets por Wi-Fi/LAN com descoberta por UDP broadcast. Não é
> Opção A (mesmo console) nem online/netplay.
>
> ROM: `Tetris DX (World) (SGB Enhanced).gbc`, 512 KiB,
> SHA-256 `d349dc93…40a9e`. **Nunca distribuir/committar a ROM, um
> save real, ou NRO com ROM embutida.**

## 0. Resumo

| Camada | Papel |
|---|---|
| Jogo (recompilado) | escreve SB/SC (`$FF01`/`$FF02`), recebe IRQ `$0058` |
| Adaptador serial (`serial_link.*`, Fase 1) | modela SB/SC + IRQ; mestre/escravo por transfer; nunca espera — byte ausente lê `$FF` |
| `serial_transport_t` (`transport.h`) | vtable: `send/recv/peer_present/peer_completed/signal_complete/disconnect/destroy` |
| Canal `link_net` (`link_net.*`) | UDP confiável: DATA/COMPLETE + ACK + retransmissão, dedup, heartbeat, peer-lost |
| `ldn_transport.*` (primário) | forma a rede ldn, descobre o IP do oponente, abre o socket UDP |
| `socket_transport.*` (fallback) | mesma interface, rede Wi-Fi/LAN comum + descoberta por HELLO broadcast |

O ldn e os sockets **só diferem em como a rede é formada e o endereço
do oponente é descoberto**; o framing (`link_packet.h`) e o canal
(`link_net`) são os mesmos. Os dois lados de uma partida precisam usar
o **mesmo** transporte.

## 1. API ldn real usada (fontes)

Fontes: [switchbrew — LDN services](https://switchbrew.org/wiki/LDN_services),
[libnx `ldn.h`](https://switchbrew.github.io/libnx/ldn_8h.html)
([fonte](https://switchbrew.github.io/libnx/ldn_8h_source.html)),
exemplo oficial
[`switch-examples/network/ldn/source/main.c`](https://github.com/switchbrew/switch-examples/blob/master/network/ldn/source/main.c),
`armGetSystemTick` em
[libnx `counter.h`](https://switchbrew.github.io/libnx/counter_8h.html).
Nenhuma chamada foi inventada; as assinaturas abaixo são as da libnx.

### 1.1 O que o ldn faz — e o que ele NÃO faz

**O ldn não transfere dados de jogo.** Não existe `SendData` /
`ReceiveData` no serviço ldn. O ldn forma a rede Wi-Fi ad-hoc e dá um
IPv4 a cada nó (`169.254.x.x`, sem DHCP — o endereço vem de
`NetworkInfo.nodes`, com ARP manual). Os dados vão por **sockets
comuns (`bsd:s`)**, como o exemplo oficial faz (UDP broadcast no
exemplo; aqui unicast ao IP do outro nó).

### 1.2 Serviço e ciclo de vida

- Serviço para homebrew: **`ldn:u`**
  (`ldnInitialize(LdnServiceType_User)`). `ldn:s` é só do sistema,
  não é usado.
- `socketInitializeDefault()` antes de qualquer socket; na saída, a
  ordem inversa do exemplo oficial: `ldnDestroyNetwork` /
  `ldnDisconnect`, depois `CloseAccessPoint` / `CloseStation`,
  `ldnExit()`, `socketExit()`.
- `LdnState`: 0 None, 1 Initialized, 2 AccessPoint, 3 AccessPointCreated,
  4 Station, 5 StationConnected, 6 Error.
  `LdnDisconnectReason`: -1 Unknown, 0 None, 1 DisconnectedByUser,
  2 DisconnectedBySystem, 3 DestroyedByUser, 4 DestroyedBySystem,
  5 Rejected, 6 SignalLost.

### 1.3 Host (cria a rede)

```
ldnOpenAccessPoint()
ldnCreateNetwork(&sec, &user, &netcfg)
ldnSetAdvertiseData(advertise, len)        /* buffer ≤ 0x180, estado 2–3 */
ldnGetNetworkInfoAndHistory(&info, ...)     /* espera node_count == 2 */
oponente = info.nodes[1].ip_addr           /* nodes[0] é sempre o AP */
```

### 1.4 Cliente (escaneia e conecta)

```
ldnOpenStation()
ldnScan(0, &filter, list, 0x18, &total)    /* filter.flags = IntentId */
casa advertise_data == esperado
ldnConnect(&sec, &user, version, 0, &info)
espera LdnState_StationConnected
oponente = info.nodes[0].ip_addr
```

### 1.5 Estruturas e constantes (libnx)

- `LdnSecurityConfig`: `security_mode` (Product = 1, recomendado),
  `passphrase_size` 0x10–0x40, `passphrase[0x40]`. Em retail,
  `ldnCreateNetwork` sobrescreve o canal com 0 e o security mode com 1.
- `LdnNetworkConfig`: `intent_id.local_communication_id` (s64),
  `scene_id` u16, `channel` s16, `node_count_max` 1–8,
  `local_communication_version` s16.
- `LdnIpv4Address` é **little-endian — byteswap exigido**: o endereço
  do socket é `htonl(node.ip_addr.addr)` (ldn.h / exemplo oficial).
- `LocalCommunicationId`: com valor explícito (não -1), precisa constar
  no NACP do processo; com -1 usa o primeiro do NACP (ou 0 se falhar o
  load). O NACP (`control.nacp`, 0x4000 bytes) carrega o array
  `LocalCommunicationId` 8× u64 no offset **0x30B0**
  (switchbrew NACP; `NacpStruct.local_communication_id[8]` na libnx).
  O patch é feito por `src/switch/set_nacp_local_comm_id.py`, chamado
  pelo `CMakeLists.txt` depois do `nacptool --create` e antes do
  `elf2nro`.
- Caveat do exemplo oficial: os dois consoles precisam rodar o mesmo
  tipo de hbl host Application (ou ambos non-Application), porque o
  NACP afeta o `local_communication_id -1` — por isso usamos id
  explícito + NACP patchado.

### 1.6 Escolhas deste projeto (`link_config.h`)

| Constante | Valor |
|---|---|
| `TETRISDX_LINK_PROTOCOL_VERSION` | 1 |
| `LOCAL_COMMUNICATION_ID` | `0x01005444584C0000` ("TDXL" embutido) |
| `LDN_SCENE_ID` | `0x5458` |
| `LDN_COMM_VERSION` | 1 |
| `LDN_NODE_COUNT_MAX` | 2 |
| `LDN_CHANNEL` | 0 (retail sobrescreve com 0) |
| passphrase (16 B) | `TDXL-2P-link-v1\0` — chave da rede, não credencial: quem tem o NRO lê, como no exemplo oficial |
| `LDN_SECURITY_MODE` | 1 (Product) |
| `DISCOVER_TIMEOUT_MS` | 30000 |
| `LDN_SCAN_INTERVAL_MS` | 200 |

## 2. Formato dos pacotes (`link_packet.h`)

```
header (12 B): magic "TDXL" (4) | ver u8 | tipo u8 | seq u32 LE | payload_len u16 LE
payload (≤ 64 B) + CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF;
  vetor "123456789" -> 0x29B1); pacote máx 78 B
```

| Tipo | Valor | Payload |
|---|---|---|
| DATA | 1 | `[adapter_seq u8, game_byte u8]` |
| HELLO | 2 | advertise (14 B, só no socket transport) |
| BYE | 3 | — |
| PING | 4 | — |
| ACK | 5 | seq do pacote confirmado (u32) |
| COMPLETE | 6 | `adapter_seq` u8 do transfer completado |

Advertise (14 B): `session_id u32 | scene u16 | comm_version u16 |
role u8 | flags u8 | reserved u32`.

## 3. O canal (`link_net`)

UDP confiável, best-effort — **não TCP**: DATA/COMPLETE com ACK +
reenvio a cada 10 ms; janela de envio 8 pacotes (`send()` devolve 0
quando cheia → contador `dropped_send_full`); dedup por `pkt_seq` u32
(anel de 32); COMPLETE tem slot próprio, latest-wins, e no receptor
só vira borda em `peer_completed()` **depois** que o byte daquele
`adapter_seq` já foi entregue via `recv()` (um COMPLETE antes do DATA
fica pendente, nunca completa com o byte errado).

| Constante | Valor |
|---|---|
| `LINK_NET_WINDOW` | 8 |
| `IN_QUEUE` | 64 |
| `SEEN_RING` | 32 |
| `RETRANSMIT_MS` | 10 |
| `HEARTBEAT_MS` | 250 |
| `PEER_LOST_MS` | 2000 |
| `SOCKET_PORT` | 47811 |
| `BEACON_INTERVAL_MS` | 250 |

O canal é dirigido pelas chamadas da vtable (sem thread própria):
retransmissão, heartbeat e detecção de perda só andam enquanto o
adaptador é tickado — no jogo, todo frame; fora da partida, não há o
que manter. Relógio: `link_now_ms()` — `CLOCK_MONOTONIC` no host,
`armGetSystemTick`/`armTicksToNs` no Switch.

### 3.1 Sem stall no transporte — e por que isso é seguro

O adaptador (Fase 1) completa com `$FF` quando o byte não chegou; o
transporte **não** trava o jogo esperando a rede. Isso foi validado
contra o protocolo real (`docs/PROTOCOLO-2P-DX.md`):

- O jogo transfere **um bloco de 4 bytes por frame** (o loop principal
  bombeia `$0CF0`/`$0C6B`/`$0BAA` 1×/iteração, ~1/frame; ~2 frames por
  bloco na emulação) — ou seja, ~4–8 ms por byte, não 1 ms back-to-back.
  O RTT Wi-Fi local (~2–5 ms) cabe nessa janela; o byte do escravo,
  enviado ao armar (em geral no frame anterior), já está no socket no
  tick do fim do frame.
- Quase todas as fases reenviam a cada 8 frames até o ack (ping de
  nome, `$F0`/`$F1`, PUSH START) ou a cada bloco (nonce `$0A`/`$0B`,
  ready `$0C`/`$0D`) — o próprio jogo tolera bytes perdidos.
- O timeout mais apertado do jogo é o sync do título (estado 4): 32
  iterações com respostas todas zero (~0,54 s) → volta ao título e o
  link é reinicializado. Sem oponente: 768 iterações (~12,8 s) →
  título, sem mensagem de erro. O prazo de peer-lost do transporte
  (2 s) é um backstop, não o primeiro a disparar no título.

### 3.2 Risco conhecido: `$FF` no meio de um bloco

`PROTOCOLO-2P-DX.md` §13 anota o risco: se um `$FF` (byte ausente)
cair no byte0 (lixo) ou no byte1 (altura com bit7) de uma mensagem
`[lixo, altura, pausa]`, pode corromper `$ACD2` (lixo recebido) ou
`$ACD0` (altura do oponente; ≥ 18 dispara o caminho de game over
`$AC0F=9`). Não foi observado nos traces; a mitigação é a
retransmissão a cada 10 ms (um byte perdido é reenviado antes do
próximo tick do adaptador na imensa maioria dos casos) e o fato de o
`$FF` sem oponente ser o comportamento que o jogo já tem. Se um
trace futuro mostrar `$FF` espúrio em jogo, o lugar de corrigir é o
adaptador (o que entregar no lugar de um byte ausente), não o
transporte.

### 3.3 Papéis mestre/escravo

O DX **alterna mestre/escravo por transfer**: o lado que inicia o
transfer é o mestre daquele transfer (`SC=$81`); o outro escuta
(`SC=$80`); timer ISR e kick alternam o clock
(`PROTOCOLO-2P-DX.md` §1.2). Não há mestre fixo. O transporte é
agnóstico a papel: carrega pares `(adapter_seq, game_byte)` e bordas
COMPLETE nos dois sentidos; quem decide o papel de cada transfer é o
jogo, via SC, através do adaptador. Os testes fixam host=mestre /
cliente=escravo só por determinismo — não é uma convenção do produto.
(Decisão anterior "host=mestre" foi corrigida por
`PROTOCOLO-2P-DX.md`.)

## 4. Desconexão e estado seguro

Perda do oponente: **2 s sem nenhum pacote válido**
(DATA/ACK/COMPLETE/PING) → `peer_present()` lê 0, **travado**. O
runtime deve então: parar o jogo, fazer flush atômico do save do
perfil (`switch_save_write_atomic`, `save.h` — o link nunca toca no
save nem transfere SRAM), voltar ao menu e fechar o transporte. 2 s é
UX, não timeout medido no jogo: no título o jogo aborta sozinho em
~0,54 s; no meio do jogo ele **não** detecta a desconexão sozinho
(`PROTOCOLO-2P-DX.md` §13 — vira "single-player com link morto"), por
isso o runtime precisa agir.

- **BYE limpo** (`serial_transport_disconnect`): o outro lado vê
  `peer_present()==0` imediatamente, sem esperar o prazo.
- **Queda sem BYE** (console desligado, fora de alcance): detecção
  pelo prazo de 2 s.
- O jogo nunca recebe bytes de um oponente morto: sem pacotes, o
  adaptador lê `$FF` (comportamento sem oponente, §3.2) até o runtime
  parar a partida.

## 5. Apresentação e perfis

Cada console usa **seu próprio perfil e seu save SRAM de 8 KiB**; cada
jogador em tela cheia com o layout 1P (1080p docked / 720p handheld,
troca em runtime sem quebrar o jogo — reutilizar
`widescreen.h`/`presentation.h`: 5× @720p, 7× @1080p). Não há visão do
campo do oponente inventada: a altura do oponente que o jogo mostra
é o mini-campo do próprio jogo, alimentado por `$ACD0`
(`PROTOCOLO-2P-DX.md` §9.2) — nada a adicionar no layout.

## 6. Fallback por sockets — por que existe e quando usar

O fallback existe porque o ldn é a parte menos testável do projeto:
não há como testar `ldn:u` no host, no Ryujinx (não testa ldn de forma
útil) ou sem 2 Switches com o NRO. Se no hardware o ldn se mostrar
inviável (rede não forma, scan não encontra, `ldn:s` exigido por algum
detalhe, NACP rejeitado), o jogo ainda funciona por Wi-Fi/LAN comum
com o mesmo adaptador, mesmo canal e mesmo protocolo de bytes — só
muda a formação da rede e a descoberta.

**Regra: o fallback só vira primário com evidência de falha do ldn,
registrada (o que falhou, em qual chamada, em qual console). Nunca
troca silenciosa.** A escolha de transporte é uma constante de build
(`link_config.h`); não há detecção automática em runtime.

Descoberta do fallback: o host anuncia por HELLO broadcast
(`255.255.255.255`, porta 47811, a cada 250 ms); o cliente escuta e
responde; há também modo direto (`peer_host`/`peer_port`, usado nos
testes host). A descoberta é síncrona/bloqueante — chamar do menu /
setup, nunca do tick do jogo.

## 7. O que foi testado no host — e o que ficou só para hardware

### Testado no host (`tests/test_link_transport.py`, 16 testes)

- Framing/CRC-16 (`"123456789"` → `0x29B1`), rejeição de pacote ruim.
- `ldn_transport` no host é **stub explícito**
  (`ldn_transport_is_available()==0`, `create_*` devolve NULL);
  um **MOCK** da interface ldn (rotulado como tal) simula os estados
  para exercitar o fluxo criar/escanear/conectar sem hardware.
- `link_net` sobre loopback Unix: handshake de 8 bytes, perda simulada
  com recuperação por retransmissão, COMPLETE antes/depois do byte,
  borda consumida uma vez.
- Adaptador `serial_link` sobre `link_net`: 300 frames, mestre/escravo,
  seq u8 com wrap, desconexão BYE → `$FF`.
- Dois processos (`link_peer`): descoberta HELLO + troca exata do
  handshake real do DX (`$FE`/`$DD` + blocos de sync `[1,0,0]`/`[2,0,0]`,
  `PROTOCOLO-2P-DX.md` §2–3) nos dois sentidos, perda simulada
  (`--drop-next`), desconexão BYE (detecção rápida) e queda sem BYE
  (detecção pelo prazo de ~2 s).
- Integração: script NACP (id no índice 0 e 7, recusa de arquivo de
  tamanho errado), `tools/patch_switch_project.py --check` (29 arquivos),
  existência/conteúdo do workflow, compilação estrita de todos os
  fontes do link (`gcc -std=c99 -Wall -Wextra -Werror`, com e sem
  `TETRISDX_LINK_TEST_FAULTS=1`).
- Suite completa do repo: `python3 tools/run_tests.py` — 81 testes,
  verde (1 skip, 1 expected failure — ver evidência).

### Só para hardware (2 Switches) — NÃO afirmado aqui

- Rede ldn real: `CreateNetwork` / `Scan` / `Connect`, advertise,
  `node_count == 2`, IP `169.254.x.x`, byteswap do endereço.
- Build Switch (NRO) — sem devkitPro nesta VM; fica para a CI
  (`.github/workflows/switch.yml`, container `devkitpro/devkita64`).
  **Nenhuma run de CI existe até aqui; não afirmar CI verde.**
- Ryujinx: não testa ldn de forma útil; não usado.
- Latência real Wi-Fi ad-hoc, alcance, interferência, comportamento
  com 2 consoles de verdade (inclui o risco `$FF` do §3.2 em jogo).

## 8. Notas de implementação

### 8.1 Sockets não-bloqueantes: fcntl, não `MSG_DONTWAIT`

O `MSG_DONTWAIT` da libnx vive em `<sys/socket.h>` sob
`#if __BSD_VISIBLE`, e a newlib zera `__BSD_VISIBLE` quando algum
macro de feature-test estrito é definido antes dos includes —
`link_net.c` define `_POSIX_C_SOURCE 199309L`, o que escondia o macro
e quebrava a compilação no devkitA64 (CI run 47614456690:
`'MSG_DONTWAIT' undeclared`). O valor do macro também varia entre
versões da libnx. Por isso todo o código do link marca o fd como
não-bloqueante com `fcntl(F_SETFL, O_NONBLOCK)` via
`link_socket_set_nonblocking()` (static inline em `link_net.h`) e
chama `recvfrom(..., 0, ...)` — mesma semântica do dreno (retorna
-1/EAGAIN com a fila vazia). O fcntl é a forma suportada no Switch: o
serviço bsd implementa fcntl limitado a F_GETFL e F_SETFL com
O_NONBLOCK (switchbrew, Sockets services), e a libnx exporta fcntl a
partir do seu driver de socket. **Não reintroduzir `MSG_DONTWAIT`.**
(Mudança feita por outra frente durante esta fase e preservada aqui.)

### 8.2 Sandbox da VM bloqueia loopback IPv4 — modo Unix só de teste

`sendto` UDP para 127.0.0.1 falha com **EPERM** nesta VM (confirmado
em C e em Python; TCP connect dá ECONNREFUSED; `socketpair(AF_UNIX,
SOCK_DGRAM)` funciona). É restrição do sandbox, não bug do código. O
canal (`link_net_create`) aceita um `sockaddr` genérico e o socket
transport tem um modo de teste host em AF_UNIX
(`unix_local_path`/`unix_peer_path` em `LinkSocketOptions`, ignorado
no Switch); o caminho IPv4 real fica intacto e é o default. Os testes
de dois processos rodam em Unix por padrão e a variante IPv4 dá skip
quando o sandbox bloqueia — nunca fingida como passada. `TMPDIR`
precisa apontar para um diretório com espaço (`~/workspace/.tmp-tests`;
`/tmp` é tmpfs de 512M e vive cheio por outras frentes).

### 8.3 Bug corrigido: underflow do peer-lost (`link_net.c`)

`link_net_drive` capturava `now` **antes** do drain; se o relógio
avançava 1 ms durante o drain, `last_rx_ms` ficava maior que `now` e
`now - last_rx_ms` (uint64) dava underflow para ~2⁶⁴ ≥ 2000 ms →
"peer perdido" espúrio, travando o canal e descartando fila + borda
COMPLETE. Corrigido com o helper `elapsed_ms(now, then)` (retorna 0
quando `now < then`), usado em retransmissão, heartbeat e peer-lost.
Afetaria o Switch também (`link_now_ms()` trunca para ms) — bug real
do produto, não só do teste.

### 8.4 Sincronização de fase entre processos (só no harness)

Dois processos não têm lockstep: o host avançava para o byte do frame
N+1 enquanto o cliente ainda esperava o do frame N (deadlock de fase).
O harness `link_peer` usa um marcador de sincronização só de teste
(arquivo `<sync-dir>/client-frame` com o índice do último frame
completado pelo cliente); o host espera por ele antes de mandar o byte
do próximo frame — e continua trocando o byte do frame corrente
enquanto espera (espera ativa: se o DATA/COMPLETE se perdeu, o
adaptador do cliente descartou as cópias por seq fora de ordem e só
uma cópia nova, com seq fresco, faz ele completar). O transporte não
usa esse arquivo.

### 8.5 Interferência de frentes paralelas (2026-12-06)

Durante esta fase, outra frente reverteu `link_net.h`/`link_net.c`
para versões antigas (sumiram a assinatura genérica de
`link_net_create`, o fix `elapsed_ms` e o refactor AF_UNIX) e houve um
include espúrio transitório (`link_socket_util.h`, inexistente). Os
arquivos foram restaurados a partir do estado conhecido, preservando a
mudança legítima da outra frente (§8.1: `link_socket_set_nonblocking`
+ `recvfrom(..., 0, ...)`). Não há git local neste workspace para
diff — a origem provável é a sincronização com
`mc106475:~/repos/tetris-dx-switch-recomp` (fonte da verdade do
projeto). Recomendação: centralizar as edições no repo com git e
evitar cópias por cima de arquivos em edição por outra frente.

## 9. Arquivos

| Arquivo | Papel |
|---|---|
| `src/switch/link/link_config.h` | constantes: protocolo, ldn, canal, sockets |
| `src/switch/link/link_packet.h/.c` | framing + CRC-16 |
| `src/switch/link/link_net.h/.c` | canal UDP confiável (janela/ACK/retransmissão/dedup/heartbeat/peer-lost) |
| `src/switch/link/ldn_transport.h/.c` | primário ldn (stub no host, real sob `__SWITCH__`) |
| `src/switch/link/socket_transport.h/.c` | fallback sockets (broadcast HELLO, modo direto, modo Unix de teste) |
| `src/switch/set_nacp_local_comm_id.py` | patch do LocalCommunicationId no NACP (offset 0x30B0) |
| `src/switch/CMakeLists.txt` | fontes do link no `gbrt` + passo de patch do NACP |
| `tools/patch_switch_project.py` | exige 29 arquivos de switch; copia os 14 de `link/` |
| `tests/test_link_transport.py` | 16 testes host (unittest stdlib) |
| `tests/evidence/2026-12-06-2p-ldn-transport.json/.md` | evidência desta fase |

## 10. Referências

- switchbrew, LDN services — https://switchbrew.org/wiki/LDN_services
- libnx `ldn.h` — https://switchbrew.github.io/libnx/ldn_8h.html
- libnx `ldn.h` (fonte) — https://switchbrew.github.io/libnx/ldn_8h_source.html
- switch-examples, ldn — https://github.com/switchbrew/switch-examples/blob/master/network/ldn/source/main.c
- libnx `counter.h` (ARM ticks) — https://switchbrew.github.io/libnx/counter_8h.html
- switchbrew, NACP — https://switchbrew.org/wiki/NACP
- switchbrew, Sockets services (fcntl O_NONBLOCK) — https://switchbrew.org/wiki/Sockets_services
- `docs/PLANO-2P.md` §3–4 (Opção B, interface do transporte)
- `docs/PROTOCOLO-2P-DX.md` (handshake `$DD`/`$FE`, blocos de 4 bytes,
  timeouts 0,54 s / 12,8 s, alternância mestre/escravo, risco `$FF`)
- `docs/MAPEAMENTO.md` §8
