# Ambiente de testes — Ryujinx (emulador de Nintendo Switch)

Data: 2026-12-06. Status: **ambiente instalado e validado sem NRO real**
(nenhum NRO do projeto existe ainda; o build Switch está em andamento
por outro agente). Nenhum teste em hardware Switch foi feito nem é
afirmado aqui.

O usuário escreveu "hyujinx": é **Ryujinx**. O projeto original foi
descontinuado em 2024-10-01; o fork mantido é o **Ryubing**
(site `ryujinx.app`, código em `git.ryujinx.app`, licença MIT).

## 1. Versão instalada (verificada)

| Item | Valor |
|---|---|
| Ryujinx | **1.4.0+a2b8127** (stable, 2026-11-30) |
| Fonte | endpoint oficial `https://update.ryujinx.app/download/query?os=linux&arch=x64&rc=stable` (302 → `git.ryujinx.app/.../releases/download/1.4.0/ryujinx-1.4.0-linux_x64.tar.gz`) |
| Tarball | `tools/ryujinx/ryujinx-1.4.0-linux_x64.tar.gz`, 36.609.688 bytes |
| SHA-256 do tarball | `a1fba9f2036af5bb8550b92b8aeaf3e5aba3ff5cdab9438bc64236a19307eeb9` (conferido no download de 2026-12-06; igual ao da instalação anterior) |
| Runtime | .NET 10.0.10 self-contained embutido (sem `dotnet` no sistema) |
| Binário de runtime | `/home/ryujinx/ryujinx/publish/Ryujinx` (~78 MB) |
| GPU | nenhuma — Vulkan por software **llvmpipe** (Mesa 25.2.8, LLVM 20.1.2, Vulkan 1.4.318, `PHYSICAL_DEVICE_TYPE_CPU`) |
| Keys / firmware | **nenhum** instalado — desnecessário para NRO homebrew; o modo GUI mostra o diálogo esperado `RYU-0001 (Keys not found)` na primeira execução. NSP/XCI exigiriam keys + firmware do próprio Switch. |

## 2. Layout: o que persiste e o que some

A VM do Muse é substituída de tempos em tempos. **Tudo fora de
`/home/hatch` é efêmero.** Em 2026-12-06 ~04:19 a VM foi substituída e
a instalação anterior do Ryujinx sumiu por inteiro: `/home/ryujinx`,
o usuário `ryujinx` e os dados do emulador. O que sobreviveu foi o
que estava em `~/workspace` (o harness e os logs/relatórios).

Por isso o ambiente agora tem duas camadas:

- **Persistente** (em `~/workspace`, sobrevive à troca de VM):
  `tools/ryujinx/ryujinx-1.4.0-linux_x64.tar.gz` (o tarball oficial),
  `tools/setup-ryujinx.sh`, `tools/ryujinx_test.sh`, `build/RYUJINX.md`.
- **Runtime** (efêmero, recriável): `/home/ryujinx/ryujinx/publish/`
  (extraído do tarball) + usuário dedicado `ryujinx` (uid 1000).

**Não rode a cópia em `tools/ryujinx/publish/` diretamente**: o usuário
`ryujinx` não consegue atravessar `~/workspace` nesta VM (o overlay
ignora o grupo `nogroup` ali) — dá `Permission denied`. Rode sempre
a cópia de `/home/ryujinx/` (é o que o harness faz).

### Recriar o ambiente após troca de VM

```sh
tools/setup-ryujinx.sh          # como root: recria usuário + runtime, verifica --help
tools/setup-ryujinx.sh --check  # só verifica, não instala nada
tools/ryujinx_test.sh --check   # valida o ambiente (9 PASS); recria o runtime sozinho se sumiu
```

O `setup-ryujinx.sh` é idempotente: baixa o tarball só se faltar
(conferindo o SHA-256), cria o usuário só se faltar, reextrai o
runtime e verifica com `--no-gui --help` como usuário `ryujinx`.

## 3. Dependências do sistema (presentes nesta VM)

- `mesa-vulkan-drivers 25.2.8` (llvmpipe/lavapipe), `vulkan-tools 1.3.275.0`
  (`vulkaninfo` mostra `llvmpipe (LLVM 20.1.2, 256 bits)`), `libvulkan1 1.3.275.0`
- `xvfb 2:21.1.12`, `imagemagick 8:6.9.12` (screenshots com `import`), `python3`, `timeout`
- Sem GPU (`/dev/dri` ausente). `glxinfo` não existe.

