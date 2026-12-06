# Plano — Suporte 2 Players (Tetris DX, Switch)

## Status 2026-12-06 — Opção B entregue até o host, hardware pendente

- **Decisão do Samuel (2026-12-06): Opção B primeiro** — local wireless, 2 consoles. Opção A (mesmo console) não feita; Opção C (online) fora do escopo.
- **Fase 0 concluída:** protocolo do DX mapeado por trace — `docs/PROTOCOLO-2P-DX.md` (handshake `$DD`/`$FE`, nonce `$0A`/`$0B`, ready `$0C`/`$0D`, in-game `[lixo, altura, pausa]`, pausa `$81`/`$82`/`$83`, sem oponente `$FF` + timeout ~12,8 s, cabo desplugado congela sem detecção). Tabela de lixo, fim de round/match, peças compartilhadas e POWER: **não verificados** (ver SPEC-011).
- **Fase 1 concluída:** adaptador serial virtual (`src/switch/link/serial_link.*`, `transport.*`) — SB/SC mestre/escravo, IRQ `$0058`, `$FF` sem oponente.
- **Fase 2 (Opção B) concluída até o host:** transporte `ldn` primário (`ldn_transport.*`) + fallback sockets (`socket_transport.*`) atrás da mesma interface; canal `link_net`/`link_packet` (framing + CRC-16, retransmissão 10 ms, peer-lost 2 s, sem stall). API do ldn confirmada na doc do libnx/switchbrew. Rede ldn real **nunca testada** — precisa de 2 Switches.
- **Spec:** `specs/SPEC-011-2p-wireless.md` (11 ACs; 6 PASS, 3 PARTIAL, 2 NOT VERIFIED — os NOT VERIFIED são todos hardware).
- **Evidência:** `tests/evidence/2026-12-06-2p-wireless.json` + `.md`; `tests/evidence/2026-12-06-2p-ldn-transport.json` + `.md`; `tests/evidence/2026-12-06-2p-serial-adapter.json` + `.md`.
- **Testes host:** 49 testes 2P OK (16 link-transport + 13 serial-link + 20 protocolo); suíte completa 81 testes OK, 3 runs.
- **Pendente (hardware):** partida VS completa entre 2 Switches (teste de ouro), rede ldn real, volta ao menu + save após desconexão, POWER/resultado no save. Ryujinx não testa ldn de forma útil.

Data: 2026-12-06. Status: **plano, não implementado**. Pré-requisito: Fase 3 estável (1P completo, SPEC-002/003/006/007 verdes). Não prometer netplay online.

**Decisão do Samuel (2026-12-06 02:08 -03): Opção B primeiro — local wireless, 2 consoles.** Trabalho delegado a um subagente em 2026-12-06 01:52 -03, antes mesmo da confirmação formal. A Opção A (mesmo console) fica para depois, reutilizando o mesmo adaptador serial.

## 1. O que o jogo original faz

- Tetris DX tem **VS 2P por cabo link**: dois Game Boys, dois cartuchos, um cabo. Limpar várias linhas de uma vez envia linhas de lixo ("garbage") para o campo do oponente. O mesmo mecanismo existe no VS COM (contra a CPU).
- O modo 1P já cobre Marathon, Ultra, 40 Lines e VS COM. 2P aqui é só o **VS 2P humano vs humano**.
- Não existe 2P no mesmo Game Boy no original. Qualquer 2P no mesmo Switch é, portanto, uma **adaptação** — a lógica de cada campo continua a original, mas a camada de link e a apresentação são novas.

## 2. Como o cabo link funciona (o que precisa ser mapeado)

- Comunicação serial byte a byte, via registradores `SB ($FF01)` e `SC ($FF02)`. Um lado é mestre (clock interno), o outro é escravo (clock externo); a troca é simultânea nos dois sentidos e, ao completar 8 bits, dispara a interrupção serial (`$0058`) e limpa o bit 7 de `SC`.
- Velocidade: em modo DMG, clock interno de 8192 Hz, ~1 KB/s. Em CGB, até 262144 Hz / 32 KB/s com `SC.1=1` em velocidade normal.
- Sem cabo, o mestre lê `$FF` — o jogo usa isso (ou um handshake próprio) para detectar ausência de oponente.
- **Ponto crítico, ainda não mapeado para o Tetris DX:** o protocolo *do jogo* por cima do serial. Precisamos descobrir, por trace no PyBoy / no runtime recompilado, em modo VS 2P:
1. handshake inicial (quem é mestre, sincronização de seed / sequência de peças?);
2. o que é trocado durante a partida (só contagem de lixo? estado? inputs?);
3. frequência e tamanho das mensagens, e timeouts (o que acontece se o outro lado demorar ou sumir);
4. condição de fim de partida e de desconexão.
- Sem esse mapa, qualquer implementação de link é chute. Essa investigação é a Fase 0 do plano e é pré-requisito de todas as opções abaixo.

