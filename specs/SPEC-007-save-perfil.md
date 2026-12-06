# SPEC-007 — Save SRAM 8 KiB por perfil

- **Status:** RED
- **Objetivo:** a SRAM de 8 KiB do cartucho vira um arquivo de 8 KiB por perfil de usuário do Switch, com escrita atômica e compatibilidade com `.sav` de emulador.
- **Não-objetivos:** save-state extra; ranking online; nuvem.

## Critérios de aceitação

- **AC-007.1** — Um save por perfil; trocar de perfil recarrega o save daquele perfil e nunca mistura recordes.
- **AC-007.2** — Arquivo interno sempre 8 KiB, mesmo layout da SRAM. Escrever no jogo → mesmo byte no arquivo.
- **AC-007.3** — Escrita atômica (temp + rename). Nunca truncar o save válido. Flush ao escrever, ao suspender e ao sair.
- **AC-007.4** — Importar `.sav` de 8 KiB de emulador para o perfil atual, com confirmação; exportar idem.
- **AC-007.5** — Save corrompido (checksum interno do jogo, quando mapeado): não apagar — backup + valores padrão + aviso ao usuário.
- **AC-007.6** — Ida e volta: save escrito no Switch é aceito pelo SameBoy/emulador, e vice-versa.

## Oráculo

Comparação byte a byte do arquivo de 8 KiB; teste de ida e volta com SameBoy.

## Testes

- `tests/unit/test_save.py`, `tests/integration/test_save_roundtrip.py` (a criar).
- Hoje: `tests/test_switch_runtime_pending.py::test_save_per_profile_pending` — expectedFailure.
