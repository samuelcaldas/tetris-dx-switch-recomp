# Protocolo link 2P — Tetris DX (World) (SGB Enhanced)

> **Fase 0 — mapa do protocolo serial do modo VS 2P do Tetris DX.**
> ROM: `Tetris DX (World) (SGB Enhanced) (GB Compatible).gbc`, 512 KiB,
> SHA-256 `d349dc93…40a9e`, MBC1+RAM+BATTERY, 8 KiB SRAM.
> Método: spec-driven + TDD. Cada byte/tabela abaixo indica sua evidência:
> **DINÂMICO** = observado num trace PyBoy (logs em
> `logs/2p-trace-2026-12-06/`), **ESTÁTICO** = decodificado do ROM por
> desassembly (não observado em jogo), **NÃO VERIFICADO** = hipótese ou
> trecho não alcançado pelo trace. Nada aqui foi inventado: o que não foi
> traceado está marcado como tal.
>
> **Nunca distribuir/committar a ROM, um save real, ou NRO com ROM embutida.**

## 0. Resumo executivo

O DX **não** usa o protocolo do Tetris de 1989. O transporte é o mesmo
fio (serial link do Game Boy, 4-byte blocks), mas os bytes, as fases e a
estrutura são diferentes:

| Item | 1989 (hipótese) | DX (traceado) |
|---|---|---|
| Handshake | `0x29`/`0x55` | `0xDD` (escuta) / `0xFE` (mestre) |
| Música | `0x1C–0x1F` + confirm `0x50` | `$10/$20/$30` (mestre escolhe) + `$F0/$FE`, `$0E/$FF` |
| Dificuldade | `0x00–0x05` + `0x60`/`0x55` | **não existe tela separada**; é o LEVEL (`$02`/`$03`) na tela pré-round |
| Peças pré-round | 256 peças + 100 bytes de lixo + magic `0x30,0x00,0x02,0x02,0x20` | **não há** troca de sequência de peças; há troca de **nomes** (10 bytes) + sync por nonce |
| Durante o jogo | altura da pilha (1 byte/transfer) | mensagem de 3 bytes `[lixo, altura, pausa]` por bloco |
| Pausa | `0x94` (ack `0x00`/`0xFF`) | byte2 `$81` (pedido) / `$82` (ack) / `$83` (retomar) |
| Vitória/derrota | `0x77` / `0xAA` | **não verificado** (byte2 `1..127` → `$C107` é o mecanismo; valores exatos não traceados) |
| Fim de round | `0x34` depois `0x43` | **não verificado** (jogo travou antes de um top-out limpo nos traces) |
| Match | primeiro a 4 rounds | **não verificado**; tela mostra 5 estrelas por jogador; estático sugere primeiro a 3 (`$DB2F` vs 3) |
| Tabela de lixo | single/double/triple/Tetris → ? | **estático**: 1→0, 2→1, 3→2, 4→4 (código `$430A`; sem confirmação dinâmica) |

O fluxo completo (confirmado dinamicamente, do título ao round):

```
título (link init $DD, escravo)
  → Start em 2PLAYER: envia $FE (vira mestre)
  → sync título estado 4: [1,0,0] ↔ [2,0,0]
  → entrada de nome (main state 3): confirma → estado 6 (ping [1,0,0]/8f)
  → troca de nomes (estado 7): 5× [b0,b1,1] (10 bytes, nome em tiles)
  → tela VS/música (main state 10): mestre escolhe música ($10/$20/$30),
    A=$F0 (VS) / B=$F1 (EXCHANGE), confirma $0E/$0F
  → pré-round (main state 12): "PUSH START", LEVEL ($02/$03),
    Start → ping [1,0,0]/8f, peer responde $01/$0F → [4,0,0]
  → sync nonce (bank 1 $AC0F 0/1): [nonce=$C0A9, $0A, 0] ↔ [nonce, $0B, 0]
  → ready ($6941): [0, $0C, 0] ↔ [0, $0D, 0]
  → jogo ($AC0F=3): [lixo, altura, pausa] por bloco
```

## 1. Transporte (fio) — DINÂMICO

### 1.1 Formato do bloco

```
[0x00, m0, m1, m2]      4 bytes por bloco; 0x00 = byte de sincronia
[0x00, 0x00, 0x00, 0x00]  bloco idle (nenhuma mensagem)
```

- O motor serial (bank 0, `$0B47–$0DFB`) transfere blocos de 4 bytes:
  `$D21B` = comprimento do bloco (3 durante o handshake, **4 depois**).
- O receptor descarta `$D200` (sync) e enfileira `$D201–203` como a
  mensagem de 3 bytes. Trios `[0,0,0]` não são enfileirados.
- `$D209` nunca é escrito (fica 0) e fornece o byte de sync do próximo bloco.
- O loop principal (bank 0 `$026E–$028E`) bombeia `$0CF0` (entrega),
  `$0C6B` (enfileira) e `$0BAA` (kick) **uma vez por iteração** (~1/frame).