## 3. Opções, em ordem de viabilidade

### Opção A — 2P no mesmo console (recomendada como primeira)

Duas instâncias do jogo recompilado rodando no mesmo NRO, com o link virtualizado em memória compartilhada.

- **Como funciona:** cada jogador tem sua própria instância (CPU, VRAM, SRAM, RNG, APU). O `SB/SC` de uma instância é ligado ao da outra por um buffer em memória, preservando a semântica do serial (mestre/escravo, interrupção `$0058`, `$FF` quando desconectado). As duas instâncias avançam em lockstep por frame (59,73 Hz) — como o link original é síncrono, isso é o comportamento mais fiel que dá para ter sem fio.
- **Apresentação:** lado a lado, cada campo em escala inteira, sem distorção.
- 1080p docked: cada campo a 4× = 640×576, dois campos = 1280 px + HUD/laterais; cabe em 1920×1080 com sobra para placar e próximos.
- 720p portátil: cada campo a 3× = 480×432, dois campos = 960 px; cabe em 1280×720. A 4× (1280 px) não caberia com HUD — por isso 3× no portátil.
- Na troca docked ↔ handheld em runtime, recalcular o layout junto com a resolução (mesmo requisito já existente de troca sem quebrar o jogo); os dois campos continuam no mesmo estado, só a apresentação muda.
- Borda procedural: a extensão da borda original passa a contornar os dois campos / o conjunto, não um campo só.
- **Input:** P1 no Joy-Con esquerdo (ou Pro Controller 1), P2 no Joy-Con direito (ou Pro Controller 2). Mapeamento GB por jogador é o mesmo da SPEC-006 (D-pad, A gira, B, Start +, Select −). Em modo portátil com Joy-Con acoplados, os dois jogadores usam os dois lados do mesmo par — jogar com um Joy-Con só por jogador é apertado, registrar como limitação de ergonomia, não de engenharia.
- **Áudio:** duas APUs gerando PCM ao mesmo tempo. Decisão a tomar: mixar as duas músicas (fica confuso) ou tocar a música de um lado só + SFX dos dois lados. Recomendação inicial: SFX dos dois, música só do P1 (ou opção no menu).
- **Save/perfil:** cada jogador usa seu perfil do Switch (o seletor de perfil passa a escolher P1 e P2). O save de cada um continua sendo o SRAM de 8 KiB daquele perfil; o resultado da partida VS (vitória/derrota, POWER) vai para o save de cada jogador conforme o jogo original grava — mapear antes de implementar.
- **Vantagens:** sem rede, sem segundo console, determinístico, testável no host e no Ryujinx (dois controles virtuais). É o único modo que dá para validar completamente sem hardware extra.
- **Riscos:** custo de CPU dobrado (ainda trivial para o Switch: 2× ~4 MHz GB); sincronia das duas instâncias se o jogo tiver timeouts de serial apertados; layout em 720p apertado.

### Opção B — Local wireless, 2 consoles (fiel ao original)

Cada Switch roda uma instância; os bytes do serial são tunelados por rede local.

- **Transporte:** serviço `ldn` do Switch (local wireless, `ldn:u` / `ldn:s` via libnx) — `CreateNetwork` / `Scan` / `Connect`, com `SetAdvertiseData` para descoberta. O `ldn` é o serviço que "handles all local network communication" no Switch. Alternativa mais simples de implementar e testar: sockets comuns (`bsd:s`) por Wi-Fi/LAN, com descoberta por UDP broadcast — funciona, mas não é o "local wireless" do sistema e exige os dois consoles na mesma rede Wi-Fi.
- **Como funciona:** um adaptador serial↔rede: quando o jogo escreve em `SB` e dispara o transfer, o byte vai num pacote para o outro console; o byte de volta chega como o byte recebido, com a interrupção `$0058` disparada na entrega. Como o serial original é síncrono e a rede é assíncrona, precisa de buffer + lockstep por frame (trocar, no mínimo, os bytes do frame antes de avançar) ou de tolerância a atraso — a escolha depende do que a Fase 0 descobrir sobre os timeouts do jogo.
- **Apresentação:** cada jogador vê seu campo em tela cheia (o layout 1P de sempre, 1080p/720p), com um indicador pequeno do oponente (linhas enviadas, placar) — o jogo original não mostra o campo do oponente em tela cheia, então não inventar um.
- **Vantagens:** fiel ao original (cada um no seu console, seu perfil, seu save), tela cheia para cada um.
- **Riscos:** precisa de 2 Switches com Atmosphère para testar; latência e perda de pacote; descoberta e pareamento; o Ryujinx não testa `ldn` de forma útil — validação real só em hardware. É o modo mais caro de validar.
- **Ordem:** só depois da Opção A, reutilizando o mesmo adaptador serial (a interface `SB/SC` virtual é a mesma; muda só o transporte: memória → rede).

