# Roadmap

## Fase 0 — Fundação (agora)
- [x] Pasta criada, ROM extraída e verificada (SHA-256, header checksum)
- [x] Docs de ROM, arquitetura, mapeamento e roadmap
- [ ] Desmontar a ROM (disassembler GB, ex.: `mgbdis` / Ghidra com processador LR35902)
- [ ] Mapa de bancos e de funções; identificar entry, main loop, VBlank handler
- [ ] Mapear SRAM 8 KiB: offsets, checksum, rotinas de save/load
- [ ] Mapear uso de SGB e de link cable (SGB: pacotes MLT_REQ/DATA_SND/MASK_EN localizados na investigação da borda; link cable não mapeado — ver docs/PLANO-2P.md)
- [x] Decidir toolchain: **libnx/devkitPro (homebrew) para validar** vs SDK oficial (se houver acesso) — decidido: homebrew com libnx/devkitPro.

**Critério de pronto:** mapa de memória + layout de SRAM documentados, sem código ARM64 ainda.

## Fase 1 — Runtime Switch mínimo
- [ ] Projeto libnx: janela, input, áudio PCM, loop 59,73 Hz (camada escrita em src/switch/platform_switch.cpp e compilada no host; build ARM64 pendente)
- [x] PPU: renderizar 160×144 com paletas CGB, escala inteira — via runtime do GB Recompiled, validado no host: framebuffer 0/23.040 px vs PyBoy no domínio 5-bit.
- [ ] Save: ler/escrever arquivo de 8 KiB por perfil, flush atômico
- [ ] Seletor de perfil do sistema na abertura

**Critério de pronto:** tela de teste (não o jogo) renderizando e salvando por perfil.

## Fase 2 — Lifting + primeira recompilação
- [x] Ferramenta de lifting LR35902 → C (adaptar uma existente) — GB Recompiled 0.1.0 adotado como base.
- [x] Recompilar boot + tela-título; comparar frame a frame com emulador GB — framebuffer idêntico ao PyBoy no domínio 5-bit (gerado 650 = PyBoy 739).
- [x] Fallback interpretado documentado para trechos não resolvíveis — site 004:4000 coberto com --add-entry-point; fallbacks 131 → 0.

**Critério de pronto:** título do Tetris DX abre no Switch e responde a input.

## Fase 3 — Jogo completo 1P
- [ ] Todos os bancos recompilados, modos de jogo, música/SFX
- [ ] Testes de paridade com inputs gravados
- [ ] Save/load de recordes validado ida e volta com `.sav` de emulador

**Critério de pronto:** dá para jogar uma partida completa, salvar recorde, fechar e reabrir com o recorde lá.

## Fase 4 — Widescreen e acabamento
- [ ] Camada widescreen (arte lateral, sem distorcer o jogo)
- [ ] Opções: escala, filtro, botões, rumble, idioma do port
- [ ] Sleep/resume, saída limpa, tratamento de save corrompido

**Critério de pronto:** build jogável em hardware, com as opções funcionando.

## Camada Switch (SPEC-010)
- [ ] Build ARM64: gerar tetrisdx.nro com devkitA64 (bloqueado nesta VM: sem devkitPro instalado e o Docker não inicia containers; caminho: container devkitpro/devkita64 ou CI)
- [ ] Testar o NRO no Ryujinx: boot, título, gameplay básico e save (depende do NRO; Ryujinx 1.4.0 instalado, harness em tools/ryujinx_test.sh)
- [ ] CI com dois jobs: host (testes) + Switch (NRO)

## Fase 5 — Multiplayer (se for seguir)
- [x] Decidir: fora do escopo, local wireless ou 2P no mesmo console — decidido 2026-12-06: **local wireless, 2 consoles (Opção B do docs/PLANO-2P.md)**; reimplementação delegada em 2026-12-06 01:52 -03. Pré-requisito Fase 0 do plano: mapear o protocolo serial do DX por trace (o protocolo documentado é do Tetris de 1989, não do DX).
- [ ] Só entrar aqui com a Fase 3 estável.

## Riscos principais

1. **Código GB dinâmico** — saltos por tabela e dados/código misturados podem forçar fallback interpretado em trechos.
2. **Timing** — VBlank/Timer/DMA precisam ser fiéis, senão música e input dessincronizam.
3. **Save** — layout de SRAM desconhecido até a Fase 0; checksum interno pode invalidar saves importados se for mal mapeado.
4. **SDK oficial** — sem ele, o resultado é homebrew (NRO), não NSP de eShop. Isso é limitação de distribuição, não de engenharia.
5. **Escopo** — widescreen “de verdade” (alargar o campo) mudaria o jogo; manter como camada de apresentação evita isso.
