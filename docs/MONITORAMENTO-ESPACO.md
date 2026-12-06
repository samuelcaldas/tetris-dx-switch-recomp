# Monitoramento do espaço — Tetris DX Switch Recomp

Espaço (artifact): `tetris-dx-switch-recomp` — painel + rastreador.
Pasta do projeto: `~/workspace/tetris-dx-switch-recomp/`

## Última sincronização

- **2026-12-06 02:01:12 -03** (lastRefreshAt `2026-12-06T05:01:12.601Z`), via ação
  `refreshProject` do espaço, disparada manualmente nesta auditoria.
- O refresh levou ~3,5 min para concluir (a tarefa de releitura roda em
  background). Antes dele, `lastRefreshAt` era `null` (o espaço nunca tinha
  sido atualizado desde o seed).
- Anotação de sincronização registrada no log do espaço (id 2).

## O que a sincronização atualizou

- **SPEC-004, SPEC-007, SPEC-008, SPEC-010: `red` → `parcial` no painel.**
  Motivo registrado pelo refresh: ACs passando no host (SPEC-004: AC-004.6–15;
  SPEC-007: AC-007.1–3; SPEC-008: AC-008.1/008.3/008.6; SPEC-010: AC-010.2 e
  outros implementados no host). Os arquivos das specs seguem com
  **Status: RED** — o painel explica a divergência em cada `statusNote`
  ("RED no arquivo da spec; parcial no painel porque..."). Nenhum spec foi
  marcado `verde` sem evidência: SPEC-001/002/003 seguem verdes com
  evidência; os demais seguem sem verde.
- **Requisito 4 (port-ryujinx, bloqueado):** detalhe atualizado com a
  validação do harness `tools/ryujinx_test.sh` (NRO dummy → LOAD_FAIL;
  NRO contaminado → CONTAMINATED; checagem de contaminação funciona).
- **Tarefa 24 (f5-multi):** marcada concluída — decisão registrada:
  local wireless, 2 consoles (Opção B do `docs/PLANO-2P.md`),
  reimplementação delegada em 2026-12-06 01:52 -03. Contador do checklist:
  **8/24** (antes: 7/24).
- **Tarefas 6, 21, 22:** notas atualizadas (borda SGB como alternativa NÃO
  usada; harness Ryujinx validado).

## Correção feita na pasta antes do refresh (divergência encontrada)

`docs/ROADMAP.md` estava desatualizado em relação ao espaço e à evidência:
só 2 itens marcados, contra 7 concluídos no espaço, e sem a fase
"Camada Switch (SPEC-010)" nem a decisão do 2P. Alinhado com a evidência
em 2026-12-06 ~01:58 -03 (sem mudar nenhum fato, só os checkboxes/notas):
Fase 0 toolchain, Fase 1 PPU, Fase 2 lifting/título/fallback marcados;
seção "Camada Switch (SPEC-010)" adicionada (NRO, Ryujinx, CI); Fase 5
registra a decisão Opção B. Depois disso, ROADMAP e espaço batem: 8/24.

## Job diário

- **Job `tetris-dx-recomp-daily-refresh`: existe, habilitado.**
  - Owner: `space:tetris-dx-switch-recomp`; execução: `space_action`
    `refreshProject` no espaço; sem entrega em chat (silencioso).
  - Agendamento: diário, **07:57:41 America/Sao_Paulo**
    (`daily@07:57:41`, timezone `@user.current`).
  - Próxima execução: **domingo, 2026-12-06, 07:57:41 -03**.
  - Última execução: nenhuma ainda — o job foi criado hoje e a primeira
    execução ainda não disparou. Nada quebrado; é o comportamento esperado.
  - Nenhuma correção foi necessária no job.
- **Atenção:** o refresh manual levou ~3,5 min para estampar
  `lastRefreshAt`. A primeira execução agendada (07:57) deve ser conferida
  na próxima auditoria: se `lastRefreshAt` não avançar, investigar a
  run history do job.

## Saúde do espaço (verificado 2026-12-06 ~02:06 -03)