### 1.2 Alternância mestre/escravo

- Não há um mestre fixo: o lado que inicia um transfer é o mestre
  daquele transfer (`SC=$81`); o outro lado escuta (`SC=$80`).
- O timer ISR (`$0C5C`, one-shot ~0,32 ms: `TIMA=$EB`, 21 ticks @ 65536 Hz)
  e o kick (`$0BAA`) alternam o clock. **ESTÁTICO** para o valor exato;
  **DINÂMICO**: alternância confirmada no trace (KICK master / TIMER master
  / PEER-CLOCK se alternando).
- Taxa observada na emulação: ~2 frames por bloco (o peer do trace clocka
  1×/frame). No hardware real o pacing do timer (~0,32 ms/transfer) é
  mais rápido — a diferença de taxa é artefato da emulação, não do protocolo.

### 1.3 Registradores e WRAM do motor serial

| Endereço | Papel |
|---|---|
| `SB $FF01` / `SC $FF02` | dados / controle serial |
| `$D200–203` | bloco recebido (sync + 3 bytes) |
| `$D206–209` | bloco a enviar (`$D209`=0, sync) |
| `$D20C–0E` | trio recebido entregue (staged) |
| `$D211–213` | trio a enviar (staged) |
| `$D216` | toggle mestre/escravo |
| `$D217` | link estabelecido (0=handshake, 1=dados) |
| `$D218` | "recebi `$DD`" (lado mestre) — 1=mestre, 0=escravo |
| `$D219` | transfer em andamento |
| `$D21A` | índice do bloco (0..`$D21B`) |
| `$D21B` | comprimento do bloco (3→4 após handshake) |
| `$D21C` | magic `$DD` |
| `$D21E/$D220`, `$D222` | fila de envio (write/read ptr, não-vazia) |
| `$D223/$D225`, `$D227` | fila de recepção (write/read ptr, não-vazia) |

Funções-chave (bank 0): `$0B47` link init, `$0B79` link off,
`$0B8B` envia `$FE` como mestre, `$0BAA` kick, `$0BC3` ISR serial,
`$0C5C` ISR timer, `$0C6B` enfileira, `$0C9A` reabastece envio,
`$0CCB` desenfileira recepção, `$0CF0` entrega recepção.
`$0D26` (bulk transfer) existe no ROM mas **nenhum chamador foi encontrado**
— possivelmente código morto; o jogo usa o pump por frame.

## 2. Handshake / mestre-escravo — DINÂMICO

Evidência: `run-master2` (jogo mestre), `run-slave` (jogo escravo).

1. **Link init automático no título** (frame ~684): `$0B47` — limpa
   `$D000–$D23F`, `$D21B=3`, `SB=$DD`, `$D21C=$DD`, `SC=$80` (escravo),
   timer `TIMA/TMA=$EB`, `TAC=$02`, `IE |= $0C`. O jogo fica em
   `$C0A8=3` (espera de link) como escravo, `SB=$DD`, sem nunca completar
   um transfer sozinho.
2. **Quem aperta Start primeiro vira mestre.** No menu, cursor em 2PLAYER
   + Start → `$0B8B`: `SB=$FE`, `SC=$81` (mestre).
3. **Mestre** recebe `$DD` (o `SB` do escravo) → `$D217=1`, `$D218=1`,
   `$D216=1`, `$D21B=4`, `SB=$00`, `SC=$80`. Confirmado em `run-master2`
   (frame 750).
4. **Escravo** recebe `$FE` → `$D217=1`, `$D218=0`, `$D216=0`, `$D21B=4`.
   Confirmado em `run-slave` (frame 801; o peer apertou Start no frame 800).
5. Depois do handshake, a fase de dados começa com `SB=$00` (sync).

> **Difere de 1989:** os bytes são `$DD`/`$FE`, não `0x29`/`0x55`.
> Não há `0x29`/`0x55` em lugar nenhum do handshake do DX.

### 2.1 Quirk de navegação (título) — DINÂMICO

Com SRAM zerada (sem records), `$DB20=2` (setado no boot por `$3223`
quando `SRAM $A040–42` são todos zero) **trava o cursor** do menu
(`$4286` dá `RET NZ` se `$DB20!=0`); `$DB20` nunca é limpo no ROM.
Com cursor travado em ENTRY, Start vai para a tela de records, não para 2P.
Workaround usado só no emulador (poke de RAM, nenhum arquivo tocado):
`--poke 710:DB20:00` destrava o cursor (Up move 2→1 = 2PLAYER).

## 3. Sync do título (estado 4) — DINÂMICO

Evidência: `run-master2`, `run-s4`, `run-slave`. Handler bank 5 `$419F`.

- Ambos os lados enviam `[1,0,0]` (o primeiro envio acontece na primeira
  iteração com `$D20C==0` e `$DB2B==0`).
