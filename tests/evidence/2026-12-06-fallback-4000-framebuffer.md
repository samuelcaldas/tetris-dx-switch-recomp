# Fallback 004:4000 coberto + framebuffer do título — 2026-12-06

Evidência completa em `tests/evidence/2026-12-06-fallback-4000-framebuffer.json`.
Baseline: `tests/evidence/2026-12-06-gbrecomp-smoke.json` (131 fallbacks).

## 1. O que era o fallback

`004:4000` (banco MBC1 4, `LD A,($C100)` + `RST $28`, 2 instruções / 32 ciclos) é um
**trampolim de dispatch**: o `RST $28` (ROM0 `0x0028`) salta por uma jump table em
`0x4004` (`$400C`, `$40B9`, `$40EB`, `$40EB`), selecionada por `A = ($C100)`.
Ele é chamado por `CALL $4000` em ROM0 (`0x0173`, `0x0188`, `0x02EF`, `0x02FF`,
`0x0348`, `0x03C6`, `0x03D5`) com o banco 4 ativo.

O analisador emitiu `func_04_4003` e `func_04_400c`, mas **não** `func_04_4000`:
a tabela `dispatch_40`, `case 0x4000`, tinha 15 variantes de banco — sem o banco 4.
Daí `reason=bank_not_compiled`.

## 2. Como foi coberto (mecanismo oficial, sem editar C gerado)

`--add-entry-point 4:4000` no `gbrecomp` 0.1.0, regenerando em
`build/generated-tetrisdx-4000/` (o baseline foi preservado).
Resultado: `func_04_4000` existe (`funcs_11.c:12130`), funções 15.896 → 15.897,
variantes de banco no dispatch 15 → 16. Build 104/104, exit 0.

## 3. Antes / depois — números exatos

| Medida | Antes | Depois |
|---|---|---|
| Fallbacks / 1.800 frames | 131 (1 site) | **0** — `[INTERP] No interpreter fallback recorded.` |
| State (comparação semântica dos JSONs) | — | **única chave diferente: `dispatch_fallbacks` 131 → 0** |
| Frame 1800 PPM SHA-256 | `04966d67…` | `04966d67…` — idêntico |
| Frame 600 (título) PPM SHA-256 | `e2f6ffbc…` | `e2f6ffbc…` — idêntico |
| Diferencial | 500.000/500.000 | **500.000/500.000, modo estrito (`--differential-fail-on-fallback`), exit 0** |
| Repetição (run 2) | idêntica | idêntica (state e frame 1800 iguais) |

## 4. Framebuffer do título vs PyBoy (SPEC-002 AC-002.3) — PASS

Oráculo externo: PyBoy (pip, `tools/capture_pyboy_frames.py` do upstream), ROM
verificada, sem input. Comparação pairwise pixel a pixel.

- **Par exato: gbrecomp frame 650 == PyBoy frame 739 — 0/23.040 pixels
  diferentes no domínio nativo CGB (5 bits/canal).** Em 8 bits, o diff máximo é 7
  por canal (histograma só em 0–7): os dois renderizadores expandem 5→8 bits de
  forma diferente — sistemático, não é diferença de conteúdo.
- gbrecomp 700 vs PyBoy 830/860: 36 pixels, todos no bloco 6×6 do cursor
  (x45–50, y113–118) — fase do blink do cursor, não conteúdo.
- gbrecomp 600 (fade-in) não tem contraparte exata no PyBoy amostrado — fase da
  animação, não divergência.
- **Ressalva honesta:** os números de frame do PyBoy não são âncora estável —
  dois runs idênticos deram o conteúdo do frame 750 deslocado de 10 frames.
  O alinhamento foi feito por busca de conteúdo, não por número de frame.
  Offset gb→PyBoy no par exato: +89..+96 frames (o PyBoy executa o boot ROM CGB
  que o gbrecomp pula — gap documentado no `GBC.md`).
- Cursor em ENTRY é comportamento real do jogo: o PyBoy 750 também o mostra.

## 5. Start na tela-título (SPEC-002 AC-002.4) — PASS com ressalva

- Start no frame 620 (e A no mesmo timing): **não avança** até o frame 700 —
  lockout de input durante a intro/fade-in do título.
- **Start no frame 700: avançou** — frame 800 mostra a tela ENTRY
  (`NAME ENTRY / CHANGE NAME / DELETE DATA / EXIT`, abas 1/2/3, `POWER 0`,
  `TOTAL 0 LINES`).
- A AC como escrita não menciona o lockout; vale anotar isso na spec (não feito
  aqui — specs não foram editadas nesta tarefa).

## 6. Por spec

- SPEC-002: AC-002.1 PASS, AC-002.2 PASS, **AC-002.3 PASS (5-bit)**,
  **AC-002.4 PASS com ressalva**.
- SPEC-003: **AC-003.1 PASS (diferencial estrito)**, **AC-003.4 PASS (0 fallbacks)**,
  **AC-003.5 PASS (modo estrito rodado e aprovado)**.

## 7. Camada Switch (SPEC-010) — desbloqueada

Runtime de desktop validado fallback-free + diferencial estrito + framebuffer
verificado + Start provado. O próximo trabalho é trocar `platform_sdl.cpp` por
`platform_switch.cpp` (libnx/SDL2 Switch, save por perfil, lifecycle) — não
revalidar o jogo.

Suíte do projeto: `python3 tools/run_tests.py` — exit 0, 12 testes, OK
(4 expected failures, os mesmos de antes).
