# Ryujinx em container (mc106475, Docker remoto) — 2026-12-06

## Veredicto geral

**O NRO do CI boota e roda no Ryujinx dentro do container**: docked e
handheld, `RUNNING_AT_TIMEOUT` (vivo 120 s, jogo executando — 77 mil
linhas de log, threads do jogo ativas até o fim). O bloqueio do
headless na VM do Muse (SIGABRT logo após a init da GPU) foi
reproduzido no container e teve a causa encontrada: **`/dev/shm` de
64 MB do Docker** (ver §3). Com `--shm-size=4g` o abort some.

Tela-título e gameplay continuam `MANUAL` (sem confirmação visual):
em headless (`--no-gui`) não há janela para screenshot (as PNGs saem
pretas, 390 bytes) e nenhum input foi injetado — o jogo ficou parado
na tela-título e nenhum save foi escrito. Input automatizado e
screenshot real são pendência futura (GUI ou Xorg com DRI3, ver §5).

## O que foi construído

| Item | Valor |
|---|---|
| Imagem | `tdx-ryujinx:1.4.0` (id `8f48ff9119d4`), **982 MB**, no daemon do mc106475 |
| Dockerfile + entrypoint | `tools/ryujinx-docker/` (`Dockerfile`, `run-ryujinx.sh`, `README.md`) — versionados no projeto |
| Base | ubuntu:24.04 + mesa-vulkan-drivers + Xvfb + Ryujinx 1.4.0+a2b8127 (Ryubing, tarball SHA-256 `a1fba9f2…`) |
| Contexto de build no servidor | `~/ryujinx-docker-test/build/` (Dockerfile, run-ryujinx.sh, tarball, `tetrisdx.nro` local, `hello.nro`) |
| Host | mc106475: i7-10700F 16 CPUs, 30,7 GiB RAM, AMD Ellesmere RX 570 (`/dev/dri/card1` + `renderD128`), Docker 29.1.3 |
| NRO testado (CI) | `~/ci-nro-47656487531/build/switch/build/tetrisdx.nro`, 22.736.952 bytes, SHA-256 `5fef26c4fade4a5600c3e7467ae0ea87d6de8094575d4d94c9d467e3f33411f0` (run 47656487531, commit 09051c7) |
| ROM do jogador | `~/repos/tetris-dx-switch-recomp/rom/original/…gbc`, SHA-256 `d349dc93…` verificado |

## Rodadas (todas no mc106475)

Comando-base (GIDs numéricos — ver §4):

```sh
G1=$(stat -c %g /dev/dri/card1); G2=$(stat -c %g /dev/dri/renderD128)
docker run --rm --name tdx-ryujinx-ci --shm-size=4g \
  --device /dev/dri/card1 --device /dev/dri/renderD128 \
  --group-add $G1 --group-add $G2 \
  -v ~/repos/tetris-dx-switch-recomp/rom/original:/home/ryujinx/sdcard/switch/tetrisdx:ro \
  -v ~/ryujinx-docker-test/runs:/home/ryujinx/runs \
  tdx-ryujinx:1.4.0 --timeout 120 /home/ryujinx/runs/ci-tetrisdx.nro
```

