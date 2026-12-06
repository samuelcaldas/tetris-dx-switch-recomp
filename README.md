# Tetris DX — Recompilação Estática para Nintendo Switch

**ROM alvo:** `Tetris DX (World) (SGB Enhanced) (GB Compatible).gbc`
**Plataforma alvo:** Nintendo Switch (ARM64, Horizon OS)
**Método:** Recompilação estática — decompilar o código LR35902 (Game Boy Color) e recompilar para ARM64 nativo, sem emular a CPU em runtime.

> Este projeto é um trabalho de engenharia reversa de grande porte. Não é um port por emulação e não é um fim de semana de trabalho. O objetivo aqui é deixar a base verificada, documentada e organizada para executar por fases.

## ROM verificada

| Campo | Valor |
|---|---|
| Arquivo | `Tetris DX (World) (SGB Enhanced) (GB Compatible).gbc` |
| Tamanho | 524.288 bytes (512 KiB, 32 bancos de 16 KiB) |
| Título interno | `TETRIS DX` |
| SHA-256 | `d349dc93423c6abcd775d3b6a8797df715a44a42ec837afb21bf17ae43b40a9e` |
| MD5 | `65973d7a1446346294f8ca9d2d1b7e66` |
| Header checksum | `0x30` — válido |
| CGB flag `0x143` | `0x80` — GBC enhanced, compatível com GB clássico |
| SGB flag `0x146` | `0x03` — Super Game Boy enhanced |
| Cart type `0x147` | `0x03` — MBC1 + RAM + BATTERY |
| ROM size `0x148` | `0x04` — 512 KiB |
| RAM size `0x149` | `0x02` — 8 KiB SRAM com bateria |
| Entry point | `0x0100`: `00 C3 50 01` (`NOP; JP $0150`) |

Original em: `rom/original/`
Cópia de trabalho — não editar o original: use `rom/verified/` quando for gerar derivados.

## Estrutura

```
tetris-dx-switch-recomp/
├── rom/
│   ├── original/          # zip + .gbc originais, intocáveis
│   └── verified/          # cópias de trabalho, hashes, dumps
├── docs/
│   ├── ROM.md             # análise do header e do cartucho
│   ├── ARQUITETURA.md     # como a recompilação estática vai funcionar
│   ├── MAPEAMENTO.md      # GB -> Switch: CPU, PPU, APU, I/O, save, perfil
│   └── ROADMAP.md         # fases, critérios de pronto e riscos
├── src/
│   ├── cpu/               # código recompilado / lifting LR35902 -> ARM64
│   ├── ppu/               # renderizador GBC + camada widescreen
│   ├── apu/               # APU GB -> áudio Switch
│   ├── io/                # joypad, timers, interrupções, link
│   ├── save/              # SRAM 8 KiB -> save data do Switch por perfil
│   ├── switch/            # app Switch: perfil, save, UI, boot
│   └── game/              # patches de jogo (widescreen, menus, etc.)
├── tools/                 # disassembler, lifting, verificação
├── assets/                # bordas, paletas, UI widescreen (originais, não extraídos da ROM)
├── build/                 # saídas de build (NRO/NSP gerados aqui, nunca commitados com a ROM)
└── tests/                 # testes de paridade GB vs recompilado
```

## O que “todas as capacidades” significa aqui

Mapeado em `docs/MAPEAMENTO.md`, em resumo:

- **CPU LR35902** → ARM64 estático, com MBC1, bancos, interrupções e timing preservados
- **PPU GBC** → framebuffer 160×144 original, paletas CGB, modo SGB traduzido para borda/arte
- **Widescreen** → camada de apresentação: área de jogo preservada, laterais preenchidas (não é esticar o jogo)
- **APU** → 4 canais GB para o mixer do Switch
- **Save 8 KiB com bateria** → save data do Switch, um por perfil de usuário
- **Perfil no Switch** → seleção de usuário do sistema, save separado por perfil
- **Input** → Joy-Con / Pro Controller mapeado para D-pad + A/B/Start/Select
- **Link cable** → sem equivalente direto; precisa de substituto (local wireless / online) ou ficar fora do escopo inicial

## Decisão de toolchain — decidida 2026-12-06: homebrew libnx/devkitPro

**Escolhido: homebrew (devkitPro / libnx), NRO via Atmosphère.** SDK oficial fora — exigiria cadastro Nintendo e NDA.

**Base do recompilador — decidida junto: GB Recompiled (MIT), não escrever um do zero.** Ver `docs/REFERENCIAS.md`. Ele já testou exatamente esta ROM (500.000 passos, 1.800 frames, state SHA-256 `4bf4c98f…`, 545 fallbacks — herdamos essa ressalva). O TetroidDX já provou o mesmo caminho para Tetris DX, só que para Android. Nosso trabalho é o port Switch: trocar `platform_sdl.cpp` de desktop pela camada Switch em `src/switch/` (SPEC-010).

**Método: spec-driven dev + TDD.** Specs em `specs/` (SPEC-001 a SPEC-010), metodologia em `docs/METODOLOGIA.md`, testes em `tests/` com `python3 tools/run_tests.py` — hoje 12 testes, OK com 4 expected failures (runtime Switch ainda não existe, por desenho).

## Instalação no Switch (Atmosphère)

Baixe o NRO pronto na [página de releases](../../releases) (a partir da v0.1.0). Você precisa de um Switch com Atmosphère e do dump da **sua própria** ROM de Tetris DX — o NRO não contém a ROM.

1. No cartão SD, crie a pasta `switch/tetrisdx/` (caminho completo: `sdmc:/switch/tetrisdx/`).
2. Copie o `tetrisdx.nro` da release para dentro dela.
3. Copie a sua ROM para a mesma pasta, com este nome exato: `Tetris DX (World) (SGB Enhanced) (GB Compatible).gbc`. O jogo verifica a ROM na inicialização (512 KiB, SHA-256 `d349dc93…40a9e`, CRC32 `69989152`) e não abre sem ela, ou com uma ROM diferente.
4. Abra o hbmenu em modo de RAM total (**Title Takeover**: segure R ao abrir um jogo qualquer). O modo applet (abrir o hbmenu pelo Álbum) tem pouca RAM para este jogo.
5. No hbmenu, abra **Tetris DX**.

- **Saves:** um por perfil do Switch, em `sdmc:/switch/tetrisdx/profiles/<seu-perfil>/tetrisdx.sav` (8 KiB, a SRAM do cartucho). O save é gravado ao suspender/sair.
- **Controles:** D-pad move, A gira, B gira (sentido oposto), Start é `+`, Select é `−`.
- **Resolução:** o jogo é 160×144 com escala inteira; docked usa 1920×1080 e portátil 1280×720, com borda procedural nas laterais. Trocar docked ↔ portátil durante o jogo só recalcula a apresentação, sem reiniciar.
- **2 jogadores:** local wireless entre 2 Switches com o jogo (ldn); ainda sem teste em hardware real.

> Status: pré-lançamento. O NRO já boota e roda no Ryujinx (docked e portátil) e o CI está verde, mas a tela-título, o gameplay, o input e o save ainda não foram confirmados em hardware real. Veja o que foi testado em cada release.

## Próximo passo imediato

Fase 0 em `docs/ROADMAP.md`: desmontar a ROM, identificar o mapa de memória, o layout da SRAM e os pontos de entrada do jogo, antes de escrever qualquer código ARM64.
