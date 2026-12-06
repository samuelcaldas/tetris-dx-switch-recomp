# Specs — índice

Spec-driven dev: cada spec tem objetivo, não-objetivos, critérios de aceitação testáveis (AC-xxx), oráculo e testes que a cobrem. Ordem de dependência: 001 → 010.

| Spec | Título | Status |
|---|---|---|
| SPEC-001 | Identidade da ROM | ✅ verde — `tests/test_rom_identity.py` |
| SPEC-002 | Boot até a tela-título | ✅ verde em 2026-12-06 — AC-002.3 no domínio 5-bit, AC-002.4 com lockout de intro anotado |
| SPEC-003 | CPU LR35902 + MBC1 + fallback | ✅ verde em 2026-12-06 — fallbacks 0, diferencial estrito 500k/500k |
| SPEC-004 | PPU CGB + widescreen (apresentação) | 🔴 RED |
| SPEC-005 | APU — 4 canais → PCM | 🔴 RED |
| SPEC-006 | Input Switch → joypad GB | 🔴 RED |
| SPEC-007 | Save SRAM 8 KiB por perfil | 🔴 RED |
| SPEC-008 | Lifecycle Switch: perfil, sleep, saída | 🔴 RED |
| SPEC-009 | Patches opcionais (estilo TetroidDX) | 🟡 rascunho — só depois de 002–007 verdes |
| SPEC-010 | Build libnx/devkitPro + CI | 🔴 RED |
| SPEC-011 | 2P wireless (local, 2 consoles) | 🟡 PARTIAL — host-validado; hardware pendente |

Regra: uma spec só muda para verde com teste passando **e** evidência em `tests/evidence/`. Ver `docs/METODOLOGIA.md`.
