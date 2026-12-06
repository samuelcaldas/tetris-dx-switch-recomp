# Referências investigadas — o que aprender com Pokémon e com os recomps

Investigação feita em 2026-12-06. Cópias locais de referência (só código, sem ROM) em `research/upstream/`. Nada aqui distribui ROM.

## Decisão que estas referências sustentam

**Não escrever um recompilador GB do zero. Usar o GB Recompiled (MIT) como base, trocar a camada SDL2 de desktop pela camada Switch (libnx + SDL2 do devkitPro), e seguir o padrão do TetroidDX para patches e do PRET para verificação.**

Motivo: o GB Recompiled já testou exatamente esta ROM, e o TetroidDX já provou o mesmo caminho para Tetris DX — só que para Android. Nosso trabalho é o port Switch, não reinventar o lifting.

## 1. PRET — pokered / pokecrystal: decompilação matching

- `pret/pokered` (Red/Blue) e `pret/pokecrystal` (Crystal) são desmontagens completas em assembly RGBDS que **reconstroem a ROM byte a byte**. O teste de verdade é `make compare` contra `roms.sha1`.
- Crystal 1.0 SHA1 `f4cd194bdee0d04ca4eac29e09b8e4e9d818c133`, 1.1 `f2f52230b536214ef7c9924f483392993e226cfb`.
- Método: separar código/dados por banco, dar nome a cada função/rótulo, extrair gfx/texto/mapas com ferramentas próprias, e manter o build reproduzível com RGBDS pinado (1.0.4). O código-fonte é legível; a ROM é o oráculo.
- **Lição para nós:** o oráculo byte-a-byte é o padrão ouro. Tetris DX **não tem** um PRET equivalente — não existe desmontagem matching pública dele. Por isso não vamos tentar uma decompilação PRET-style do zero; vamos pelo caminho recomp, onde o oráculo é comportamental (frames, estado, PCM, save), não byte-a-byte da ROM reconstruída.

## 2. SM83-PC / PokeRBY e PokeCrystal (fork melodicalbuild)

- Os forks mantêm **duas branches separadas**: `decompiled-source` é a matching decompilation (referência, CI verifica cada push), e `main` é onde o jogo passa a rodar nativamente no PC com o SM83-PC, que recompila o assembly. “Nada de `main` volta para `decompiled-source`.”
- O motor SM83-PC compila o código do jogo para PC, sem emular a CPU do console; os assets são lidos da cópia do jogador.
- **Lição para nós:** separar **referência** (ROM original, intocável, hash pinado) de **port** (código gerado + runtime). É exatamente a separação `rom/original/` vs `src/generated/` + `src/switch/` que adotamos. E: nunca deixar patch do port contaminar a referência.

## 3. GB Recompiled — arcanite24/gb-recompiled (base escolhida)

- “Turns Game Boy and Game Boy Color ROMs into portable C projects. It analyzes LR35902 code, emits generated C, and links that code with a shared SDL2 runtime for video, audio, input, persistence, and hardware timing.”
- Pipeline: `ROM -> decoder and analyzer -> IR + metadata -> generated C project + versioned runtime snapshot -> host compiler -> executable`, com fallback seguro para o interpretador quando a análise estática não cobriu um alvo.
- O runtime compartilhado cobre DMG/CGB, mappers comuns, SDL vídeo/áudio/input, battery saves, RTC e savestates.
- **Evidência direta para Tetris DX:** “Tetris DX received a fresh generated-project optimization smoke on 2026-07-13. Generated and interpreted execution matched for 500,000 steps, and the stable-span and scalar PPU paths produced the same 1,800-frame state SHA-256, `4bf4c98fec004470ea680ce89e27aa6971fccd232d6b7ca0fa84076c58431bdf`.”
- **Ressalva honesta, que herdamos:** “The generated workload still records 545 interpreter fallbacks over 1,800 frames, so this is CGB behavior/performance evidence rather than a fallback-free analyzer-coverage claim.” Ou seja: funciona, mas ainda não é 100% estático para Tetris DX. Nosso SPEC-003 tem que medir e reduzir fallbacks, não fingir que são zero.
- CGB implementado: seleção automática por `0x143`, KEY1/double-speed, VBK/SVBK, paletas CGB, HDMA, OAM DMA. Gaps conhecidos: boot ROM CGB não emulada, DIV de boot, FF56 infravermelho stub, serial/link incompleto.
- Metodologia de teste deles, a copiar: testes de repositório + suítes externas, comparação com SameBoy, captura determinística de frame/áudio/estado, e “claims tied to reproducible evidence”. O `AGENTS.md` deles exige consultar Pan Docs primeiro e SameBoy como segunda referência quando ambíguo.

## 4. TetroidDX — contactvirgilio/TetroidDX (o precedente exato para esta ROM)