- Receber `N` (não-zero) → responde `[N+1,0,0]` e vai para o estado `N+1`
  (`$D211=$D20C+1`, `$C0A8=$D20C+1`). Na prática: receber `[1,0,0]` →
  responde `[2,0,0]` → estado 2 (transição).
- **Timeout:** 32 iterações do loop principal com respostas todas zero
  (~0,54 s) → `$C0A8=2`, `$DB00=3`, volta ao título e o link é
  reinicializado (`$D21B=3`, `$D217=0`, `SB=$DD` de novo). Confirmado em
  `run-master2` (frame 784, `$DB2B=32`).
- O estado 2 (`$412B`) espera `$FF90==$FF` e então seta o main state
  `$C0A0` pela tabela `$4172` indexada por `$DB00` (1→3 = tela de nome).

## 4. Entrada de nome (main state 3) — DINÂMICO

Evidência: `run-s4`, `run-name`, `run-name3`, `run-name7`.
Tela: `GUEST / POWER / TOTAL / LINES / CHANGE NAME` (o nome padrão é
`GUEST`; `$DB2B` conta até 6 = debounce de 6 frames antes de aceitar input).

### 4.1 Confirmação local → estado 6

Handler `$4713`/`$47E2`: A ou Start → `$D211=1`, `$DB2A=1`, `$C0A8=6`.
(O nome em `$DB50` já foi copiado para `$AB00`, 8 bytes, no confirm.)

### 4.2 Estado 6 — ping de "nome confirmado" (`$45C0`) — DINÂMICO

O jogo envia `[1,0,0]` **a cada 8 frames** (`frame%8==0`) enquanto espera:

| Recebido (`$D20C`) | Resposta | Próximo estado |
|---|---|---|
| `1` | `[4,0,0]` | 7 (troca de nomes) |
| `2` | `[3,0,0]` (`$DB24=3`) | 2 (transição) |
| `3` | — | 2 (transição) |
| `4` | — | 7 (troca de nomes) |
| `0`/outro | `[1,0,0]` a cada 8f | fica em 6 |

Confirmado em `run-name3` (peer respondeu `[4,0,0]` ao ping → estado 7
no frame 956) e `run-name` (sem resposta, o jogo pingou `[1,0,0]` a cada
8 frames por 650+ frames, 83 vezes).

### 4.3 Troca de nomes (estado 7, `$4608`) — DINÂMICO

Cada lado envia **5 mensagens** `[b0, b1, 1]` (byte2=`1` = marcador),
lendo 2 bytes por vez de `$AB00` (10 bytes: nome de 8 bytes + 2 zeros).
O receptor guarda em `$AB10` (10 bytes) quando `$D20E==1`.
Quando `$DB6A==5` (enviei) **e** `$DB6B==5` (recebi) → `$C0A8=2` →
main state 10 (tela VS/música).

**Bytes observados** (`run-name7`, frames 961–969):

```
jogo ("GUEST") -> peer:
  [$86, $94, 1]  [$84, $92, 1]  [$93, $7F, 1]  [$7F, $7F, 1]  [$00, $00, 1]
peer ("PEER") -> jogo:
  [$8F, $84, 1]  [$84, $91, 1]  [$7F, $7F, 1]  [$7F, $7F, 1]  [$00, $00, 1]
```

O nome é enviado como **índices de tile = ASCII + `$3F`**:
`G=$86, U=$94, E=$84, S=$92, T=$93, P=$8F, R=$91`, branco=`$7F`.
Confirmado também na SRAM: `$AB00=86 94 84 92 93 7F 7F 7F 00 00`,
`$AB10=8F 84 84 91 7F 7F 7F 7F 00 00`.
A tela seguinte mostra `GUEST VS PEER` — a troca funciona.

> **Difere de 1989:** não há troca de 256 peças nem 10 linhas de lixo
> aqui; o que é trocado são os **nomes** (10 bytes).

## 5. Tela VS / música (main state 10, `$5AE7`) — DINÂMICO

Evidência: `run-name7`, `run-music`, `run-vs`. Tela: `GUEST VS PEER`,
botões `VS` e `EXCHANGE`, `MUSIC: A-TYPE / C-TYPE / OFF`.

### 5.1 Escolha de música (só o mestre) — ESTÁTICO + parcial DINÂMICO

- Handler `$5D08` (só roda se `$D218!=0`, mestre): Up/Down muda `$DB07`
  e envia `[($DB07+1)<<4, 0, 0]` = **`$10` / `$20` / `$30`**
  (0=A-TYPE, 1=C-TYPE, 2=OFF, por `$5C80`: receptor faz
  `$DB07=(valor>>4)-1`). O escravo espelha a escolha; não pode mudar.
