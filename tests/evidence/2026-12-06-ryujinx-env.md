# Evidência — Ambiente de testes Ryujinx (2026-12-06)

## O que foi feito

A VM foi substituída em 2026-12-06 ~04:19 e a instalação anterior do
Ryujinx (em `/home/ryujinx`, fora de `/home/hatch`) sumiu por inteiro.
O ambiente foi **reinstalado do zero** a partir do tarball oficial e
endurecido para sobreviver à próxima troca de VM. Documentação completa
em `build/RYUJINX.md`; setup repetível em `tools/setup-ryujinx.sh`.

## Inventário antes / depois

| Item | Antes (na chegada) | Depois |
|---|---|---|
| Ryujinx instalado | Não — `/home/ryujinx` inexistente, usuário `ryujinx` inexistente | Sim — 1.4.0+a2b8127, runtime `/home/ryujinx/ryujinx/publish/Ryujinx` |
| Tarball oficial | Não estava no workspace | `tools/ryujinx/ryujinx-1.4.0-linux_x64.tar.gz` (36.609.688 bytes, SHA-256 `a1fba9f2…07eeb9` conferido) |
| Usuário não-root | Não existia | `ryujinx` uid 1000 (Ryujinx recusa root) |
| Vulkan llvmpipe | Presente (mesa-vulkan-drivers 25.2.8) | Confirmado: `llvmpipe (LLVM 20.1.2)`, Vulkan 1.4.318 |
| Xvfb / import / python3 | Presentes | Confirmados pelo `--check` |
| Harness | `tools/ryujinx_test.sh` (versão anterior) | Atualizado: `--docked/--handheld`, auto-reparo via setup, correção de 3 bugs, veredicto `INCONCLUSIVE_ALIVE` |
| NRO do projeto | Não existe | Não existe (build em andamento por outro agente) |

## Validação (sem NRO real)

- `tools/setup-ryujinx.sh --check`: OK.
- `tools/ryujinx_test.sh --check`: **CHECK OK (9 PASS)**.
- NRO falso limpo (4 KiB, `NRO0` + zeros): resultados variaram entre
  execuções sob carga (load 8+) — `LOAD_FAIL`, `CRASHED` (teardown) e
  `INCONCLUSIVE_ALIVE` (2×). A variação motivou o endurecimento do
  veredicto: processo vivo até o timeout não prova boot.
- NRO falso contaminado (header da ROM embutido): `CONTAMINATED`,
  abortou antes de executar.
- GUI 40 s: janela não subiu sob carga (screenshots em branco);
  a prova de renderização da GUI é o screenshot anterior
  (`logs/toolchain-2026-12-06/ryujinx-gui-first-run.png`, diálogo
  RYU-0001, mesmo binário/versão).
- Nenhum NRO válido foi testado: `hbmenu.nro` deu 404 nas URLs
  diretas e a API do GitHub está com rate limit; não há toolchain
  aarch64 no sistema para fabricar um NRO mínimo.

## Evidência por execução

- `tests/evidence/ryujinx-2026-12-06_050005/` — limpo, `RUNNING_AT_TIMEOUT` (veredicto antigo, não confiável)
- `tests/evidence/ryujinx-2026-12-06_050228/` — contaminado, `CONTAMINATED`
- `tests/evidence/ryujinx-2026-12-06_050243/` — limpo, `LOAD_FAIL`
- `tests/evidence/ryujinx-2026-12-06_050432/` — limpo, `CRASHED` (motivou correção do LOAD_FAIL; data-dir populado após correção de perms)
- `tests/evidence/ryujinx-2026-12-06_050513/` — limpo, `INCONCLUSIVE_ALIVE`
- `tests/evidence/ryujinx-2026-12-06_050556/` — limpo, GUI 40 s, `INCONCLUSIVE_ALIVE`

## Limites mapeados

- Consegue: load/NRO inválido, boot/título/gameplay por screenshot
  (manual), save (`sdcard/`), layout 1080p/720p em execuções separadas.
- Não consegue: LDN/local wireless (2P wireless é só hardware),
  Joy-Con real, sleep real, Title Takeover, troca docked/handheld em
  runtime, performance em hardware, NSP/XCI.
- Teclado desabilitado por padrão (`enable_keyboard = False` no
  `Config.json`); input automatizado ainda não existe no harness.
- Startup lento sob carga: ~5 s ocioso, 25 s+ com load 8; usar
  `--timeout 120` nos testes reais e evitar rodar durante builds
  paralelos.
