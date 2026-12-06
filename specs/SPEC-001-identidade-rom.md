# SPEC-001 — Identidade da ROM

- **Status:** verde
- **Objetivo:** garantir que todo o trabalho usa exatamente a mesma ROM, verificada por hash, e que nenhuma outra ROM entra silenciosamente.
- **Não-objetivos:** desmontar o jogo; validar gameplay.

## Critérios de aceitação

- **AC-001.1** — O arquivo é `Tetris DX (World) (SGB Enhanced) (GB Compatible).gbc`, 524.288 bytes.
- **AC-001.2** — SHA-256 `d349dc93423c6abcd775d3b6a8797df715a44a42ec837afb21bf17ae43b40a9e`.
- **AC-001.3** — MD5 `65973d7a1446346294f8ca9d2d1b7e66` e CRC32 `69989152` (o mesmo que o TetroidDX exige).
- **AC-001.4** — Header checksum `0x30` válido; cart type `0x03` (MBC1+RAM+BATTERY); RAM `0x02` (8 KiB SRAM); CGB flag `0x80`; SGB flag `0x03`.
- **AC-001.5** — `tools/check_rom.py` falha (exit != 0) para qualquer outro arquivo.

## Oráculo

`roms.sha1`-style do PRET: hash pinado em `rom/verified/SHA256SUMS.txt` e em `tools/check_rom.py`. `make compare` deles é o modelo.

## Testes

- `tests/test_rom_identity.py::TestRomIdentity` — AC-001.1 a AC-001.5.