- **Não confirmado dinamicamente:** no meu run o Down foi bloqueado pela
  condição `($AB08 & $AB18)!=0` (ambos 0 com os nomes usados) e o Up não
  faz nada com `$DB07==0`; a música ficou em A-TYPE (`$DB07=0`). Os bytes
  `$10/$20/$30` são do código, não de um trace de mudança de música.

### 5.2 VS / EXCHANGE (estado 3, `$5C35`) — DINÂMICO

O mestre aperta A ou B; o byte vai no **byte0** da mensagem:

| Ação do mestre | Envia (repetido a cada 8f) | Escravo recebe → responde | Escravo vai para |
|---|---|---|---|
| A (VS) | `[$F0,0,0]`, `$DB25=$F0` | `$F0` → `[$FE,0,0]` | estado 4 se `$DB07==0`, senão estado 2 |
| B (EXCHANGE) | `[$F1,0,0]`, `$DB24≠0` | `$F1` → `[$FF,0,0]`, `$DB24=$FF` | estado 2 |

Confirmado em `run-music`: A no frame 1150 → jogo enviou `[$F0,0,0]`
(f1154), peer respondeu `[$FE,0,0]`, jogo recebeu `$FE` (f1156) →
estado 4 (f1157, pois `$DB07==0`).

Outros recebidos no estado 3 (`$5C35`): `$FE` → se `$DB07!=0` vai para
estado 2, senão limpa `$DB2A/$DB2B/$DB25` e vai para estado 4;
`$FF` → estado 2; `$10`/`$20` → `$DB07=0/1` (espelha música).

### 5.3 Confirmação (estado 4, `$5CB7`) — DINÂMICO

Handler `$5D6C` (só mestre): A → envia `[$0E,0,0]`; B → `[$0F,0,0]`.

| Escravo recebe | Responde | Vai para |
|---|---|---|
| `$0E` | `[$FF,0,0]` | estado 2 |
| `$0F` | `[$FE,0,0]` | estado 3 |
| `$FE` | — | estado 3 (`$DB2A=0`) |
| `$FF` | — | estado 2 |

Confirmado em `run-vs`: A no frame 1300 → jogo enviou `[$0E,0,0]`
(f1304), peer respondeu `[$FF,0,0]`, jogo recebeu `$FF` (f1306) →
estado 2 (f1307) → main state 12 (f1324, `$AC0A=4`).

A função exata de `EXCHANGE` (`$F1`/`$0F`) não foi determinada
(trocar música? trocar lados?) — **NÃO VERIFICADO**.

## 6. Pré-round (main state 12, `$6428`) — DINÂMICO

Evidência: `run-vs`, `run-start`, `run-start2`.
Tela: `GUEST LV0 WIN0 ☆☆☆☆☆ VS PEER LV0 WIN0 ☆☆☆☆☆ / PUSH START`
(5 estrelas por jogador; LV e WIN zerados no round 1).

### 6.1 LEVEL (`$AB21`) — ESTÁTICO (bytes) + parcial DINÂMICO

- Receber `$02` → `$AB21++`; receber `$03` → `$AB21--`
  (handlers `$64CA`/`$64D3` e `$6519`/`$6521`). É o "nível" da tela.
- Quem envia `$02`/`$03` (provavelmente o mestre, com Up/Down na tela
  pré-round) **não foi traceado dinamicamente** — nenhum `$02`/`$03`
  foi enviado ou recebido nos runs.

### 6.2 PUSH START (estado 4, `$64E0`) — DINÂMICO

- Jogador local aperta Start → estado 4; o jogo passa a enviar
  `[1,0,0]` **a cada 8 frames**.
- O peer responde `$01` ou `$0F` → o jogo responde `[4,0,0]` e vai
  para o estado 2 → main state 6 (início do round, sync bank 1).
  Receber `$04` → estado 2 direto (sem responder).
- Confirmado em `run-start2`: Start no frame 1500 → ping `[1,0,0]`
  (f1504), peer respondeu `[1,0,0]` (f1508), jogo recebeu `$D20C=1`
  (f1506) → estado 2 (f1507) → main state 6 (f1524) → `$AC0F=1`,
  `$C0A9=$9B` (f1525).

## 7. Sync de início de round — nonce (bank 1 `$40C9`/`$40F1`) — DINÂMICO

Evidência: `run-start2`, `run-round2`, `run-play`.

- **Mestre** (`$D218!=0`, `$AC0F=0` → `$40C9`): gera o nonce
  `$C0A9 = DIV | $80` (bit 7 sempre setado; valores observados `$9B`,
  `$9A` — variam por run, pois dependem do DIV no instante) e vai para
  `$AC0F=1`.
- **Mestre** (`$AC0F=1` → `$40F1`): envia **`[$C0A9, $0A, $00]`**
  repetidamente (a cada bloco) e espera `$D20D==$0B`.
- **Escravo** (`$410A`): receber byte1==`$0A` → guarda
  `$C0A9=$D20C` (o nonce do mestre), responde byte1=`$0B` → `$AC0F=2`.
