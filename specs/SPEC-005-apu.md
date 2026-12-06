# SPEC-005 — APU: 4 canais GB → PCM

- **Status:** RED
- **Objetivo:** sintetizar os 4 canais (2 pulse, 1 wave, 1 noise) com envelope/sweep fiéis, em PCM a 44.100 Hz, sem drift.
- **Não-objetivos:** regravar música; trocar o driver de som do jogo.

## Critérios de aceitação

- **AC-005.1** — 44.100 amostras por 4.194.304 ciclos, sem drift (acumulador racional exato, como o GB Recompiled documenta).
- **AC-005.2** — Mesma sequência de inputs → mesmo PCM SHA-256 em duas execuções (captura de 10 s reproduzível).
- **AC-005.3** — Latência Switch < 30 ms para SFX de rotação/encaixe.
- **AC-005.4** — Mute persiste por perfil e não muda o jogo.

## Oráculo

PCM hash comparável ao do GB Recompiled; captura determinística.

## Testes

- `tests/unit/test_apu.py`, `tests/integration/test_audio_capture.py` (a criar).