## 4. Achado crítico: Ryujinx recusa rodar como root

Como root, `./Ryujinx` (qualquer argumento, inclusive `--help`) **sai
com código 0 em <1 s, sem nenhuma saída**. Causa (fonte: `Program.cs`,
tag 1.4.0, do próprio Ryubing): no Linux, se o processo é root, ele
registra "Ryujinx is not intended to be run as administrator. Exiting..."
e retorna 0 — antes do logger existir, por isso o silêncio total.

Solução: usuário dedicado **`ryujinx` (uid 1000, home `/home/ryujinx`)**.
O harness roda o emulador como esse usuário (via `runuser`) quando
invocado como root, e cria `XDG_RUNTIME_DIR=/run/user/1000` (sem ele
há erro "XDG_RUNTIME_DIR is invalid or not set" no log).

## 5. Harness — `tools/ryujinx_test.sh`

```sh
tools/ryujinx_test.sh --check
tools/ryujinx_test.sh [--gui] [--timeout SEG] [--docked|--handheld] <arquivo.nro>
# Ex.: tools/ryujinx_test.sh --timeout 120 build/switch/tetrisdx.nro
#      tools/ryujinx_test.sh --gui --handheld --timeout 120 build/switch/tetrisdx.nro
```

O que faz, nesta ordem:

1. **Contaminação** (antes de executar): busca no NRO o header da ROM
   `0x100–0x14F`, os primeiros 256 bytes, os bytes `0x150–0x400`, e o
   SHA-256/MD5 da ROM como texto ASCII. Se encontrar → veredicto
   `CONTAMINATED`, aborta sem executar. (O nome "Tetris DX" sozinho
   NÃO é verificado: o NACP do próprio NRO o carrega legitimamente.)
2. **Execução**: copia o NRO para staging sob `/home/ryujinx/runs/`,
   roda o Ryujinx como usuário `ryujinx` sob Xvfb próprio (`:99`),
   headless (`--no-gui`, padrão) ou GUI (`--gui`), com `--root-data-dir`
   isolado por execução, `SDL_AUDIODRIVER=dummy`, timeout (padrão 60 s)
   e captura de log.
3. **Evidência**: `tests/evidence/ryujinx-<AAAA-MM-DD_HHMMSS>/` com
   `ryujinx.log`, `screenshot-1/2.png`, `xvfb.log`, `nro.sha256`,
   `contamination.txt`, `save-files.txt` (só arquivos do jogo),
   `ryujinx-files.txt` (arquivos que o próprio Ryujinx cria),
   `all-new-files.txt`, `verdict.json`.
4. **Veredicto** impresso + `verdict.json`: `LOAD_FAIL` / `CRASHED` /
   `RUNNING_AT_TIMEOUT` (boot aparente OK) / `EXITED_EARLY` /
   `INCONCLUSIVE_ALIVE` (ver §6); título e gameplay são `MANUAL`
   (inspeção visual dos screenshots — o log do Ryujinx não anuncia a
   tela de título do jogo).

### Bugs encontrados e corrigidos em 2026-12-06

1. **`runs/` com permissão 770 root:root** (umask 0007): o usuário
   `ryujinx` não atravessava `/home/ryujinx/runs/`, o `--root-data-dir`
   falhava com "Custom Data Directory does not exist" (fallback para
   o UserProfile, sem isolamento por execução) e o NRO staged ficava
   ilegível. Correção: `chmod 755` em `/home/ryujinx` e `runs/` no
   harness e no setup. Verificado: `grep -c 'Custom Data Directory'`
   no log passou de 1 para 0 e o data-dir por execução passou a ser
   populado (`Config.json`, `bis/`, `games/`, `profiles/`, `sdcard/`,
   `system/`).
2. **Falso positivo de save**: o Ryujinx cria sozinho `Config.json`,
   `gamecontrollerdb.txt`, `system/Profiles.json` e `bis/system/save/*`
   na primeira execução, e o harness os contava como "save do jogo".
   Correção: `save-files.txt` agora só inclui `sdcard/` (save de
   homebrew via sdmc) e `bis/user/`; o resto vai para
   `ryujinx-files.txt`.
3. **LOAD_FAIL não detectado**: um NRO inválido mas com magic `NRO0`
   é rejeitado com `Application LoadApplication: The specified file is
   not supported by Ryujinx.` (e não com "Couldn't load", que é para
   caminho inexistente/tipo inválido). O harness só procurava
   "Couldn't load" e classificava o caso como `CRASHED` por causa das
   exceções de teardown (Bcat/Arp/Usb `SessionClosed`, que acontecem em
   TODO load falho e são ruído, não crash do jogo). Correção: o grep
   de LOAD_FAIL agora casa as duas mensagens.

