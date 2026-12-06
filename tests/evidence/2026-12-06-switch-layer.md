# Evidência — camada Switch (2026-12-06)

Camada de plataforma Switch + resolução dinâmica + assets + extensão
procedural da borda. Implementado e validado no host; NRO/hardware
pendentes (sem toolchain nesta VM).

## O que foi implementado

- `src/switch/platform_switch.cpp` (+ `platform_switch.h`): implementa a
  API `gb_platform_*` sobre SDL2 do devkitPro + libnx (vídeo 160×144,
  áudio 44,1 kHz, input Joy-Con/Pro, save por perfil, lifecycle,
  `switch_fill_rom()` com verificação SHA-256/CRC32).
- Helpers puros (host-testáveis, sem libnx/SDL): `rom_verify.h`,
  `input_switch.h`, `widescreen.h/.c`, `save.h/.c`, `lifecycle.h`,
  `presentation.h`, `border.h/.c`, `border_sample.h`.
- `tools/patch_switch_project.py`: gera `build/switch/` a partir de
  `build/generated-tetrisdx-4000/` (remove os bytes da ROM, injeta
  `switch_fill_rom`, troca `platform_sdl.cpp` por `platform_switch.cpp`,
  registra `--add-entry-point 4:4000`). Modos `--check` e `--dry-run`;
  falha alto com a âncora nomeada.
- `src/switch/CMakeLists.txt`: build devkitA64 → `tetrisdx.nro`.

## Resolução dinâmica (SPEC-004 AC-004.6–8, SPEC-008 AC-008.6)

| | Handheld | Docked |
|---|---|---|
| Apresentação | 1280×720 | 1920×1080 |
| Original | 4× — 640×576 @320,72 | 4× — 640×576 @640,252 |
| Widescreen / Fullscreen | 5× — 800×720 @240,0 | 7× — 1120×1008 @400,36 |
| Laterais | 240/240 | 400/400 |

Detecção por dois sinais: hook libnx `AppletHookType_OnOperationMode` e
evento SDL `WINDOWEVENT_RESIZED`/`SIZE_CHANGED`. A troca recalcula só o
viewport de escala inteira; PC/ciclos/SRAM/framebuffer não são tocados
(teste host: troca simulada com estado bit-idêntico; 1.000 ciclos
dock/undock idênticos). Tamanho zero transitório pausa só a apresentação.

## Assets (SPEC-004 AC-004.9–11)

`assets/` não tem nenhum bitmap (verificado por teste). Arte lateral é
procedural; ícone do NRO, fontes e menus/records são placeholders
marcados em `assets/README.md`. Regra: bitmaps em 1080p nativo, downscale
limpo 2/3 para 720p, nunca upscale de 720p. UI proporcional à altura:
título 32/48 px, corpo 20/30, pequeno 16/24 (720p/1080p). Re-layout na
troca sem reload e sem alocação.

## Borda original estendida (SPEC-004 AC-004.12–15)

**Fonte (verificada, não assumida):** a moldura de tiles do campo no jogo,
amostrada do VRAM em runtime. Dump real no frame 600
(`2026-12-06-vram-title-600.json`, LCDC 0xC3, SCX 0, SCY 112): linha
superior visível (mapa linha 14) = tiles 89/88 alternados, paletas
[2,2,1,1] — motivo de período 4
`[(89,pal2),(88,pal2),(89,pal1),(88,pal1)]`. Tiles 88/89 são sólidos
(índices 0 e 2). O re-render da linha superior a partir dos índices
reproduz o framebuffer real **0/1280 px**; o framebuffer inteiro do dump
casa com o PPM do título **0/23040 px**.

**Algoritmo:** render por índice (cada pixel do tile vira um bloco N×N,
nearest, paleta CGB); regra 2D `tile = motivo[(col+linha) % N]`,
`paleta = motivo[col % N]` — verificada com **0 divergências** nas linhas
14 e 31 do mapa (20 colunas cada) e nas bordas da linha 30. Só tiles
inteiros: 1080p = 7 colunas de 56 px + faixa de 8 px; 720p = 6 colunas de
40 px exatas; vertical 19 linhas + 16 px (1080p) / 18 linhas exatas
(720p). Atlas SDL construído uma vez (motivo × motivo, células 8×8) e
reutilizado nas trocas de modo.

**Borda SGB (alternativa, NÃO usada):** o jogo envia pacotes SGB —
rotinas de detecção/envio em ROM 0:130B/12C9, pacotes MLT_REQ em
$1360/$1370, programa de upload DATA_SND no banco 0x1E $4000 (pacotes
$40BE–$412E), MASK_EN $4198/$41A8, cópia de 4 KiB para VRAM $8800
(perto de 0:1239). Mas o runtime não implementa SGB (a borda nunca existe
em estado do runtime) e os offsets ROM dos dados CHR/PCT não foram
localizados. Próximo passo documentado em `border_sample.h`.

**Limitação registrada:** o motivo é um xadrez pastel de 2 tiles sólidos,
então a extensão é um xadrez regular — repetitivo por natureza, mas é o
padrão real do jogo, não arte inventada. Modo MIRROR existe para quebrar
a repetição se preferido; o padrão hoje é REPEAT (fiel ao original).
Amostragem uma vez no início: a linha precisa ficar bit-idêntica por 30
frames antes de ser aceita (o corte boot→title, no frame ~595, e as
escritas de mapa/atributos não caem no mesmo frame — aceitar a primeira
linha periódica travava um motivo transitório de período 2 com borda
branca, verificado no host). Linhas sólidas de período 1 (telas de
boot/logo) são rejeitadas. Sem borda periódica estável em 1800 tentativas
(~30 s), cai para os painéis planos v1.

**Screenshots (apresentação renderizada):**
`2026-12-06-border-720p.ppm`, `2026-12-06-border-1080p.ppm`.

## Testes host

```bash
python3 -m unittest discover -s tests   # 30 testes
```

- `tests/unit/test_widescreen_switch.py` (9): layout 720p/1080p, troca
  simulada, métricas de UI, fit de assets, inventário.
- `tests/unit/test_border_switch.py` (9): amostragem do VRAM real,
  renders pixel a pixel nas duas resoluções (oráculo independente em
  Python), REPEAT/MIRROR, re-layout, rejeições (LCD off, mapa não
  periódico).
- A suíte sai com código não-zero só pelos 3 "unexpected successes"
  desenhados de `tests/test_switch_runtime_pending.py` (o parent remove os
  decoradores `expectedFailure`).

## Não validado

- Build ARM64 completo e NRO; hardware/Ryujinx (seletor de perfil,
  sleep/resume real, `fsync()` em sdmc, renderer acelerado, rumble,
  fluxo real de dock/undock, se o `switch-sdl2` redimensiona a janela
  sozinho ao dockar); CLI exata de `elf2nro`/`nacptool`; amostragem da
  borda em gameplay (por desenho, amostra no title screen).
