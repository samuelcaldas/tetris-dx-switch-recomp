# Arquitetura — Recompilação Estática

## Visão geral

```
ROM .gbc (512 KiB)
   │
   ▼
Desmontagem + análise (Fase 0)
   │  - mapa de bancos, funções, dados, SRAM
   ▼
Lifting LR35902 → IR intermediária
   │  - blocos básicos, controle de fluxo, acesso à memória
   ▼
Geração ARM64 estática
   │  - src/cpu/ (código gerado, versionado com o gerador)
   ▼
Runtime Switch (hand-written, pequeno)
   ├── PPU: 160×144 → framebuffer + widescreen
   ├── APU: 4 canais → PCM
   ├── I/O: input, timers, interrupções
   ├── MBC1: banking + SRAM 8 KiB
   └── Save/Perfil: save data por usuário
   ▼
App Switch (libnx / devkitPro no início)
   └── NRO → teste em hardware / emulador de Switch (dev)
```

## Por que estática e não emulação

- Emulação interpreta o GB em runtime: mais simples, mas paga custo de CPU e tem timing de emulador.
- Recompilação estática traduz o código uma vez: o jogo roda nativo em ARM64, com o runtime só fornecendo hardware virtual (PPU/APU/I/O).
- O preço é a análise: tudo que for dinâmico demais (salto por tabela não resolvido, código em RAM) precisa de fallback ou de anotação manual.

## Componentes

### `src/cpu/` — código recompilado
- Gerado por ferramenta em `tools/`, não escrito à mão.
- Cada função GB vira uma função ARM64, com o endereço GB original como nome/comentário.
- Acesso à memória sempre por helpers (`gb_read8`, `gb_write8`, etc.) — nunca ponteiro direto na RAM do jogo.

### `src/ppu/`, `src/apu/`, `src/io/`
- Runtime hand-written, pequeno e testável sem o jogo.
- PPU e APU recebem os writes de I/O do código recompilado e produzem framebuffer/PCM.
- Timing: VBlank a 59,73 Hz; o jogo não pode rodar “mais rápido que o original”.

### `src/save/`
- Abstração de SRAM: o jogo vê 8 KiB; por baixo, o arquivo de save do perfil.
- Flush atômico, backup em corrupção, import de `.sav`.

### `src/switch/`
- Inicialização libnx, seletor de perfil, loop principal, sleep/resume, saída.
- Nada de lógica de Tetris aqui — só plataforma.

### `src/game/`
- Patches explícitos e versionados: widescreen (apresentação), menus de opções do port, mapeamento de botões.
- Patch nenhum entra silenciosamente: cada um tem documento, endereço afetado e como desligar.

## Testes de paridade

Antes de chamar qualquer fase de “pronta”, comparar GB original vs recompilado:

- [ ] Boot até a tela-título, frame a frame, por N segundos
- [ ] Mesma seed / mesma sequência de inputs → mesmo estado de jogo
- [ ] Save: escrever no GB, ler no Switch e vice-versa (mesmo `.sav` de 8 KiB)
- [ ] Áudio: mesma sequência de notas nos mesmos frames
- [ ] Sem regressão de timing: sem fast-forward acidental

## O que NÃO é este projeto

- Não é um emulador de GB para Switch.
- Não é um remake: gráficos, música e lógica são os originais recompilados.
- Não é um NSP oficial sem SDK Nintendo e sem licença de desenvolvedor.
- Não distribui a ROM: quem compila precisa da própria cópia. O repositório guarda só código, ferramentas e docs.
