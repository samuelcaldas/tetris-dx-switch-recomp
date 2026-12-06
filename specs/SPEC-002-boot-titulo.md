# SPEC-002 — Boot até a tela-título

- **Status:** verde em 2026-12-06 — AC-002.1 a AC-002.4 passam (evidência: `tests/evidence/2026-12-06-fallback-4000-framebuffer.json`); AC-002.3 passa no domínio CGB 5-bit, AC-002.4 passa com ressalva: Start no frame 620 não avança (lockout na intro/fade-in do título), Start no frame 700 avança para ENTRY
- **Objetivo:** o projeto gerado abre, executa o boot do jogo e chega à tela-título, respondendo a input, sem crash em 1.800 frames.
- **Não-objetivos:** gameplay completo; som perfeito (ver SPEC-005).

## Critérios de aceitação

- **AC-002.1** — Com o input vazio, o gerado chega à tela-título em até N frames (N a fixar na primeira medição, e depois pinado — sem “às vezes chega”).
- **AC-002.2** — 1.800 frames sem crash, sem fallback não registrado, com state SHA-256 reproduzível em duas execuções.
- **AC-002.3** — O frame da tela-título é pixel-idêntico ao do interpretador (mesmo framebuffer 160×144, mesma paleta CGB).
- **AC-002.4** — Pressionar Start na tela-título avança para o menu de modos.

## Oráculo

Diferencial gerado vs interpretador (GB Recompiled), e comparação com SameBoy para o frame de referência.

## Testes

- `tests/integration/test_boot_title.py` (a criar) — AC-002.1 a AC-002.4.
- Hoje: `tests/test_switch_runtime_pending.py::test_boot_title_pending` — expectedFailure até existir o runtime.