## 6. Veredictos — e o `INCONCLUSIVE_ALIVE`

Em 2026-12-06 o mesmo NRO falso deu resultados diferentes entre
execuções: `LOAD_FAIL` rápido, `CRASHED` (teardown), e duas vezes
`RUNNING_AT_TIMEOUT` — processo vivo 20–30 s **sem nenhuma linha de
load no log** (o log parava em config/GPU: `Gpu: Backend Threading`,
`HandlePlayerConfiguration`, `UpdateGamepadDb`). Causa: a VM estava
com load 8+ (build Switch aarch64 + testes em paralelo) e o startup
do Ryujinx sob llvmpipe ficou muito lento — o load nem tinha começado
quando o timeout bateu.

Por isso **processo vivo até o timeout NÃO prova boot**. O harness
agora só dá `RUNNING_AT_TIMEOUT` (boot YES) se o log tiver evidência
de atividade do jogo (GPU/áudio/threads HLE sem exceção). Sem ela, o
veredicto é `INCONCLUSIVE_ALIVE` (boot UNKNOWN): processo vivo, sem
prova de que o jogo carregou — não contar como boot OK.

Consequência prática: **rode os testes do Ryujinx com timeout 120 s
e de preferência quando a VM não estiver compilando em paralelo**.
Startup típico: ~5 s com a VM ociosa, 25 s+ sob carga.

## 7. Docked (1080p) vs handheld (720p) no Ryujinx

- Padrão do Ryujinx: **`docked_mode = True`** (ver `Config.json`
  gerado), `res_scale = 1`, `aspect_ratio = Fixed16x9`,
  `graphics_backend = Vulkan`.
- `--docked` (padrão do harness): modo docked, 1920×1080.
- `--handheld` (harness): adiciona `--disable-docked-mode`, 1280×720.
- **Não há troca docked/handheld em runtime no Ryujinx**: mudar o
  modo exige reiniciar o emulador. A troca em runtime (tirar/colocar
  no dock com o jogo rodando) **só é testável em hardware** — no
  Ryujinx, teste docked e handheld em duas execuções separadas e
  compare os screenshots.
- `--resolution-scale` existe (padrão 1); o harness não o altera —
  escala de resolução do emulador não é a escala inteira do jogo.

## 8. Input no Ryujinx — atenção

- **`enable_keyboard = False` por padrão** no `Config.json` gerado.
  O mapeamento de teclado existe (`input_config`: WASD no stick
  esquerdo etc., Player1 = Keyboard), mas com o teclado desabilitado
  ele não dirige o jogo. Para testar input por teclado, habilite
  `enable_keyboard` no `Config.json` do data-dir da execução (ou use
  `--input-profile-1` / `--input-id-1` com um perfil configurado).
- O harness ainda não injeta input sozinho: título/gameplay por
  enquanto são `MANUAL` (screenshots). Input automatizado (ex.:
  `xdotool` sob Xvfb) é pendência futura, não deste ambiente.
- Hotkeys padrão do Ryujinx: `F8` screenshot, `F5` pause, `F4` show UI.

## 9. Save — onde o jogo escreve

No data-dir da execução (`--root-data-dir`, isolado por run):

- **Save de homebrew (sdmc)**: `sdcard/` — é onde cai o save do
  nosso jogo (`sdmc:/switch/tetrisdx/...`). É o que o harness conta
  em `save-files.txt`.
- Save de sistema: `bis/user/` (também contado).
- O resto (`Config.json`, `gamecontrollerdb.txt`, `system/`,
  `bis/system/save/*`) é do próprio Ryujinx — ver §5.2.

## 10. O que o Ryujinx consegue e NÃO consegue testar aqui

| Consegue | Não consegue |
|---|---|
| Carregar o NRO e detectar NRO inválido (`LOAD_FAIL`) | **LDN / local wireless** — o Ryujinx tem `multiplayer_mode` e `multiplayer_ldn_passphrase` (emulador↔emulador por rede), mas isso não é o LDN real do Switch nem testa o 2P wireless com hardware. O 2P wireless (SPEC-011) é **só hardware**. |
| Boot / título / gameplay por screenshot (manual) | Joy-Con real, HD Rumble real |
| Save por perfil (arquivos em `sdcard/`, perfil via `--profile`) | Sleep/resume real, Title Takeover |
| Layout widescreen 1080p e 720p (duas execuções) | Troca docked/handheld em runtime |
| Input por teclado (com `enable_keyboard`, ver §8) | Performance em hardware (llvmpipe é CPU e lento) |
| Checagem de contaminação do NRO por bytes da ROM | NSP/XCI (sem keys/firmware) |

