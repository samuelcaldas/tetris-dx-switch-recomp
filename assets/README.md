# Assets — inventário

> **Estado atual (2026-12-06): `assets/` não contém nenhum arquivo.**
> Tudo que o port mostra hoje é procedural (gerado por código) ou do sistema.
> Esta página é o inventário oficial: todo asset novo entra aqui com
> resolução nativa e regra de escala, e o teste
> `tests/unit/test_widescreen_switch.py::test_asset_inventory_matches_disk`
> falha se existir um bitmap em `assets/` sem estar listado.
> Nada aqui é "final" por omissão — placeholder está marcado como tal.

## Regra de escala (SPEC-004 AC-004.9)

- **Bitmaps são autorados em 1080p nativo** (ex.: painel lateral 400×1080
  docked). No handheld, downscale limpo por 720/1080 = 2/3 com sampler
  filtrado. **Nunca** upscale de um asset feito só para 720p.
- **UI gerada por código / vetorial é preferível**: não tem resolução nativa
  e re-layouta exata em qualquer tamanho (é o que a arte lateral faz hoje).
- **Pixel art do jogo (160×144)** é outro domínio: nearest-neighbor em
  escala inteira, separada dos assets de UI. Nunca filtrada, nunca esticada.
- **Troca docked ↔ handheld**: assets são RE-LAYOUTADOS (dest rects
  recalculados), nunca recarregados. A textura 1080p é carregada uma vez e
  reutilizada; o caminho de re-layout (`src/switch/presentation.h`) não
  aloca nada — 1.000 ciclos dock/undock dão resultados idênticos
  (teste `test_relayout_no_drift`).
- Métricas de UI são proporcionais à altura da tela: título 32 px @720p /
  48 px @1080p, corpo 20/30, pequeno 16/24, margem 16/24, acento 2/3 px.
  Mesma proporção nas duas resoluções = mesma legibilidade.

## Inventário

| Asset | Tipo | Resolução nativa | Status | Escala |
|---|---|---|---|---|
| Arte lateral widescreen | procedural — **extensão da borda original do jogo** (`src/switch/border.*`, `border_sample.h`) | motivo de 4 tiles 8×8 + paletas CGB, render por índice | **final (procedural)** — motivo amostrado do BG map do jogo no title screen (tiles 89/88, paletas [2,2,1,1], período 4); tiles nítidos N×N em 720p (40 px) e 1080p (56 px); resto < 1 tile em faixa sólida | re-layout exato; atlas construído 1× e reutilizado; sem reload, sem vazamento |
| Arte lateral (fallback) | procedural (retângulos + linha de acento, `platform_switch.cpp:switch_draw_side_bars`) | — (vetorial por código) | **placeholder v1** — painel plano escuro + linha rosa; usado só até a borda ser amostrada (ou se a amostragem falhar) | re-layout exato; acento 2 px @720p / 3 px @1080p |
| Ícone do NRO | — | — | **placeholder** — `elf2nro` sem `--icon` usa o padrão | — |
| Fonte / texto de UI | — | — | **placeholder** — não há renderização de texto no port ainda (seletor de perfil é o applet do sistema) | métricas em `presentation.h` já definidas (32/20/16 @720p, 48/30/24 @1080p) |
| Tela de recordes / menus do port | — | — | **não existe** — UI do port é trabalho futuro (SPEC-009) | — |
| Pixel art do jogo | framebuffer 160×144 do runtime | 160×144 | **final por desenho** — nearest-neighbor, escala inteira (4×/5× @720p, 4×/7× @1080p) | nunca filtrada, nunca esticada |

## Quando um bitmap chegar

1. Autorar em 1080p nativo (ou maior, com downscale para 1080p na build).
2. Registrar nesta tabela: arquivo, resolução, onde é usado.
3. Carregar uma única vez (1080p) e reutilizar nas duas resoluções;
   na troca de modo, só recalcular o dest rect
   (`switch_asset_fit_rect` para conter, `switch_asset_cover_rect` para
   cobrir a barra lateral sem bandas).
4. Rodar `tests/unit/test_widescreen_switch.py` — o teste de inventário
   vai exigir que o arquivo esteja listado aqui.
