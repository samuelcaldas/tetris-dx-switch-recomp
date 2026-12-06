# SPEC-008 — Lifecycle Switch: perfil, sleep, saída

- **Status:** RED
- **Objetivo:** o app se comporta como app Switch: seletor de perfil na abertura, pausa no sleep, saída limpa.
- **Não-objetivos:** conta Nintendo / online.

## Critérios de aceitação

- **AC-008.1** — Na abertura, seletor de usuário do sistema. Sem perfil, não há save nem jogo.
- **AC-008.2** — Sleep: pausar o clock do jogo, flush do save, retomar sem perder estado.
- **AC-008.3** — Saída: salvar antes de fechar; sem perda de recorde da sessão.
- **AC-008.4** — Nome/avatar do perfil só em leitura na tela de recordes; nunca escrever no perfil do sistema.
- **AC-008.5** — Rodar em Title Takeover (memória cheia), não em modo applet.
- **AC-008.6** — Troca docked ↔ handheld em runtime (ver SPEC-004 AC-004.8): sem crash, sem perder estado/save/posição/frame, sem reiniciar o jogo, sem corromper o framebuffer. Detecção via applet (`AppletHookType_OnOperationMode`) e/ou evento de resize do SDL; a apresentação é pausada (não a lógica) durante a troca, se necessário, e retomada depois. A extensão procedural da borda (SPEC-004 AC-004.15) e os assets de UI (AC-004.11) são re-layoutados na mesma troca, sem reload e sem vazamento.

## Oráculo

Teste manual em hardware / Ryujinx + checklist; teste host simula sleep/resume.

## Testes

- `tests/integration/test_lifecycle.py` (a criar, com simulação host).
- `tests/unit/test_widescreen_switch.py` — troca de modo simulada (AC-008.6, lado host).
