# Análise da ROM — Tetris DX

Arquivo verificado em `rom/original/Tetris DX (World) (SGB Enhanced) (GB Compatible).gbc`.

## Identificação

- Título: `TETRIS DX`
- Tamanho: 524.288 bytes
- SHA-256: `d349dc93423c6abcd775d3b6a8797df715a44a42ec837afb21bf17ae43b40a9e`
- MD5: `65973d7a1446346294f8ca9d2d1b7e66`
- Header checksum: `0x30`, válido — a ROM não está corrompida no header e o dump é íntegro nesse nível.

## Header decodificado

| Offset | Campo | Valor | Interpretação |
|---|---|---|---|
| `0x100` | Entry | `00 C3 50 01` | `NOP; JP $0150` — início normal de GB |
| `0x134` | Title | `TETRIS DX` | — |
| `0x143` | CGB flag | `0x80` | GBC enhanced, roda também em GB/GB Pocket/SGB |
| `0x146` | SGB flag | `0x03` | Super Game Boy enhanced — tem dados SGB (borda/paletas) |
| `0x147` | Cart type | `0x03` | MBC1 + RAM + BATTERY |
| `0x148` | ROM size | `0x04` | 512 KiB — 32 bancos × 16 KiB |
| `0x149` | RAM size | `0x02` | 8 KiB de SRAM externa |
| `0x14A` | Destination | `0x00` | Japão? No dump World, `0x00` = Japão no campo, mas o cartucho é World — não confiar só nisso |
| `0x14C` | Version | `0x00` | v1.0 |

## O que o cartucho implica para a recompilação

### MBC1 + bateria — o ponto mais importante do save

- **MBC1:** banking de ROM (bancos `0x4000–0x7FFF`) e de RAM. O código recompilado precisa reproduzir a troca de banco exatamente, porque o jogo chama código/dados em bancos diferentes. Erro aqui = crash ou gráfico corrompido.
- **RAM 8 KiB com bateria:** é onde vivem os dados persistentes do Tetris DX — recordes, configurações e progresso. Não é “save state” do emulador: é SRAM do cartucho.
- **Na recompilação:** essa SRAM vira um arquivo de 8 KiB no save data do Switch (ver `MAPEAMENTO.md`). O layout interno (o que é recorde, o que é config, checksum interno se houver) só será conhecido após a desmontagem — **não assumir layout antes da Fase 0**.

### GBC + SGB ao mesmo tempo

- Em GBC, o jogo usa paletas de cor e VRAM dupla.
- Em SGB, usa borda e paletas SGB.
- No Switch não existe nem GBC nem SGB: os dois viram camadas de apresentação. A paleta CGB é a base; os dados SGB viram borda/arte opcional na camada widescreen, não hardware SGB emulado.

### O que ainda falta mapear (Fase 0)

- [ ] Mapa de bancos: o que vive em cada banco de 16 KiB (código, tiles, mapas, música, dados SGB)
- [ ] Layout da SRAM de 8 KiB: offsets de recordes/config, checksum, valor inicial
- [ ] Rotinas de save/load: onde o jogo lê/escreve SRAM, e quando faz flush
- [ ] Uso de link cable: Tetris DX tem modo 2 jogadores por cabo — confirmar se o código de link está presente e como isolar
- [ ] Timers, interrupções VBlank/HBlank e uso de DMA — afetam o timing da recompilação
- [ ] Tabelas de música/SFX e o driver de som usado
