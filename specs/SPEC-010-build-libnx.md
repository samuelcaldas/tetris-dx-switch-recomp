# SPEC-010 — Build libnx/devkitPro + CI

- **Status:** RED
- **Objetivo:** build reproduzível do NRO Switch com devkitPro, e CI com dois jobs (host testes + Switch NRO).
- **Não-objetivos:** NSP oficial / eShop (exige SDK Nintendo); distribuir ROM.

## Critérios de aceitação

- **AC-010.1** — Toolchain pinada: `devkitA64`, `switch-dev`, `switch-sdl2`, `switch-mesa` (versões registradas em `build/TOOLCHAIN.md`).
- **AC-010.2** — `gbrecomp` gera o projeto C a partir da ROM verificada (SPEC-001); o projeto gerado é artefato, não fonte commitada com dados da ROM.
- **AC-010.3** — Camada Switch substitui `platform_sdl.cpp` de desktop: input hid via SDL2, áudio, vídeo, save por perfil via libnx, lifecycle. O resto do runtime GB Recompiled fica igual.
- **AC-010.4** — CI: job host roda `tools/run_tests.py`; job Switch builda no container `devkitpro/devkita64` e publica o NRO como artefato. Nenhum job distribui ROM.
- **AC-010.5** — Instalação documentada: Atmosphère, Title Takeover (segurar R), `sdmc:/switch/tetrisdx/` com NRO + save por perfil.
- **AC-010.6** — Build falha alto se a ROM não conferir (SPEC-001) ou se um patch não casar exatamente (padrão TetroidDX).

## Oráculo

Build limpo em container, do zero, reproduz o mesmo NRO (hash registrado, sem ROM embutida).

## Testes

- `tests/test_build.py` (a criar: verifica toolchain pinada, NRO sem dados da ROM, layout SD).
- Hoje: `tests/test_switch_runtime_pending.py::test_switch_build_pending` — expectedFailure.
