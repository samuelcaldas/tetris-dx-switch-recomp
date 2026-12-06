# SPEC-006 — Input Switch → joypad GB

- **Status:** RED
- **Objetivo:** mapear Joy-Con / Pro Controller para o joypad GB com latência de 1 frame e sem input perdido.
- **Não-objetivos:** 2 jogadores locais; touch para jogar.

## Critérios de aceitação

- **AC-006.1** — Mapa padrão: D-pad → D-pad, A (girar) → A, B → B, Start → +, Select → −. Analógico esquerdo opcional, desligado por padrão.
- **AC-006.2** — Remapeamento persiste por perfil.
- **AC-006.3** — Input gravado (replay) reproduz a mesma partida no host e no Switch.
- **AC-006.4** — HD Rumble curto e opcional em lock/Tetris; nunca contínuo.

## Oráculo

Replay determinístico: mesmo arquivo de inputs → mesmo state hash.

## Testes

- `tests/unit/test_input_mapping.py`, `tests/integration/test_replay.py` (a criar).