| # | Alvo | Condições | Veredicto | Evidência no servidor |
|---|---|---|---|---|
| 1 | `hello.nro` (libnx, controle) | sem `--shm-size`, iGPU | `EXITED_EARLY` na lógica antiga — na verdade **CRASHED**: `AccessViolationException` em `SetHeapSize64` → exit 134 aos 1,7 s | `runs/ryujinx-2026-12-06_134753/` |
| 2 | `hello.nro` | `--shm-size=4g`, iGPU | vivo 90 s até o timeout; `Application Loaded`, `SurfaceFlinger CreateLayer` — o app rodou (lógica antiga dizia `INCONCLUSIVE_ALIVE`) | `runs/ryujinx-2026-12-06_134841/` |
| 3 | NRO do CI, docked | montado **só-leitura** (`-v …:/home/ryujinx/ci-nro:ro`) | **`LOAD_FAIL`**: `The specified file is not supported by Ryujinx.` aos 0,2 s | `runs/ryujinx-2026-12-06_135117/` |
| 4 | NRO local pré-merge (`deaa9038…`), docked | embutido na imagem, `--shm-size=4g` | **`RUNNING_AT_TIMEOUT`, boot YES** | `runs/ryujinx-2026-12-06_135234/` |
| 5 | **NRO do CI, docked** | cópia em volume gravável, `--shm-size=4g` | **`RUNNING_AT_TIMEOUT`, boot YES** — `Application Loaded: Firmware Application Tetris DX v0.1.0 [010000000000100d]`, 77.738 linhas de log | `runs/ryujinx-2026-12-06_135543/` |
| 6 | **NRO do CI, handheld** (`--disable-docked-mode`, 1280×720) | idem | **`RUNNING_AT_TIMEOUT`, boot YES** — 75.788 linhas | `runs/ryujinx-2026-12-06_135805/` |

Check de contaminação do NRO do CI (independente, no servidor):
`tools/check_rom_leak.py` → **PASS** (nenhum dos 16 slices de 32 bytes
da ROM). O NRO local e o do CI diferem em só **40 bytes** (`cmp -l`):
o build ID de 20 bytes em dois lugares (module ID no header +
cópia em `.rodata`) — o código é byte-idêntico; a rejeição da rodada
3 não era o código, era o mount só-leitura.

## Achados (o que o teste ensinou)

### 1. `/dev/shm` de 64 MB mata o Ryujinx (a causa do SIGABRT no container)
O Docker dá 64 MB de `/dev/shm` por padrão. O Ryujinx usa
`MemoryManagerMode: HostMappedUnsafe` e mapeia a RAM do Switch ali —
`SetHeapSize64` → `MapPages` → `AccessViolationException` → exit 134,
~0,6 s após o `PrintGpuInformation`. Com `--shm-size=4g` o crash some
e o emulador roda estável. (Na VM do Muse o abort tem outra causa —
lá não há container nem `/dev/shm` de 64 MB — mas o sintoma é o mesmo:
abort logo após a GPU info.)

### 2. NRO em bind-mount só-leitura é rejeitado (`LOAD_FAIL`)
O Ryujinx recusou o NRO do CI quando montado `:ro`
(`The specified file is not supported by Ryujinx.`). A mesma cópia do
arquivo, num volume gravável, carrega normal. Hipótese: o loader abre
o arquivo para leitura-escrita ou faz mmap gravável. **Regra: nunca
rodar o NRO a partir de mount `:ro`; copiar para um volume gravável
antes** (o entrypoint aceita qualquer caminho como alvo).

### 3. Sem DRI3 sob Xvfb, o Ryujinx usa llvmpipe mesmo com GPU real
O Xvfb não oferece DRI3 (`No DRI3 support detected - required for
presentation`, 3× no log), então a apresentação Vulkan pela RADV
falha e o Ryujinx cai para `Mesallvmpipe (LLVM 20.1.2, Vulkan
1.4.318)` — mesmo com `/dev/dri` passado e a RX 570 visível no
`vulkaninfo` do container. Com 16 CPUs o llvmpipe aguenta o boot e a
tela-título; performance real em hardware continua não-testável aqui.
Para usar a RADV de verdade seria preciso Xorg real com modesetting +
DRI3 no lugar do Xvfb (pendência, ver §5).