- **Mestre** receber byte1==`$0B` → `$AC0F=2` (sync feito).
- Confirmado em `run-round2`: jogo enviou `[$9A,$0A,$00]` (f1530+),
  peer respondeu `[$9A,$0B,$00]` (eco do nonce), jogo recebeu
  `$D20C=$9A,$D20D=$0B` (f1532) → `$AC0F=2` (f1533).
- O byte0 da resposta do escravo é **ignorado** pelo mestre (só `$D20D`
  é lido); eu ecoei o nonce. O que um escravo real envia no byte0
  **não foi verificado**.
- Depois do sync, `$C0A9` muda a cada frame (154→162→168→173):
  é reutilizado (provavelmente como seed/contador da sequência de peças).
  O mecanismo exato da sequência de peças **não foi traceado**.

> **Difere de 1989:** não há "start magic" `0x30,0x00,0x02,0x02,0x20`
> nem 256 peças transmitidas; o sync é um nonce de 1 byte + `$0A`/`$0B`.

## 8. Ready handshake (`$6941`) — DINÂMICO

Evidência: `run-round2`, `run-play`.

- **Mestre** (`$AC0F=19`, após `$6910`): envia **`[0, $0C, 0]`**
  repetidamente (byte1=`$0C` = "pronto").
- **Escravo** receber byte1==`$0C` → responde byte1=`$0D`: `[0, $0D, 0]`.
- **Mestre** receber byte1==`$0D` → `$AC0F=3` (**o jogo começa**,
  as peças caem).
- Confirmado em `run-play`: jogo enviou `[0,$0C,0]` (f1568+), peer
  respondeu `[0,$0D,0]`, jogo recebeu `$D20D=$0D` (f1570) → `$AC0F=3`
  (f1571). `$C0A0=5` (main state 5 = motor do jogo, bank 1 `$4000`).

## 9. Durante o jogo — DINÂMICO

Evidência: `run-play`, `run-play3`, `run-topout`, `run-pause`.
Estado: `$C0A0=5`, `$AC0A=4`, `$AC0F=3` (jogo), com ciclos
`$AC0F 3→4→5→3` a cada peça travada (~1 peça/800f sem input;
mais rápido com Down segurado).

### 9.1 Mensagem por bloco: `[lixo, altura, pausa]`

O jogo envia **uma mensagem por bloco** (função bank 1 `$5029`/`$507F`,
uma vez por iteração do loop principal):

| Byte | Nome | Valor — DINÂMICO |
|---|---|---|
| byte0 (`$D211`) | lixo a enviar | `$ACD5` (0 quando não há); cancelado contra o lixo recebido `$ACD2` (lógica de mínimo em `$5029`/`$508B`) |
| byte1 (`$D212`) | altura da pilha | `0` quando não muda; **`$80 \| altura`** quando muda |
| byte2 (`$D213`) | pausa / comando | `0` idle; `$81/$82/$83` pausa (ver §10); `1..127` (bit7 limpo) → comando de estado (ver §9.3) |

**Altura observada:** `[0, $82, 0]` (altura 2, f2446), `[0, $83, 0]`
(altura 3, f3266), `[0, $85, 0]` (altura 5, f3980) — a pilha cresce
conforme as peças travam sem input; a altura só é enviada na mudança
(com bit7 setado). A altura é `$AF98` vs `$AF99` (atual vs anterior).

**Byte2=`1` observado uma vez** (`[0,0,1]`, f9258, `run-play3`) —
um sinal de estado não identificado (possível lock de peça / level).
**NÃO VERIFICADO** o significado exato.

### 9.2 Recepção (`$4000`, `$AC0A==4` e `$AC0F` em 3..9) — DINÂMICO (estrutura) + ESTÁTICO (detalhes)

```
byte0 ($D20C) != 0  →  $ACD2 += byte0   (lixo recebido; delay $0034)
byte1 ($D20D) bit7  →  $ACD1 = $ACD0 (altura anterior do oponente)
                       $ACD0 = byte1 & $7F (altura do oponente)
byte2 ($D20E) 1..127, bit7 limpo → $C107 = byte2; salta p/ dispatch $AC0F
byte2 == $81         →  pausa (ver §10)
```

- O lixo recebido é inserido na pilha por `$5C66` (quando o timer
  `$AF9B` expira): insere `min($ACD2, 4)` linhas e zera `$ACD2`.
- A altura do oponente (`$ACD0`) alimenta o mini-campo do oponente na tela.

### 9.3 Tabela de lixo — ESTÁTICO (código `$430A`; sem confirmação dinâmica)

```asm
430A: A = $AC62            ; linhas limpas neste lock
430D: CP $04; JR Z,$431D
4311: DEC A; $ACD5 = A     ; $ACD5 = $AC62 - 1
431D: $ACD5 = A            ; $AC62 == 4 → $ACD5 = 4
4326: $AC0F = 7
```

