# SPEC-003 — CPU LR35902 + MBC1 + fallback explícito

- **Status:** verde em 2026-12-06 — fallbacks 131 → 0 com `--add-entry-point 4:4000`, diferencial estrito 500.000/500.000 passa; evidência: `tests/evidence/2026-12-06-fallback-4000-framebuffer.json`. Site era um trampolim `LD A,($C100); RST $28` no início do banco 4, chamado por `CALL $4000` em ROM0.
- **Objetivo:** traduzir o código LR35902 para C/ARM64 com a semântica exata de registradores, flags, interrupções e banking MBC1, com fallback interpretador contado.
- **Não-objetivos:** reescrever o lifting do GB Recompiled; otimizar antes de estar correto.

## Critérios de aceitação

- **AC-003.1** — Diferencial gerado vs interpretador: 500.000 passos sem divergência no workload Tetris DX (meta herdada do GB Recompiled).
- **AC-003.2** — MBC1: troca de banco ROM/RAM reproduzida; acesso a banco errado não corrompe estado silenciosamente.
- **AC-003.3** — Interrupções VBlank / STAT / Timer / Serial disparam no mesmo ponto lógico que no interpretador.
- **AC-003.4** — Todo fallback para o interpretador é contado e logado (endereço, contagem). Meta de cobertura: reduzir os 545 fallbacks / 1.800 frames medidos pelo GB Recompiled em 2026-07-13 — e registrar o número atual, não afirmar zero.
- **AC-003.5** — Modo estrito (flag): primeiro fallback aborta, para medir cobertura real.

## Oráculo

GB Recompiled `GBC.md` (Tetris DX smoke 2026-07-13, state SHA-256 `4bf4c98f…`), Pan Docs, SameBoy.

## Testes

- `tests/unit/test_mbc1.py`, `tests/integration/test_differential.py` (a criar) — AC-003.1 a AC-003.5.