- “Tetris DX (Game Boy Color) on Android, built by **statically recompiling** the game with GB Recompiled, not by emulating it.”
- Exige exatamente a nossa ROM: `Tetris DX (World) (SGB Enhanced).gbc` (No-Intro, CRC32 `69989152`) — **o CRC32 da nossa ROM confere: `69989152`**.
- **Padrão de patch que vamos copiar:** “The gameplay changes are small Game Boy assembly patches applied at build time. Instead of changing the game permanently, each patch jumps to a short routine that checks one bit of an options byte in unused ROM space and then runs either the original code or the modified code.” Com tudo desligado, o jogo roda o código original.
- **Padrão de patch de projeto que vamos copiar:** `android/patch_project.py` — cada edição usa `sub_exact`/`replace_exact` que **afirma quantas vezes casou e falha alto se mudar** (“expected N match(es), got M”). Isso é TDD aplicado a patch de código gerado: upstream mudou, o build quebra em vez de silenciosamente não aplicar.
- Detalhes verificados no código clonado (`research/upstream/TetroidDX/android/tdx_platform.inc`): byte de opções em `0x7FFF` (banco 1) e `0x17FFF` (banco 5), ghost em `0x3900`, randomizer em `0x3FFF`, sincronizado **a cada frame** pelo app. Save/settings ficam numa pasta `TetroidDX` no armazenamento do aparelho.
- Layout do repo deles: workflow GitHub Actions faz tudo (checagem da ROM, patch, recomp, build Android, checagem final de que o APK não contém dados da ROM). Vamos espelhar isso para Switch em CI.

## 5. GBARecomp — mstan/gbarecomp (o ecossistema recomp mais maduro)

- Traduz ARM/Thumb GBA para C++, compila nativo e liga contra runtime compartilhado que modela PPU, áudio, DMA, timers, interrupções, saves, GPIO. Mantém “a safe interpreter/self-healing tier for code that cannot yet be resolved statically”.
- Pipeline em 4 passos: analyzer descobre código e resolve dispatch direto/indireto; emitter gera C++ em shards; compilador normal compila com o runtime; em runtime, código não resolvido cai no interpretador e pode virar cache nativo persistente.
- Jogos-alvo incluem Pokémon Gen 3 (Ruby/Sapphire/FireRed/LeafGreen/Emerald) e Minish Cap — os Pokémon GBA são o equivalente, uma geração depois, do que PRET fez para GB/GBC.
- **Widescreen adaptativo, a lição central:** “genuinely wider logical view — not a stretch, crop, or zoom… Each game still owns the parts only its engine understands: background streaming, room or field boundaries, actor visibility, sprite clipping, camera policy, menus, and HUD placement.” Para Tetris DX, que não tem câmera nem mundo rolável, isso confirma nosso SPEC-004: widescreen é apresentação lateral, não alargamento do campo.
- Multiplayer por link: cada peer roda o conjunto completo de GBAs virtuais; a rede carrega **só inputs**, e as transferências seriais ficam na timeline emulada compartilhada. É o modelo a seguir se um dia fizermos 2P — e o motivo de deixarmos link fora do escopo inicial.
- Saves: SRAM, EEPROM, Flash modelados, com saves normais separados de save-states.

## 6. N64Recomp — o padrão de tradução literal

- “The recompiler works by accepting a list of symbols and metadata alongside the binary with the goal of splitting the input binary into functions that are each individually recompiled into a C function… Instructions are processed one-by-one and corresponding C code is emitted.” Exemplo: `addiu $r4, $r4, 0x20` vira `ctx->r4 = ADD32(ctx->r4, 0X20);`, `jal` vira chamada de função.
- `jalr` / ponteiros de função viram `LOOKUP_FUNC`, com o runtime mantendo a tabela de seções carregadas.
- **Lição:** tradução literal + escape hatch explícito para o indireto. É o mesmo desenho do GB Recompiled (função por função, fallback interpretador). Não tentar “otimizar” a tradução antes de ela estar correta.

## 7. Ports Switch com devkitPro/libnx + SDL2 (o precedente de plataforma)

- O padrão que se repete: devkitPro (`switch-dev`, `switch-sdl2`, `switch-mesa`), libnx, SDL2 para input/áudio, NRO, Atmosphère, **Title Takeover (segurar R ao abrir um jogo) porque o modo applet tem pouca RAM**. Ex.: Super3DXPlus-NX usa `switch-dev`, `switch-sdl2`, `switch-mesa`, `switch-glad`.
- th075-switch e SheepDogWolf-NX: build no container oficial `devkitpro/devkita64` no GitHub Actions, **segundo job builda para Linux e roda os testes de host** — exatamente a separação host/Switch que o nosso TDD precisa.
- Golden Balloon NX (Diddy Kong Racing, baseado em decomp): “game code is compiled natively for the Switch's ARM64 CPU. The Switch version uses libnx/devkitA64, SDL2 for input/audio and Mesa/OpenGL for rendering.”
- **Lição:** a camada SDL2 do GB Recompiled não precisa ser reescrita do zero para Switch — o devkitPro já tem SDL2 para Switch. O trabalho é: trocar `platform_sdl.cpp` de desktop por uma variante Switch (input hid via SDL2, áudio, vídeo, save por perfil via libnx, lifecycle sleep/resume), e manter o resto do runtime igual. É o SPEC-010.
