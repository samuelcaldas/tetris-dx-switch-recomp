# SPEC-011 — 2P wireless (local, 2 consoles)

- **Status:** PARTIAL (host-validado; hardware pendente)
- **Objetivo:** VS 2P humano vs humano fiel ao original: dois Switches, cada um com uma instância do jogo, trocando pelo wireless exatamente o que o cabo link trocava. Regras originais: cada jogador no seu campo 10x18, sem ver o campo do outro (só o termômetro de altura), lixo por limpar 2+ linhas, round dá estrela, primeiro a 3 estrelas vence o match, POWER transferível via link.
- **Não-objetivos:** Opção A (2P no mesmo console — não feita); online/netplay (Opção C, fora do escopo); 4 jogadores; mudar as regras do VS; visão do campo do oponente.

## Critérios de aceitação

- **AC-011.1** — Protocolo do DX mapeado por trace (`docs/PROTOCOLO-2P-DX.md`): handshake `$DD`/`$FE`, sync de título, nome, música, pré-round (nonce `$0A`/`$0B`, ready `$0C`/`$0D`), in-game (`[lixo, altura, pausa]`), pausa (`$81`/`$82`/`$83`), sem oponente (`$FF`, timeout ~12,8 s), cabo desplugado (congela, sem detecção). **PASS** (trace, 30+ runs).
- **AC-011.2** — Adaptador serial virtual no runtime (não patch no jogo): SB/SC com semântica de mestre/escravo, IRQ `$0058`, `$FF` sem oponente, interface `serial_exchange(byte_out) -> byte_in`. **PASS** (host, 13 testes).
- **AC-011.3** — Transporte wireless primário `ldn` (`ldn:u`: CreateNetwork/Scan/Connect, SetAdvertiseData; dados por UDP unicast ao IPv4 do outro nó — o ldn não transfere dados de jogo). API confirmada na doc do libnx/switchbrew, sem chamadas inventadas. **PARTIAL** — código existe e compila sob `#ifdef __SWITCH__`; no host é stub explícito (`is_available()==0`); rede ldn real nunca testada (precisa de 2 consoles).
- **AC-011.4** — Fallback sockets (Wi-Fi/LAN, descoberta por HELLO broadcast) existe atrás da mesma interface, mas só vira primário com evidência registrada de falha do ldn — nunca troca silenciosa. **PASS** (host; regra registrada em `docs/LDN-TRANSPORTE.md`).
- **AC-011.5** — Canal confiável sobre UDP: framing (magic `TDXL`, CRC-16/CCITT-FALSE), retransmissão 10 ms, janela 8, dedup, heartbeat 250 ms, peer-lost 2 s travado, **sem stall** (o adaptador completa com `$FF` quando o byte não chegou). **PASS** (host).
- **AC-011.6** — Lockstep por frame (59,73 Hz) + timeouts do jogo respeitados (sync do título ~0,54 s; sem oponente ~12,8 s). **PASS** (host, harness de dois processos com o handshake real do DX).
- **AC-011.7** — Desconexão no meio: o outro lado detecta (BYE rápido ou timeout ~2 s), o adaptador passa a ler `$FF`, o jogo volta ao menu sem crash e sem corromper o save. **PARTIAL** — detecção e `$FF` validados no host; volta ao menu e integridade do save no hardware **NOT VERIFIED** (precisa de 2 consoles).
- **AC-011.8** — Apresentação 2P: cada console em tela cheia com o layout 1P (1080p docked / 720p handheld, troca em runtime sem quebrar o jogo). **PARTIAL** — layout 1P validado por SPEC-004 (host) e o teste `test_presentation_2p_is_fullscreen_1p` passa no host; no console **NOT VERIFIED**.
- **AC-011.9** — Perfis/saves: cada console usa seu próprio perfil e seu save SRAM de 8 KiB; o resultado/POWER vai para o save de cada um como no original; o link nunca toca no save. **NOT VERIFIED** — no host o link não toca no save (por construção); POWER/EXCHANGE (`$F1`) observado no trace mas a semântica não foi confirmada; validação no hardware pendente.
- **AC-011.10** — Regressão 1P: diferencial 500k/500k (SPEC-003) com o adaptador presente; `tools/run_tests.py` verde. **PASS** (81 testes OK, 3 runs seguidos no mc106475).
- **AC-011.11** — Partida VS completa entre 2 Switches (teste de ouro). **NOT VERIFIED** — não há 2 Switches disponíveis aqui. Ryujinx não testa ldn de forma útil (registrado).

## Não verificado (Fase 0 — não apresentar como fato)

- Tabela de lixo (single 0 / double 1 / triple 2 / Tetris 4): **estática apenas** (código em bank 1 `$430A`); nenhuma limpeza de linha aconteceu nos traces (12.000 frames heurísticos, `LINES=0`). Precisa de um bot que leia o campo ou de um poke no campo.
- Fim de round/match: bytes de vitória/derrota, condição de vitória do round, estrelas/match (primeiro a 3 é estático apenas, `$DB2F` vs 3); o jogo travou antes de um top-out limpo em runs longos (20.000 frames sem top-out, causa não determinada).
- Sequência de peças compartilhada: `$C0A9` é reutilizado como seed/contador, mas não foi confirmado se a sequência é compartilhada.
- Música `$10`/`$20`/`$30` (só código); EXCHANGE (`$F1`/`$0F`); LEVEL `$02`/`$03`; byte2=`1` in-game; `$0D26` (caller nunca encontrado — possível dead code); acessos diretos a SB/SC nos banks 5/11/29/30/31.

## Oráculo

Trace do PyBoy no modo VS 2P (Fase 0) + partida VS determinística entre duas instâncias host com o handshake real do DX + partida completa entre 2 Switches em hardware (AC-011.11).

## Testes

- `tests/test_2p_protocol_trace.py` — 20 testes (modelo puro-Python do protocolo, cada teste marcado DYNAMIC ou STATIC).
- `tests/test_serial_link.py` — 13 testes (adaptador).
- `tests/test_link_transport.py` — 16 testes (framing, ldn stub+MOCK, link_net, adaptador 300 frames, dois processos com handshake real, perda, BYE, queda).
- Evidência: `tests/evidence/2026-12-06-2p-wireless.json` + `.md` (consolidação); `tests/evidence/2026-12-06-2p-ldn-transport.json` + `.md` (Fase 2); `tests/evidence/2026-12-06-2p-serial-adapter.json` + `.md` (Fase 1).
- Documentos: `docs/PROTOCOLO-2P-DX.md` (mapa do protocolo), `docs/LDN-TRANSPORTE.md` (transporte), `docs/PLANO-2P.md` (plano, Opção B).
