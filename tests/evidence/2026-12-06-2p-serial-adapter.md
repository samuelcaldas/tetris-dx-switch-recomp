# Evidência — FASE 1, adaptador serial virtual 2P (2026-12-06)

## O que foi feito

Adaptador serial virtual no runtime, sem patch no jogo: o jogo continua
lendo/escrevendo `SB ($FF01)` / `SC ($FF02)` e recebendo a interrupção
serial (`$0058`) como se falasse com um cabo. Uma instância do adaptador
por instância do jogo; o transporte (memória, depois ldn/sockets) é
plugado atrás de uma interface única.

Arquivos criados (nada em `platform_switch.*`, nada no runtime upstream):

| Arquivo | Papel |
|---|---|
| `src/switch/link/serial_link.h` / `.c` | Adaptador: um lado do cabo (SB/SC, mestre/escravo, clock, IRQ `$0058`) |
| `src/switch/link/transport.h` | Interface do transporte (a que o wireless vai implementar) |
| `src/switch/link/transport_mem.h` / `.c` | Transporte inicial: par em memória compartilhada + loopback |
| `tests/test_serial_link.py` | 13 testes host (harness C embutido, `gcc -std=c99 -Wall -Wextra -Werror`) |

`tools/run_tests.py` não precisou de mudança: usa `unittest discover`,
então `tests/test_serial_link.py` é descoberto automaticamente.

## Interface do transporte (`transport.h`)

Unidade no fio: `serial_wire_byte_t { uint8_t seq; uint8_t data; }`
(`seq` é framing do adaptador, opaco para o transporte; `data` é o byte
do `SB`). Vtable, tudo non-blocking, sem callback para o adaptador:

- `send(t, byte) -> int` — entrega um byte ao oponente; `0` se o pipe
  de 1 byte ainda está ocupado ou o oponente desconectou (nunca enfileira).
- `recv(t, &out) -> int` — retira um byte do oponente, se houver.
- `peer_present(t) -> int` — oponente conectado?
- `peer_completed(t) -> int` — borda, consumida na leitura: o oponente
  sinalizou fim de transferência (é assim que o escravo completa).
- `signal_complete(t)` — avisa o oponente que esta ponta completou.
- `disconnect(t)` — terminal; re-parear = novo transporte.
- `destroy(t)` — libera o transporte.

Regras para o transporte wireless (Fase 3): nunca bloquear, nunca chamar
de volta o adaptador, preservar `seq` byte a byte, 1 byte por direção.
O transporte em memória é a primeira implementação e o transporte de teste.

## Semântica implementada (hardware GB)

- Troca simultânea byte a byte; mestre (clock interno, `SC=0x81`,
  4096 ciclos a 8192 Hz) e escravo (clock externo, `SC=0x80`, sem clock
  próprio — completa quando o mestre completa, via `peer_completed`).
- CGB rápido (`SC.1=1`): 128 ciclos (262144 Hz). Em DMG o bit 1 lê
  como 1 e é ignorado no timing. Valores espelham o runtime upstream
  (`gbrt.c`, `gb_serial_tick`).
- Ao completar: `SC.7` limpo nos dois lados e IRQ serial (`IF` bit 3,
  `$0058`) nos dois lados. Sem oponente, o mestre completa do mesmo
  jeito e lê `$FF`.
- `serial_link_exchange(byte_out) -> byte_in` é a interface única do
  plano (§4) — só-mestre; o escravo arma e espera.

## Lockstep, atraso e fora de ordem

- As pontas avançam por frame (59,73 Hz, 70224 ciclos). Após tickar
  todas as pontas com os ciclos do frame, tickar cada uma mais uma vez
  com 0 ciclos ("settle pass") para a borda de conclusão cair no mesmo
  frame, independente da ordem dos ticks.
- **Byte atrasado:** um byte enviado por um escravo que armou cedo
  espera no pipe até o mestre iniciar a transferência; o `tick()` só
  drena quando a ponta está ativa/armada. Um byte anterior ao
  armamento do receptor é descartado no armamento (`dropped_idle`) e
  nunca vaza para a próxima transferência.
- **Fora de ordem:** `seq` por direção é validado; byte com `seq`
  inesperado é descartado (`dropped_out_of_order`), o link
  ressincroniza no próximo byte e a transferência atual lê `$FF`
  (exatamente uma transferência perdida por byte perdido/reordenado).
- **Timeout:** o adaptador nunca expira sozinho. Um escravo sem clock
  espera indefinidamente, como um escravo com cabo para um GB
  desligado. O timeout é decisão do jogo (a mapear na Fase 0);
  o adaptador só expõe `peer_present()` para a UI.

## Testes — 12/12 cenários PASS (13 testes Python)

`python3 -m unittest tests.test_serial_link -v` → OK.
Suíte completa: `python3 tools/run_tests.py` → **45 testes, exit 0,
OK (expected failures=1, pré-existente)**.
Harness também limpo sob `gcc -fsanitize=address,undefined`
(LeakSanitizer não roda nesta VM — ptrace bloqueado; sem valgrind).