| Linhas limpas (`$AC62`) | Lixo enviado (`$ACD5` = byte0) |
|---|---|
| 1 (single) | **0** |
| 2 (double) | **1** |
| 3 (triple) | **2** |
| 4 (Tetris) | **4** |

**Atenção:** esta tabela é decodificação de código (sequência curta e
inequívoca), **não** foi confirmada dinamicamente: em 12000 frames de
jogo heurístico (Down segurado + Left/Right alternando) nenhuma linha
foi limpa (`LINES=0`, `$ACD5` sempre 0). Para confirmar dinamicamente
falta um bot que jogue de fato (leia o campo e posicione as peças) ou
um setup de campo — trabalho futuro, fora desta fase.

## 10. Pausa — DINÂMICO

Evidência: `run-pause`. Bytes no **byte2** da mensagem.

| Evento | Enviado | Efeito local |
|---|---|---|
| Start no jogo (inicia pausa) | `[0,0,$81]` | `$AC05=1` |
| Peer responde | `[0,0,$82]` (ack) | `$AC05=2` (pausado) |
| Start de novo (retoma) | `[0,0,$83]` | `$AC05=3→0` (despausado) |

Confirmado: Start em f2000 → jogo enviou `[0,0,$81]` (f2004),
peer respondeu `[0,0,$82]`, jogo recebeu `$D20E=$82` (f2006) →
`$AC05=2` (f2007). Start em f2300 → jogo enviou `[0,0,$83]`
(f2304), `$AC05=0` (f2301), jogo retomou (peça travou em f2740–2743).

**Receber pausa (peer iniciou) — ESTÁTICO** (`$5145`): receber `$81` →
`$AC05=1`, `$C109=1`, responde `[0,0,$82]`; receber `$82` →
`$C10A=0`, `$C10B=$28`. Não testado dinamicamente (o peer nunca
iniciou a pausa nos runs). `$C105/$C106/$C107 != 0` bloqueiam a pausa
(o jogo está numa sequência de fim de round).

> **Difere de 1989:** pausa é `$81/$82/$83` no byte2, não `0x94`.

## 11. Fim de round / match — NÃO VERIFICADO (dinamicamente)

O que se sabe (estático + tela):

- **Estrelas:** a tela pré-round mostra 5 estrelas por jogador.
  O código compara `$DB2F` com 3 no caminho `$412B` — sugere
  **primeiro a 3 estrelas vence o match** — **NÃO VERIFICADO**.
- **Mecanismo de fim de round:** byte2 `1..127` (bit7 limpo) → `$C107`
  (ver §9.2). `$C105/$C106/$C107` são flags de fim de round que
  bloqueiam a pausa (`$5145`). O peer usa byte2 para levar o jogo
  aos estados `$AC0F 9–15` (`$439A` e seguintes = sequência de fim
  de round). **Quais valores de byte2 significam vitória/derrota
  não foram traceados.**
- **Top-out:** `$41CF` seta `$C119=$80` quando `$ACD0` (altura do
  oponente) `>= 18` → `$AC0F=9` (caminho de game over). A condição de
  vitória do round (30 linhas? oponente estourar?) **não foi
  confirmada dinamicamente**.
- **Trava observada:** em `run-topout` (20000 frames) o campo encheu
  e o jogo parou de travar peças depois do fim do input (f12000):
  campo congelado, `TIME` avançando, `$AC0F=3`, nenhuma mensagem
  não-zero, nenhum fim de round. A causa exata (top-out sem o peer
  enviar o byte certo? peça sem spawn?) **não foi determinada**.
  Com um peer que só manda `[0,0,0]`, o jogo não chega sozinho a um
  fim de round limpo.

> **Difere de 1989:** vitória `0x77` / derrota `0xAA`, `0x34`/`0x43`,
> "primeiro a 4 rounds" e "30 linhas" **não aparecem** no DX; o
> mecanismo é outro (byte2 → `$C107`, estrelas, `$C119`).

## 12. Sem oponente — DINÂMICO

Evidência: `run-nopeer` (peer=none, 1700 frames).

- O jogo inicia o link (`SB=$DD`, escravo) e, com Start em 2PLAYER,
  envia `$FE` como mestre. **Sem peer, ele lê `$FF`** (o valor que o
  PyBoy retorna sem contraparte) e responde `$DD` uma vez; `$D217`
  fica 0 — o handshake nunca completa.
- **Timeout do estado 3 (`$4316`): 768 iterações** do loop principal
  (~12,8 s a 60 fps) após o último botão apertado (qualquer botão
  zera `$DB2E/$DB2F`).
- Ao expirar: link off (`SB=$00`, `$C0A8=2`) e volta ao título
  (`$C0A0=15/1`). **Sem mensagem de erro** — a tentativa de 2P é
  abandonada silenciosamente.
