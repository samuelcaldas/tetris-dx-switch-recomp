# Smoke gbrecomp — Tetris DX — 2026-12-06

Evidência completa em `tests/evidence/2026-12-06-gbrecomp-smoke.json`. Este arquivo é o resumo legível.

## O que foi gerado

- **gbrecomp 0.1.0 pré-compilado** (release linux-x64, SHA `24b39138…` confere com `gbrecomp-release.json`). Caminho de compilação do source não foi necessário.
- **Projeto gerado:** `build/generated-tetrisdx/` — 15.896 funções, 55.359 blocos básicos, 12.558 blocos IR, 89 arquivos, 106 MB. Geração em 27,2 s, exit 0.
  - Ressalvas da geração: 1.366 “Undefined instruction” (scan agressivo classificando dados como código — conhecido no upstream, não fatal) e 187 “Unresolved JP HL”.
- **Build do projeto:** cmake 3.28.3 + ninja 1.11.1 + gcc 13.3 + SDL2 dev 2.30.0 (ninja e SDL2-dev instalados via apt; antes só existia a lib runtime SDL2). 104/104 alvos, 5 min 11 s com `-j2` / `GBRECOMP_GENERATED_COMPILE_JOBS=2`. Executável 24 MB, SHA-256 `ebe71a3f…`.

## Smoke — números exatos

| Medida | Valor |
|---|---|
| Headless 1800 frames (perfil `tetris_dx.input`) | exit 0, 2,5 s |
| State SHA-256 (arquivo `--dump-state`, método do upstream) | `a8dcffaf56a125726a4b267d5aae0fc30a3a70f5800e2e9cb733b31abc7fec6d` |
| Frame 1800 PPM SHA-256 | `04966d671b30bceb6d4b82c092f6c02ab1745d2cd47d26ba1c5d9fc0473cbcd0` |
| Frame 1800 hash interno | `6448A90D` |
| Interpreter fallbacks / 1800 frames | **131** (1 site: `004:4000`, `bank_not_compiled`, frames 14–162, inventário `complete=yes`, `dropped=0`) |
| Repetição (run 2, save dir novo) | state e frame **idênticos** — determinístico |
| Diferencial gerado vs interpretador | **500.000/500.000 passos, sem divergência**, 24 frames, 96 s, exit 0 |
| Save gerado | 8.192 bytes, cabeçalho ASCII `TETRISDXCOLOR200` |
| Estado final | PC `0x0283`, SP `0xDFFF`, 128.942.940 ciclos, `completed_frames=1799` no dump (dump escrito no limite de 1800 — registrado, não é falha) |

## Tela-título — confirmado visualmente

- Sem input: frame 300 = tela de copyright; **frame 600 = tela-título `TETRIS DX` com menu `1PLAYER / 2PLAYER / ENTRY`** (`tests/evidence/2026-12-06-title-frame-600.ppm`, SHA `e2f6ffbc…`).
- Com o perfil de input: frames 30/60/120 = copyright, 180 = transição branca, **1800 = tela de recordes/perfil** (`NAME ENTRY / CHANGE NAME / DELETE DATA / EXIT`, `POWER 0`, `TOTAL 0 LINES`) — prova que o jogo é navegável por input até além do título.

## Comparação honesta com o upstream (NR123, 2026-07-13)

- Upstream: state `4bf4c98f…`, 545 fallbacks. **Nosso state NÃO bate (`a8dcffaf…`) e o fallback é 131, não 545.**
- Motivo: build diferente (upstream: árvore suja de julho, AppleClang Release + ThinLTO; nosso: release 0.1.0, gcc MinSizeRel), e o input dos runs de 1.800 frames do upstream não é especificado. **Não afirmar paridade com o upstream nem que a queda 545→131 é melhoria.** O que vale aqui: nosso hash é reproduzível (2 runs idênticas) e o diferencial é 500k/500k.

## Por spec

- **SPEC-002:** AC-002.1 PASS (título no frame 600); AC-002.2 PASS (1800 frames, sem crash, hash reproduzível); AC-002.3 NÃO VERIFICADO (falta comparação de framebuffer com interpretador/SameBoy); AC-002.4 PARCIAL (navegação até recordes comprovada; passo isolado Start→título não capturado).
- **SPEC-003:** AC-003.1 PASS (500k/500k); AC-003.2/AC-003.3 PASS indireto (via diferencial; sem teste unitário dedicado neste smoke); AC-003.4 PASS (131 fallbacks contados/logados); AC-003.5 NÃO RODADO (falharia por desenho com 131 fallbacks; upstream também não rodou Tetris DX fallback-free).

## Próximo passo recomendado

1. Resolver/cobrir o site `004:4000` (`bank_not_compiled`, 15 variantes de banco compiladas) — único gap residual nos primeiros 162 frames.
2. Rodar a comparação de framebuffer título vs interpretador (AC-002.3) e um input-script dedicado Start→título (AC-002.4).
3. Só então começar a camada Switch (SPEC-010): o runtime de desktop está validado; trocar `platform_sdl.cpp` por `platform_switch.cpp` é o próximo trabalho, não revalidar o jogo.