| Cenário | Resultado | Observado |
|---|---|---|
| `master_slave_exchange` | PASS | A recebe `0x55`, B recebe `0x29`, ambos `SC.7=0`, ambos IRQ |
| `irq_0058` | PASS | Sem IRQ a 100 e 4095 ciclos; IRQ exatamente a 4096; ack limpa |
| `sc_bit7_and_mask` | PASS | SC power-on `0x7E` DMG / `0x7F` CGB; máscara de leitura |
| `ff_no_peer` | PASS | `exchange(0x29)=0xFF`, IRQ dispara, `missed_no_peer=1` |
| `loopback_sequence` | PASS | `{0x29,0x55,0x00,0xFF,0xA5,0x5A,0x81,0x7E}` 2× via loopback (16/16); par 8/8 |
| `handshake_29_55` | PASS | A=`0x55`, B=`0x29` — **hipótese, ver abaixo** |
| `disconnect` | PASS | Após desconectar: `exchange=0xFF`, escravo segue armado sem IRQ |
| `out_of_order` | PASS | Transporte reordenador (só-teste, LIFO): A=`0xFF`, 2 descartados; B completa com `0x29` |
| `cgb_fast_clock` | PASS | CGB `SC=0x83` completa em 128 ciclos; DMG precisa de 4096 |
| `slave_arms_late` | PASS | Escravo tardio perde a 1ª transferência e completa na 2ª |
| `exchange_api` | PASS | `serial_link_exchange(0x29)=0x55`; escravo completa no tick seguinte |
| `disconnect_mid_transfer` | PASS | Byte fantasma descartado (`stale_dropped=1`), transferência termina em `$FF` |

Bugs encontrados e corrigidos durante o desenvolvimento:

1. O dreno do `tick()` descartava o byte de um escravo que armou cedo
   quando o mestre ainda estava ocioso (quebrava o fluxo normal).
   Correção: drenar só quando ativo/armado; o byte espera no pipe.
2. Descartar um byte obsoleto no armamento não avançava `next_in_seq`,
   então o próximo byte do oponente parecia fora de ordem e o escravo
   perdia uma segunda transferência. Correção: o descarte no armamento
   ressincroniza `next_in_seq` para `stale.seq+1`.
3. Bug no teste (não no adaptador): `sc_disconnect` não dava ack nos
   IRQs da 1ª rodada, e um IRQ latente falhava a asserção final.

## Hipóteses (por falta do trace do DX)

- `docs/PROTOCOLO-2P-DX.md` **não existia** quando esta fase rodou
  (verificado no início e de novo no fim, 2026-12-06) — o agente
  paralelo de mapeamento ainda não o escreveu. Tudo abaixo é hipótese
  até o trace confirmar.
- Os bytes `0x29`/`0x55` são os valores do handshake do Tetris 1989,
  usados aqui só como sequência conhecida de teste. O handshake real do
  DX, o conteúdo das mensagens, a frequência e os timeouts do jogo
  serão decididos pela Fase 0.
- Assume-se um protocolo disciplinado (escravo arma, mestre inicia,
  um byte por transferência). Um escravo que re-arma antes do mestre
  iniciar mantém o **primeiro** byte no pipe (falha no 2º envio);
  no hardware venceria o byte re-armado — divergência de uma
  transferência num cenário de bug do jogo, documentada no header.
- Clock rápido CGB de 128 ciclos espelha o upstream mesmo em
  double-speed (aproximação do upstream, não re-verificada aqui).

## Achados no runtime upstream (para a Fase 2)

- `gbrt.c` só modela o **mestre**: inicia transferência em escrita
  de `SC` com `SC.7=1` e `SC.0=1` (4096 ciclos DMG / 128 rápido);
  ao completar, `SB=0xFF`, `SC.7` limpo, `IF.3` setado, e
  `on_serial_byte(ctx, outgoing)` dispara **depois** de `SB` virar
  `$FF`. Não há caminho de entrada nem modelo de escravo.
- Integração planejada (não feita aqui): **mestre** — o callback
  `on_serial_byte` entrega o byte ao transporte e escreve o byte
  recebido de volta em `ctx->io[0x01]`, sem mudar o runtime.
  **Escravo** — não há hook de escrita em `SC` no upstream; a Fase 2
  usa um shim por polling (ler `ctx->io[0x02]` por frame; se o jogo
  armou como escravo, dirigir o adaptador e devolver a conclusão em
  `ctx->io[0x01]/[0x02]/[0x0F]`) ou um callback mínimo no upstream.
  O ponteiro do adaptador pertence a `GBContext.serial` (void*).

## Não validado

- Sem teste em hardware Switch ou Ryujinx (testes host, por desenho).
- Sem ligação no binário Switch gerado / `platform_switch.*` (Fase 2).
- Sem regressão diferencial 1P com o adaptador presente (SPEC-003
  500k/500k) — precisa do binário gerado e do shim da Fase 2; com
  `transport==NULL` o adaptador se comporta exatamente como o upstream
  hoje (mestre completa, `$FF`, IRQ), que é o argumento de regressão
  neste nível.
- Transportes ldn/sockets: outra frente, em paralelo. Verificado que
  os arquivos dela (`ldn_transport.*`, `socket_transport.*`,
  `link_net.*`, `link_packet.*`, `link_config.h`, surgidos em
  `src/switch/link/` durante esta fase) consomem `transport.h` sem
  modificar os arquivos desta fase e sem símbolos conflitantes.
  Não foram escritos nem alterados aqui, e não foram validados aqui.
- `serial_link_end_frame()`: o descarte de obsoleto é uma válvula de
  segurança sem gatilho alcançável pela API pública (cancelar/completar
  sempre limpam o byte antes); mantido como defesa em profundidade,
  sem teste dedicado.