## 11. Validação feita em 2026-12-06 (ambiente reconstruído)

Ambiente: VM substituída ~04:19; Ryujinx reinstalado do tarball oficial
(SHA conferido), usuário recriado, `--check` 9 PASS.

| Execução | Resultado |
|---|---|
| `tools/setup-ryujinx.sh --check` | OK (tarball SHA OK, binário e usuário presentes) |
| `tools/ryujinx_test.sh --check` | **CHECK OK (9 PASS)** |
| NRO falso limpo (4 KiB, `NRO0` + zeros), headless 30 s | `RUNNING_AT_TIMEOUT` — veredicto antigo, **não confiável** (sem linha de load no log; motivou o `INCONCLUSIVE_ALIVE`) — `tests/evidence/ryujinx-2026-12-06_050005/` |
| NRO falso contaminado (header da ROM embutido) | `CONTAMINATED`, abortou antes de executar — `tests/evidence/ryujinx-2026-12-06_050228/` |
| NRO falso limpo, headless 20 s (após correção de perms) | `CRASHED` (teardown após rejeição; log tem `Loading as Homebrew` + `not supported by Ryujinx`) — motivou a correção do LOAD_FAIL — `tests/evidence/ryujinx-2026-12-06_050432/` |
| NRO falso limpo, headless 20 s | `LOAD_FAIL` (`Couldn't load`) — `tests/evidence/ryujinx-2026-12-06_050243/` |
| NRO falso limpo, headless 20 s | `INCONCLUSIVE_ALIVE` (load 8.8 na VM, init lenta) — `tests/evidence/ryujinx-2026-12-06_050513/` |
| NRO falso limpo, GUI 40 s | `INCONCLUSIVE_ALIVE`; screenshots em branco (janela não subiu em 40 s sob carga) — `tests/evidence/ryujinx-2026-12-06_050556/` |

Evidência anterior (instalação pré-substituição, mesmo binário/versão):
GUI sob Xvfb abriu e ficou viva 25 s+; screenshot em
`logs/toolchain-2026-12-06/ryujinx-gui-first-run.png` mostra o diálogo
RYU-0001 (keys) — prova de que a janela renderiza. Headless com
arquivo inexistente: `Couldn't load ...` + abort 134.

### Tentativa de NRO real de teste (hbmenu) — sem sucesso

Para validar o boot com um NRO válido sem o NRO do projeto, tentei
baixar o `hbmenu.nro` (homebrew oficial switchbrew): as URLs diretas
`github.com/switchbrew/nx-hbmenu/releases/download/v3.6.0|v3.5.1|v3.5.0/hbmenu.nro`
e `hbmenu.zip` / `nx-hbmenu.zip` retornaram **404**, e a API do GitHub
está com rate limit excedido para o IP compartilhado desta VM — não
foi possível enumerar os assets. Não há toolchain aarch64 no sistema
para fabricar um NRO mínimo. **Nenhum NRO válido foi testado**; o
primeiro boot real no Ryujinx aguarda o NRO do projeto
(`build/switch/tetrisdx.nro`, em build por outro agente).

## 12. Para rodar o mesmo teste no PC do Samuel

1. Instalar o Ryujinx 1.4.0 em `ryujinx.app` (Windows/Linux/macOS).
2. Copiar o NRO do projeto para o PC.
3. Rodar o mesmo comando do harness (ou o equivalente na UI):
   `Ryujinx --no-gui --disable-docked-mode <nro>` para handheld,
   sem a flag para docked. Sem keys/firmware é suficiente para NRO
   homebrew (o diálogo RYU-0001 pode aparecer na primeira vez na UI).
4. Comparar com a evidência daqui (`tests/evidence/ryujinx-*/`).

## 13. Pendências (não deste ambiente)

- NRO do projeto (`build/switch/tetrisdx.nro`) — em build por outro agente.
- Primeiro boot real no Ryujinx (boot / título / gameplay / save).
- Input automatizado no harness (ex.: `xdotool` sob Xvfb).
- `.github/workflows/switch.yml` (build em CI) — outro agente.