- Confirmado: Start em f750 → `LINKOFF $00` em f1517 (768 frames depois).

## 13. Cabo desplugado no meio do jogo — DINÂMICO

Evidência: `run-drop` (peer desplugado no frame 2000, no meio do round).

- O motor serial **trava no meio de um bloco**: `$D219=1`
  (transfer em andamento), `$D21A` congelado, `tx`/`rx` congelados
  (2480/2478). O jogo fica esperando o clock do peer num transfer
  escravo que nunca completa; `$0BAA` não inicia outro transfer
  enquanto `$D219!=0`. A fila de envio acumula.
- No instante do desplugue o jogo leu `$FF` uma vez (byte2=`$FF` em
  f2000 — inofensivo, pois bit7 setado não é comando `$C107` nem
  pausa). Se o `$FF` caísse no byte0 (lixo) ou byte1 (altura com bit7),
  poderia corromper `$ACD2`/`$ACD0` — **risco anotado, não observado**.
- **O jogo NÃO detecta a desconexão:** não há timeout, erro, nem
  volta ao título. O jogo local continua normalmente (peças caem e
  travam, `TIME` avança, `$AC0F 3→4→5→3` em f2439–2442). O campo do
  oponente congela (sem novos dados de altura). Na prática, vira um
  "single-player com link morto".

## 14. Timeout / delays observados

| Onde | Valor | Evidência |
|---|---|---|
| Estado 3 título (espera de link) | 768 iterações ≈ 12,8 s | DINÂMICO (`run-nopeer`, f750→f1517) |
| Estado 4 título (sync `1`/`2`) | 32 iterações ≈ 0,54 s | DINÂMICO (`run-master2`, `$DB2B=32`) |
| Nome estado 6 (ping `[1,0,0]`) | a cada 8 frames | DINÂMICO (`run-name`) |
| Música `$F0`/`$F1` (re-envio) | a cada 8 frames | ESTÁTICO (`$5C5A`/`$5C6D`) |
| Pré-round Start (ping `[1,0,0]`) | a cada 8 frames | DINÂMICO (`run-start`) |
| Nonce `[nonce,$0A,0]` / ready `[0,$0C,0]` | a cada bloco (repetido até ack) | DINÂMICO |
| In-game `[lixo, altura, pausa]` | 1 mensagem por bloco | DINÂMICO |
| Transfer inter-bloco (timer) | ~0,32 ms one-shot | ESTÁTICO (`$0C5C`, `TIMA=$EB`) |
| Delay pós-limpeza de linha | `$0023`/`$0024` (35/36) | ESTÁTICO (`$4315`/`$4320`, `$3F0C`) |
| Delay lixo recebido | `$0034` (52) | ESTÁTICO (`$401F`, `$3F0C`) |

## 15. 1989 vs DX — tabela completa

| # | Item | 1989 (blog.gbplay.io) | DX (este mapa) | Status |
|---|---|---|---|---|
| 1 | Handshake bytes | `0x29`/`0x55` | `$DD` (escuta) / `$FE` (mestre) | **diferente** (DINÂMICO) |
| 2 | Quem inicia | — | quem aperta Start primeiro vira mestre | **diferente** (DINÂMICO) |
| 3 | Música (escolha) | `0x1C–0x1F` | `$10/$20/$30` (só mestre) | **diferente** (ESTÁTICO; sem trace de mudança) |
| 4 | Música (confirm) | `0x50` | `$F0`→`$FE`, `$0E`→`$FF` | **diferente** (DINÂMICO) |
| 5 | Dificuldade | `0x00–0x05` + `0x60`/`0x55` | não existe; LEVEL `$02`/`$03` no pré-round | **diferente** (ESTÁTICO) |
| 6 | Peças pré-round | 256 peças | nenhuma troca de peças; troca de **nomes** (10 B) | **diferente** (DINÂMICO) |
| 7 | Lixo inicial | 100 bytes (10 linhas) | nenhum lixo inicial trocado | **diferente** (DINÂMICO) |
| 8 | Start magic | `0x30,0x00,0x02,0x02,0x20` | nonce `[$C0A9,$0A,0]` ↔ `[nonce,$0B,0]` + ready `$0C`/`$0D` | **diferente** (DINÂMICO) |
| 9 | Durante o jogo | altura (1 byte) | `[lixo, altura, pausa]` (3 bytes/bloco) | **diferente** (DINÂMICO) |
| 10 | Altura | byte direto | `0` se não muda; `$80\|altura` se muda | **diferente** (DINÂMICO) |
| 11 | Tabela de lixo | — | 1→0, 2→1, 3→2, 4→4 | **estático** (código `$430A`) |
| 12 | Pausa | `0x94` (ack `0x00`/`0xFF`) | byte2 `$81`/`$82`/`$83` | **diferente** (DINÂMICO) |
| 13 | Vitória / derrota | `0x77` / `0xAA` | byte2 `1..127` → `$C107`; valores exatos não traceados | **não verificado** |
| 14 | Fim de round | `0x34` depois `0x43` | estados `$AC0F 9–15`; bytes exatos não traceados | **não verificado** |
| 15 | Fim de round (ack) | `0x60` ack `0x27` depois `0x79` | não traceado | **não verificado** |
| 16 | Match | primeiro a 4 rounds | 5 estrelas; estático sugere primeiro a 3 | **não verificado** |
| 17 | Vitória do round | 30 linhas ou oponente estoura | `$C119=$80` se altura oponente `>=18`; resto não traceado | **não verificado** |
| 18 | Sem oponente | — | lê `$FF`; timeout 768f (~12,8 s) → título, sem erro | **diferente** (DINÂMICO) |
| 19 | Desconexão | — | motor trava mid-bloco; jogo continua, sem detecção | (DINÂMICO) |

