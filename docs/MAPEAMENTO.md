# Mapeamento GB → Nintendo Switch

Princípio: **a lógica do jogo não muda; muda a plataforma em volta dela.**
O jogo continua “pensando” em Game Boy (160×144, 59,73 fps, SRAM de 8 KiB). O Switch fornece CPU ARM64, tela, áudio, input, perfil e save — e uma camada de apresentação por cima.

## 1. CPU — LR35902 → ARM64

- Origem: Sharp LR35902, 8-bit, ~4,19 MHz, conjunto próximo ao Z80 sem `IX/IY` e com instruções próprias.
- Alvo: ARM64 do Switch (Cortex-A57, ~1,02 GHz em portátil).
- Método: recompilação estática — cada bloco de código GB vira código ARM64 equivalente, com:
  - registradores GB mapeados para registradores ARM64 / memória local
  - flags (`Z, N, H, C`) preservadas onde o jogo depende delas
  - acesso à memória por funções (não acesso direto), para interceptar MBC1, I/O e SRAM
  - interrupções VBlank, LCD STAT, Timer e Serial reproduzidas no mesmo ponto lógico
- Armadilha: código que se automodifica, dados misturados com código e saltos indiretos por tabela precisam ser resolvidos na desmontagem — é onde recompilação estática de GB mais falha. Se um trecho não for estaticamente resolvível, ele vira fallback interpretado, documentado, não escondido.

## 2. PPU — 160×144 → tela do Switch

- Resolução nativa do jogo: **160×144**. Isso não muda.
- GBC: 2 bancos de VRAM, paletas BG/OBJ de 15 bits, prioridade e atributos.
- Saída: renderizar para um framebuffer 160×144 e escalar com inteiro (ex.: 4× = 640×576, 5× = 800×720) com filtro nearest-neighbor — sem borrar pixel art.
- Efeitos de scanline / LCD podem ser opcionais, nunca padrão.

### Widescreen — como funciona de verdade

O jogo não renderiza em widescreen. O campo de Tetris, os menus e o HUD foram desenhados para 160×144 e a lógica (colisão, spawn, limites) depende disso.

Por isso widescreen aqui é **camada de apresentação**, não mudança de viewport do jogo:

- Área de jogo centralizada, em escala inteira, sem distorção.
- Laterais (720p: ~320 px de cada lado em 5×; 1080p: mais) preenchidas com:
  - arte/borda inspirada no SGB e na caixa do jogo,
  - próximo tetrominó / placar / recordes espelhados (só se for lido da memória do jogo, sem mudar a lógica),
  - fundo animado sutil.
- Nada de esticar 160×144 para 16:9 — isso deforma os blocos e quebra a leitura do jogo.
- Opção no menu: `Original (4:3 com bordas)` / `Widescreen (arte lateral)` / `Tela cheia (escala inteira, sem arte)`.
- Qualquer patch que tente alargar o campo de jogo real (ex.: mais colunas) é outro projeto: mudaria a dificuldade e quebraria os recordes. Não entra sem decisão explícita.

## 3. APU — 4 canais GB → áudio Switch

- Canais: 2 pulse, 1 wave, 1 noise + controle de volume/pan.
- Tradução: sintetizar os 4 canais em software, na taxa do Switch, com o mesmo envelope/sweep — não é tocar samples gravados.
- Música e SFX do Tetris DX continuam sendo gerados pelo driver do jogo recompilado; o Switch só recebe PCM.
- Latência alvo: < 30 ms, para o som de rotação/encaixe não parecer atrasado.

## 4. Input — Joypad GB → Joy-Con / Pro Controller

| GB | Switch (padrão) |
|---|---|
| D-pad | D-pad / analógico esquerdo (opcional, configurável) |
| A | A / B (configurável — no GB, A gira) |
| B | B / A |
| Start | + |
| Select | − |

- Suporte a 1 jogador local no escopo inicial; 2 jogadores locais (Joy-Con separados) só depois que o modo link for decidido.
- HD Rumble: opcional, curto, só em lock de peça / Tetris — nunca contínuo.
- Touch: não usar para jogar; no máximo para menus.

## 5. Save — SRAM 8 KiB com bateria → Save Data do Switch

- Origem: 8 KiB de SRAM externa, MBC1, persistida por bateria.
- Alvo: save data do Switch, via API de save do sistema.
- Regras:
  - **Um save por perfil de usuário do Switch.** O jogo nunca mistura o save do Perfil A com o do Perfil B.
  - O arquivo interno continua tendo 8 KiB e o mesmo layout — a recompilação lê/escreve nele como se fosse SRAM. Isso preserva compatibilidade e facilita importar/exportar um `.sav` de emulador.
  - Escrita atômica: escrever em arquivo temporário + renomear, nunca truncar o save válido. Flush no momento em que o jogo escreve na SRAM e ao sair/suspender.
  - Na suspensão do console (sleep), fazer flush antes de dormir.
  - Corrupção: se o save estiver inválido (checksum interno do jogo, quando mapeado), não apagar — criar backup e iniciar com valores padrão, avisando o usuário.
- Importação: permitir importar um `.sav` de 8 KiB existente (de emulador) para o perfil atual, com confirmação — útil para quem já tem recordes.

## 6. Perfil no Switch

- Na abertura, o Switch pede seleção de usuário (o seletor padrão do sistema). Sem perfil, não há save.
- O perfil selecionado define: pasta de save, recordes exibidos e configurações.
- Trocar de perfil no meio da sessão = recarregar o save daquele perfil (e avisar se houver progresso não salvo).
- Nome/avatar do perfil podem aparecer na tela de recordes — só leitura, nunca escrever no perfil do sistema.
- Contas Nintendo / online: fora do escopo inicial. Ranking online não existe no jogo original e não será inventado aqui.

## 7. Sistema e lifecycle

- Boot: seletor de perfil → carregar save do perfil → tela-título do jogo.
- Sleep/resume: pausar o clock do jogo, flush do save, retomar sem perder estado.
- Saída: salvar antes de fechar; sem “save state” extra do emulador.
- Idioma/região: o jogo é World; manter inglês original. Tradução de textos é patch separado, não parte da recompilação.

## 8. Link cable / multiplayer

- Tetris DX tem modo 2P por cabo link no GB.
- No Switch não há cabo link. Opções, em ordem de viabilidade:
  1. **Fora do escopo inicial** — 1P completo primeiro, link isolado e documentado.
  2. **Local wireless / 2 consoles** — reimplementar o protocolo serial por rede local.
  3. **2P no mesmo console** — dois Joy-Con, reescrever a camada de link para memória compartilhada (muda o jogo, precisa de patch).
- Não prometer netplay online nesta fase.
