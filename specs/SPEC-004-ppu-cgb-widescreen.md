# SPEC-004 — PPU CGB + widescreen (apresentação)

- **Status:** RED
- **Objetivo:** renderizar o jogo em 160×144 com paletas CGB fiéis, e apresentar em widescreen sem distorcer nem mudar a lógica.
- **Não-objetivos:** alargar o campo de jogo; mudar resolução lógica; inventar gráficos novos para o campo.

## Critérios de aceitação

- **AC-004.1** — Framebuffer 160×144, paletas CGB 15-bit, VBK, HDMA e OAM DMA conforme GBC.md do GB Recompiled.
- **AC-004.2** — Escala inteira (4×/5×), nearest-neighbor, sem blur. Bloco do Tetris continua quadrado.
- **AC-004.3** — Widescreen = área de jogo centralizada + laterais com arte/UI. Nenhum pixel do jogo é esticado para 16:9.
- **AC-004.4** — Modos: Original (4:3 com bordas) / Widescreen (arte lateral) / Tela cheia (escala inteira). A escolha persiste por perfil.
- **AC-004.5** — Dados SGB (borda/paletas) viram arte de borda opcional, não hardware SGB.

## Resolução dinâmica docked / handheld (2026-12-06)

- **AC-004.6** — Docked (HDMI): apresentação em 1920×1080; jogo 160×144 em escala inteira 7× (1120×1008 @400,36) no modo Widescreen, 4× no modo Original.
- **AC-004.7** — Handheld: apresentação em 1280×720; jogo em escala inteira 5× (800×720 @240,0) no modo Widescreen, 4× no modo Original.
- **AC-004.8** — A troca docked ↔ handheld em runtime não pode quebrar o jogo: sem crash, sem perder estado, save, posição ou frame; sem reiniciar o jogo; sem corromper o framebuffer. Só a apresentação muda (escala inteira recalculada, janela/renderer redimensionados, laterais redesenhadas). Detecção via applet (`AppletHookType_OnOperationMode`) e/ou evento de resize do SDL; apresentação pausada (não a lógica) durante a troca, se necessário.

## Assets nas duas resoluções (2026-12-06)

- **AC-004.9** — Assets de apresentação em resolução suficiente para 1080p (ou vetorial / gerado por código com escala), downscale limpo para 720p; nunca upscale de um asset feito só para 720p. Pixel art do jogo continua nearest-neighbor em escala inteira, separada dos assets de UI.
- **AC-004.10** — UI legível nas duas resoluções: métricas proporcionais à altura da tela (título 32 px @720p / 48 px @1080p, corpo 20/30, pequeno 16/24); nenhum rect de UI fora da tela ou sobre a área de jogo.
- **AC-004.11** — Na troca de modo, os assets são re-escalados / re-layoutados junto, sem reload que trave o jogo e sem vazar memória a cada troca (re-layout puro, sem alocação; 1.000 ciclos dock/undock idênticos).

## Borda original estendida proceduralmente (2026-12-06)

Em vez de criar arte lateral nova, ESTENDER a borda original do jogo:

- **AC-004.12** — Fonte: a moldura de tiles do campo no jogo (BG map em VRAM), amostrada em runtime a partir dos índices — não de um bitmap rasterizado. No title screen (frame 600, SCY=112): linha superior com tiles 89/88 alternados e paletas [2,2,1,1], motivo de período 4 `[(89,pal2),(88,pal2),(89,pal1),(88,pal1)]`. A borda SGB (256×224) é a alternativa documentada, NÃO usada: o runtime não implementa SGB, e os offsets ROM dos dados CHR/PCT não foram localizados (ver `src/switch/border_sample.h`).
- **AC-004.13** — Render por índice: cada pixel do tile 8×8 vira um bloco N×N nítido na resolução de saída (nearest / recálculo por índice) com a cor da paleta CGB, sem blur e sem interpolação. O re-render da linha superior a partir dos índices reproduz o framebuffer real 0/1280 px.
- **AC-004.14** — Extensão sem stretch, sem tile cortado, sem gap: só tiles inteiros (`floor(largura / tile_px)`), resto < 1 tile preenchido com a cor da borda do motivo; repetição e espelhamento (REPEAT/MIRROR) suportados. Regra 2D verificada contra o frame real (linhas 14 e 31 do mapa, 0 divergências): tile = motivo[(col+linha) % N], paleta = motivo[col % N].
- **AC-004.15** — Responsivo: o layout da extensão é recalculado na troca docked ↔ handheld em runtime, junto com AC-004.8 (mesma troca sem quebrar o jogo). A quantidade de repetição muda com a largura disponível; o jogo centralizado continua em escala inteira. Se a borda estendida ficar repetitiva demais, registrar como limitação e propor o ajuste mínimo (ex.: espelhar em vez de repetir) — nunca trocar silenciosamente por arte nova.
- **Limitação registrada (2026-12-06):** o motivo é um xadrez pastel de 2 tiles sólidos (tiles 88/89 são sólidos), então a extensão é um xadrez regular — repetitivo por natureza, mas é o padrão real do jogo, não arte inventada. O modo MIRROR existe para quebrar a repetição se o Samuel preferir; hoje o padrão é REPEAT (fiel ao original). Amostragem: uma vez, no início — a linha precisa ficar bit-idêntica por
30 frames antes de ser aceita (o corte boot→title e as escritas de
mapa/atributos não caem no mesmo frame; aceitar a primeira linha periódica
travava um motivo transitório). Linhas sólidas de período 1 (telas de
boot/logo) são rejeitadas; sem borda periódica estável em 1800 tentativas
(~30 s), cai para os painéis planos v1.

## Oráculo

Comparação de frame com SameBoy no domínio CGB 5-bit (como o Crystal Recompiled faz); captura PPM com hash.

## Testes

- `tests/unit/test_ppu.py`, `tests/integration/test_widescreen.py` (a criar) — AC-004.1 a AC-004.5.
- `tests/unit/test_widescreen_switch.py` — AC-004.6 a AC-004.11 (layout 720p/1080p, troca simulada, métricas de UI, fit de assets, inventário).
- `tests/unit/test_border_switch.py` — AC-004.12 a AC-004.15 (amostragem do VRAM real, render por índice pixel a pixel, REPEAT/MIRROR, re-layout).
- Evidência: `tests/evidence/2026-12-06-vram-title-600.json` (VRAM + paletas no frame 600), `tests/evidence/2026-12-06-border-720p.ppm`, `tests/evidence/2026-12-06-border-1080p.ppm` (apresentação renderizada nas duas resoluções).