## 16. Como reproduzir os traces

Harness: `logs/2p-trace-2026-12-06/scripts/trace_2p.py` (PyBoy 2.9.0,
venv `/tmp/pyboy-venv`; ROM de trabalho em `/tmp/t2p-work/rom.gbc` —
nunca em `rom/original/`). O peer é um modelo Python do mesmo motor
(blocos de 4 bytes, handshake `$DD`/`$FE`, alternância de mestre) com
regras reativas (`--peer-rules` JSON: `on`/`send`/`once`/`min_frame`;
`null` = curinga; `null` em `send` = ecoa o byte recebido).

```bash
# handshake como mestre + sync título (estado 4)
python3 scripts/trace_2p.py ROM --frames 1100 --peer listen \
  --input scripts/input-master2.txt --poke 710:DB20:00 \
  --peer-rules scripts/rules-s4.json --outdir run-s4
# ... até o round (regras cumulativas em scripts/rules-*.json)
```

Runs (cada um com `serial.log`, `messages.log`, `state.csv`, `shots/`):
`run-boot`, `run-boot2`, `run-master`, `run-master2`, `run-s4`,
`run-name`, `run-name2`, `run-name3`, `run-name7`, `run-music`,
`run-vs`, `run-start`, `run-start2`, `run-round`, `run-round2`,
`run-play`, `run-play2`, `run-play3`, `run-topout`, `run-nopeer`,
`run-slave`, `run-drop`, `run-pause`, `run-dbg`, `run-dump`.
Desassembly: `logs/2p-trace-2026-12-06/disasm/` (`gbdis.py`).

> Nota de fidelidade: o PyBoy não expõe o `SB` escrito pelo jogo via
> `memory[0xFF01]` (sempre lê `$FF`); o harness captura o byte de saída
> no `LDH ($01),A` (lendo o registrador A) e injeta o byte do peer
> sobrescrevendo A logo após o `LDH A,($01)` do ISR. Sem isso, o trace
> não funciona. Detalhes no cabeçalho de `trace_2p.py`.

## 17. Itens não verificados (e por quê)

1. **Tabela de lixo dinamicamente** (§9.3): nenhum line clear em 12000
   frames de jogo heurístico. Falta um bot que jogue (ler campo +
   posicionar peças) ou um setup de campo por poke.
2. **Fim de round / vitória / derrota / estrelas / match**: o jogo
   travou (campo cheio, peças pararam) antes de um top-out limpo nos
   runs longos; o peer scriptado só manda `[0,0,0]` no jogo, então o
   jogo nunca recebeu o byte2 de fim de round. Falta um peer que jogue
   de verdade (ou que envie byte2 = estado de fim de round) e um run
   até o top-out.
3. **Mudança de música (`$10/$20/$30`)**: Down bloqueado pela condição
   `($AB08 & $AB18)!=0` com os nomes usados; falta um run como
   escravo recebendo `$10`/`$20` do peer-mestre, ou com nomes que
   satisfaçam a condição.
4. **Função de EXCHANGE (`$F1`/`$0F`)**: o botão existe; o efeito
   (trocar música? lados?) não foi observado.
5. **Byte0 da resposta do escravo no nonce** (`[?, $0B, 0]`): o mestre
   ignora; o valor real de um escravo de verdade não foi observado.
6. **Sequência de peças compartilhada ou não**: `$C0A9` é reutilizado
   após o nonce (muda a cada frame), sugerindo seed de RNG; mas se as
   peças são iguais nos dois lados (e como) não foi traceado.
7. **Byte2=`1` no jogo** (`[0,0,1]`, f9258): sinal de estado não
   identificado.
8. **Bulk transfer `$0D26`**: existe no ROM, nenhum chamador encontrado;
   provavelmente morto, mas não provado.
9. **Acessos diretos a SB/SC fora do bank 0** (bank 5 e 11, banks 29/30/31):
   não investigados; podem ser SGB ou outro uso do serial.
