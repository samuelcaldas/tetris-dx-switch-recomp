# Toolchain — Switch (a pinar na primeira build)

- **Base:** devkitPro `devkitA64` + `switch-dev`
- **Portlibs:** `switch-sdl2`, `switch-mesa`
- **CI:** container oficial `devkitpro/devkita64`
- **Recompiler:** GB Recompiled — commit pinado a registrar aqui quando gerarmos o primeiro projeto (ver `research/upstream/gb-recompiled`, commit atual no clone local).
- **ROM:** SPEC-001 — SHA-256 pinado, verificada antes de gerar.

> Nada aqui foi instalado ainda nesta VM. A primeira build será em CI / container, como fazem th075-switch e SheepDogWolf-NX — não instalar devkitPro local sem necessidade.

## Status 2026-12-06 (preparação toolchain + Ryujinx)

Relatório completo: `logs/toolchain-2026-12-06/REPORT.md`.

- **devkitPro local: NÃO obtido.** Docker pull de `devkitpro/devkita64`
  falhou 2× (timeout TLS do dockerd: `request canceled while waiting
  for connection` em `registry-1.docker.io`); `dkp-pacman` bloqueado —
  `apt.devkitpro.org`, `pkg.devkitpro.org` e `devkitpro.org` retornam
  HTTP 403 (Cloudflare) a partir desta VM. `aarch64-none-elf-gcc`
  ausente, `/opt/devkitpro` ausente. **Build Switch fica para o GitHub
  Actions** — mas `.github/workflows/switch.yml` ainda não existe
  (pendência).
- **Ryujinx: INSTALADO — 1.4.0+a2b8127** (Ryubing, build oficial de
  `ryujinx.app`, tarball Linux x64, SHA-256
  `a1fba9f2036af5bb8550b92b8aeaf3e5aba3ff5cdab9438bc64236a19307eeb9`),
  runtime em `/home/ryujinx/ryujinx/publish/`, tarball persistente em
  `tools/ryujinx/ryujinx-1.4.0-linux_x64.tar.gz`, .NET 10.0.10
  self-contained. Vulkan por software: llvmpipe
  (mesa-vulkan-drivers 25.2.8, sem GPU na VM). Sem prod.keys/firmware
  (desnecessário para NRO homebrew). Detalhes em `build/RYUJINX.md`.
- **VM substituída em 2026-12-06 ~04:19: a instalação anterior do
  Ryujinx sumiu** (`/home/ryujinx` + usuário `ryujinx`); reinstalada
  do tarball oficial (mesmo SHA-256) por `tools/setup-ryujinx.sh`,
  que recria usuário + runtime após troca de VM. `--check` 9 PASS.
- **Atenção: Ryujinx não roda como root** (sai 0 silencioso). Usuário
  dedicado `ryujinx` (uid 1000) criado para rodar o emulador.
- **Harness: `tools/ryujinx_test.sh`** — `--check` OK;
  checa contaminação do NRO por bytes da ROM (SHA-256
  `d349dc93…40a9e`), roda headless (`--no-gui`) ou GUI sob Xvfb,
  com `--docked` (padrão, 1920x1080) ou `--handheld` (1280x720),
  salva evidência em `tests/evidence/ryujinx-<data>/`.
  Bugs corrigidos em 2026-12-06: perms do `runs/` (o `--root-data-dir`
  falhava), falso positivo de save, LOAD_FAIL não detectado, e o novo
  veredicto `INCONCLUSIVE_ALIVE` (processo vivo sem evidência de load
  não conta como boot — ver `build/RYUJINX.md` §6).
  Comando quando o NRO existir:
  `tools/ryujinx_test.sh --timeout 120 build/switch/tetrisdx.nro`.
- **Nenhum NRO válido testado ainda** (não existe; hbmenu não pôde ser
  baixado — 404 + rate limit da API do GitHub); nenhum teste em
  hardware Switch.