### 4. Grupos do `/dev/dri`: `--group-add` precisa do GID numérico
No host, `render` é gid **990** (não 109 como no Debian padrão) e
`video` é 44. `--group-add render` resolve o nome **dentro da
imagem** (gid 109) e o acesso a `renderD128` continua negado
(`Could not open device /dev/dri/renderD128: Permission denied`).
Usar `$(stat -c %g /dev/dri/...)` na hora de rodar. Dentro da imagem
o usuário `ryujinx` é o `ubuntu` renomeado (uid 1000 — o mesmo do
`samuelcaldas` no host, então os arquivos do volume `runs` alinham a
posse); o grupo primário também precisou ser renomeado
(`groupmod -n ryujinx ubuntu`), senão o `chown` falha.

### 5. Veredicto: lógica do entrypoint corrigida durante o teste
A primeira versão do `run-ryujinx.sh` classificava o crash da rodada
1 como `EXITED_EARLY` (o log traz `Fatal error.`, não `Aborted`, e o
exit 134 só aparece na mensagem do shell) e a rodada 2 como
`INCONCLUSIVE_ALIVE` (o grep de atividade HLE não casava
`SurfaceFlinger`/`ServiceHid`). A versão atual casa `Fatal error` e
`RYUJINX_EXIT=134/139` como `CRASHED`, e aceita `Application Loaded`
+ `PrintGpuInformation` + `SurfaceFlinger`/`ServiceHid` como prova de
boot para `RUNNING_AT_TIMEOUT`.

## Limites do que foi provado

- **Provado:** o NRO do CI carrega no Ryujinx 1.4.0, o jogo executa
  (threads do guest ativas por 120 s nas duas resoluções), sem crash,
  sem bytes da ROM no NRO.
- **Não provado:** tela-título visível (screenshot preta em headless),
  input/gameplay, escrita de save (nenhum `save.sav` apareceu em
  `sdcard/` — sem input, o jogo ficou na tela-título), performance,
  2P/LDN (Ryujinx não testa LDN real — só hardware).
- O `PrintGpuInformation` mostra llvmpipe, não a RX 570 (§3).

## Próximos passos sugeridos

1. **Input automatizado** (ex.: `xdotool` sob Xvfb, ou GUI) para
   passar da tela-título (Start no frame ~700) e confirmar gameplay +
   escrita do save.
2. **Xorg real com modesetting + DRI3** no lugar do Xvfb, para o
   Ryujinx usar a RADV e gerar screenshots reais.
3. Re-rodar docked/handheld com o NRO das próximas CI runs (o comando
   da §"Rodadas" já serve — só trocar a cópia em `runs/`).

## Limpeza / disco

Disco do mc106475: 59 GB livres antes e depois (87% usado). **Não foi
feito `docker builder prune`**: o cache total marcava 67,78 GB
reclamáveis, quase todo de outros projetos do Samuel — apagar tudo
destruiria o cache alheio. O que ficou: imagem `tdx-ryujinx:1.4.0`
(982 MB), contexto em `~/ryujinx-docker-test/build/` (~60 MB),
`runs/` com 6 execuções e a cópia `ci-tetrisdx.nro`. Para remover só
este teste: `docker rmi tdx-ryujinx:1.4.0` + apagar
`~/ryujinx-docker-test/`. Nenhum container alheio foi tocado.

## Arquivos de evidência (nesta pasta)

- `verdict-2026-12-06_<HHMMSS>.json` — veredicto de cada rodada.
- `ryujinx-ci-docked.log` / `ryujinx-ci-handheld.log` — logs completos
  das rodadas 5 e 6 (7,7 MB / 7,5 MB).
- `ryujinx-ci-romount-loadfail.log` — log completo da rodada 3.
- `ryujinx-hello-noshm-crash.log` — log completo da rodada 1.
- `ryujinx-hello-shm-excerpt.log` / `ryujinx-local-docked-excerpt.log`
  — trechos (head 75 + tail 5) das rodadas 2 e 4.
- Logs/screenshots completos de todas as rodadas no servidor:
  `/home/samuelcaldas/ryujinx-docker-test/runs/ryujinx-2026-12-06_*/`.
- `2026-12-06-ryujinx-docker.json` — resumo legível por máquina.