- Painel abre sem erro; `getState` retorna 10 specs, 24 tarefas,
  4 requisitos, 2 anotações (a do usuário, "Planejar 2 players", intacta,
  e a de sincronização desta auditoria). Nada do usuário foi apagado ou
  desmarcado.
- Contadores conferem com a pasta: checklist 8/24; specs 001–003 verdes,
  004/007/008/010 parciais no painel (RED nos arquivos), 005/006 red,
  009 rascunho.
- Evidências no painel: números do smoke (fallbacks 0, diferencial
  500.000/500.000, framebuffer 0/23.040 px vs PyBoy, 15.897 funções) e
  imagens (título, ENTRY, bordas 1080p/720p) conferem com
  `tests/evidence/`.

## Regressão encontrada após o refresh (não é do espaço — é do código)

- **2026-12-06 ~02:05 -03:** `tools/run_tests.py` roda **21 testes, com
  erro** (`errors=1`, 3 unexpected successes, 1 expected failure).
- Causa: `src/switch/border_sample.h` está sem o fechamento `*/` do
  comentário da função `switch_border_sampler_step` (o comentário que
  começa em `/**` na linha ~164 não é fechado antes da função, ~linha 189).
  Consequência: tudo até o fim do arquivo vira comentário — a função some
  (erro de declaração implícita no harness), o `#endif` da linha 225 cai
  dentro do comentário (`"/*" within comment`, `unterminated #ifndef`).
  A classe `test_border_switch` falha no `setUpClass` e os 11 testes de
  borda não rodam.
- Linha do tempo: o refresh terminou 05:01:12 UTC com a suíte íntegra; o
  arquivo foi editado às **05:02:48 UTC** pelo trabalho da camada Switch,
  que está em andamento. Ou seja: o refresh estava correto quando rodou;
  a quebra veio depois, de uma edição em curso.
- Impacto no espaço: os ACs **AC-004.12–15** (borda procedural) têm
  evidência válida (`tests/evidence/2026-12-06-border-*.ppm`,
  `2026-12-06-vram-title-600.json`, de 04:26 UTC), mas o teste que os
  cobre **não passa no momento**. O painel ainda os mostra como
  "passa no host" — ficará correto de novo quando o arquivo for corrigido.
- **Ação tomada:** nenhuma edição no código — o arquivo é do trabalho da
  camada Switch, em andamento, e editar por cima poderia conflitar.
  Registrado aqui e na anotação id 2 do espaço. **Próxima sincronização
  deve revalidar `tools/run_tests.py` e, se a suíte voltar a passar,
  nada mais precisa mudar no espaço.**

## Trabalhos em andamento (refletidos, não interferidos)

- **Camada Switch (SPEC-010):** agente em execução; NRO pendente
  (sem devkitPro/Docker funcional); harness Ryujinx validado.
- **2P wireless (Opção B):** agente em execução desde 01:52 -03;
  `docs/PROTOCOLO-2P-DX.md` e `SPEC-011` ainda não existem.
- **Ambiente de build (devkitPro):** agente em execução desde ~01:55 -03;
  `build/devkitpro-image/` criado 04:57 UTC (manifests do container).
- **Ambiente Ryujinx:** agente em execução desde ~01:56 -03;
  `build/RYUJINX.md` ainda não existe; Ryujinx 1.4.0 já instalado
  (ver `build/TOOLCHAIN.md`).

## Como funciona a próxima sincronização

1. **Automática:** job diário `tetris-dx-recomp-daily-refresh`, todo dia
   ~07:57 America/Sao_Paulo — dispara `refreshProject`, que relê
   specs, roadmap e evidências e aplica via `applyProjectRefresh`.
2. **Manual:** botão "Atualizar da pasta do projeto" no espaço
   (ação `refreshProject`). Leva alguns minutos; conferir `lastRefreshAt`
   em `getState` depois.
3. **Auditoria do monitor:** comparar `getState` com `specs/README.md`,
   `docs/ROADMAP.md`, `tests/evidence/` e rodar `tools/run_tests.py`;
   registrar aqui. Nunca marcar spec como verde sem teste passando +
   evidência; NRO/Ryujinx/hardware só são "validados" com evidência real.
