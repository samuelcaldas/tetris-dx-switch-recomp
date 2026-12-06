# SPEC-009 — Patches opcionais (estilo TetroidDX)

- **Status:** rascunho — só depois de SPEC-002 a SPEC-007 verdes.
- **Objetivo:** permitir melhorias opcionais sem mudar o jogo base, no padrão do TetroidDX.
- **Não-objetivos:** mudar o jogo por padrão; incluir patch sem teste.

## Critérios de aceitação

- **AC-009.1** — Tudo desligado por padrão; com tudo off, o jogo roda o código original.
- **AC-009.2** — Cada patch é um patch GB pequeno em build-time, que salta para uma rotina que checa um bit de um byte de opções em espaço não usado da ROM e roda o código original ou o modificado.
- **AC-009.3** — O app escreve o byte de opções a cada frame (padrão TetroidDX: `0x7FFF` / `0x17FFF`).
- **AC-009.4** — Cada patch tem: arquivo `.asm`, teste, e `sub_exact`-style — se o código gerado mudar, o patch falha alto em vez de não aplicar.
- **AC-009.5** — Candidatos (só avaliar depois): Hard Drop, Ghost, Hold, SRS, 7-bag — todos do TetroidDX, com crédito aos autores originais.

## Oráculo

TetroidDX `android/*.asm` + `patch_project.py`; teste com patch on/off no mesmo replay.

## Testes

- `tests/integration/test_patches.py` (a criar, depois).