### Opção C — Online / netplay (fora do escopo)

- Não prometer. Exigiria servidor/relay próprio, NAT traversal, rollback ou input-delay para esconder latência, anti-dessincronização e lidar com o fato de que o homebrew não tem acesso aos serviços online da Nintendo. Se um dia for feito, seria sobre o mesmo adaptador serial da Opção B, com lockstep + buffer de inputs — mas é outro projeto, depois de A e B validados em hardware.

## 4. Arquitetura proposta (comum a A e B)

```
Jogo P1 (instância recompilada) ─┐
├─ Adaptador Serial Virtual (SB/SC, IRQ $0058, mestre/escravo)
Jogo P2 (instância recompilada) ─┘ │
Transporte plugável: Memória (A) | LDN / sockets (B) | (online, futuro)
```

- **Regra de ouro:** o jogo recompilado não sabe que o link não é um cabo. Ele continua lendo/escrevendo `SB/SC` e recebendo a interrupção serial. Toda a adaptação vive no runtime (o adaptador), nunca em patch no jogo — mesmo padrão do resto do port.
- O adaptador tem uma interface só: `serial_exchange(byte_out) -> byte_in`, com semântica de mestre/escravo e de `$FF` sem oponente. O transporte (memória, rede) é plugado atrás dela.

## 5. Fases

| Fase | Trabalho | Critério de pronto |
|---|---|---|
| 0 — Mapear o protocolo | Trace de `SB/SC` no VS 2P (PyBoy + runtime recompilado): handshake, mensagens, timeouts, fim de partida, `$FF` sem oponente | ✅ 2026-12-06 — `docs/PROTOCOLO-2P-DX.md` (30+ runs; lixo/fim de round/peças/POWER não verificados, ver SPEC-011) |
| 1 — Adaptador serial virtual | `SB/SC` + IRQ `$0058` em memória, mestre/escravo, testes host com dois jogos 1P simulados | ✅ 2026-12-06 — 13 testes host OK |
| 2 — Opção A (mesmo console) | Duas instâncias em lockstep, layout lado a lado 1080p/720p, input P1/P2, áudio (SFX dos dois, música P1), perfis P1/P2 | ⏸️ Não feita — decisão do Samuel: Opção B primeiro |
| 3 — Opção B (local wireless) | Transporte `ldn` (ou sockets como fallback) atrás da mesma interface, descoberta, pareamento, reconexão | ✅ código + host 2026-12-06 (16 testes OK; ldn stub no host) — ⏳ partida entre 2 Switches em hardware pendente; queda de um lado não corrompe o save do outro (validar no hardware) |
| 4 — Acabamento | Menu de 2P, rematch, estatísticas por perfil, tratamento de desconexão no meio da partida | Checklist manual no hardware, sem regressão no 1P |

## 6. Testes (TDD, como no resto do projeto)

- Host: duas instâncias com inputs gravados, diferencial do serial (bytes trocados == trace do PyBoy), partida VS determinística repetível.
- Host: layout 1080p e 720p (dois campos em escala inteira, sem overlap, sem distorção), troca de resolução no meio da partida sem perda de estado.
- Ryujinx: Opção A com dois controles; Opção B não é testável no Ryujinx de forma útil — marcar como "só hardware".
- Hardware (Opção B): 2 Switches, partida completa, desconexão no meio (um desliga / sai do alcance) — o outro volta ao menu sem crash e sem corromper o save.
- Regressão: 1P continua idêntico (diferencial 500k/500k, SPEC-003) com o adaptador presente mas sem oponente.

## 7. Decisões que precisam do Samuel

1. **Ordem:** ~~Opção A primeiro (recomendado), Opção B primeiro, ou só A por enquanto?~~ — **Respondido 2026-12-06 pelo Samuel: Opção B primeiro.**
2. **Áudio no 2P mesmo console:** SFX dos dois + música só do P1, ou outra combinação? — Em aberto (só vale se a Opção A for feita um dia).
3. **Transporte da Opção B:** ~~`ldn` (local wireless do sistema) ou sockets por Wi-Fi/LAN (mais simples, menos fiel)?~~ — **`ldn` primário, sockets como fallback** (2026-12-06; fallback só vira primário com evidência registrada de falha do ldn).
4. **VS COM já existe** no 1P — o 2P humano é prioridade sobre os patches opcionais da SPEC-009 (Hard Drop, Ghost, etc.)?

## 8. Não-objetivos

- Netplay online (Opção C).
- 4 jogadores (o adaptador DMG-07 não é o caso do Tetris DX; VS é 2P).
- Mudar as regras do VS (tabela de lixo, velocidade, RNG) — o jogo original manda.
- Mostrar o campo do oponente em tela cheia no modo local wireless — o original não mostra.
