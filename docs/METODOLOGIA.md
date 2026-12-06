# Metodologia — Spec-Driven Dev + TDD

## Regra de ouro

**Nenhum código sem spec. Nenhuma spec sem teste. Nenhum teste sem oráculo.**

- Spec primeiro: o que tem que acontecer, em que condições, e como se verifica.
- Teste antes (ou junto): o teste falha primeiro (RED), a implementação faz passar (GREEN), depois refatora.
- Oráculo: o comportamento de referência é o jogo original — ROM verificada, emulador de referência (SameBoy, como o GB Recompiled usa), ou captura determinística anterior. Nunca “parece certo”.

## Spec-Driven Dev neste projeto

Cada spec vive em `specs/SPEC-xxx-*.md` e tem:

- **ID estável** (`SPEC-001`, …) — citado nos testes e nos commits.
- **Objetivo** em uma frase.
- **Não-objetivos** explícitos — o que fica fora, para não inflar o escopo.
- **Critérios de aceitação** numerados (`AC-001.1`, …) — cada um testável, com entrada, saída esperada e tolerância.
- **Oráculo** — como se prova que está certo.
- **Testes** — IDs dos testes que cobrem cada AC.
- **Riscos** — o que pode invalidar a spec.

Uma spec só é “pronta” quando todos os seus ACs têm teste passando e evidência registrada em `tests/evidence/` (log, hash, captura). Spec sem evidência é rascunho.

Ordem: SPEC-001 (identidade da ROM) → SPEC-010 (build Switch) é a ordem de dependência. Não pular para widescreen ou patches antes de boot + CPU + save estarem verdes.

## TDD neste projeto — pirâmide

```
        E2E Switch (hardware / Ryujinx) — poucos, lentos, manuais
      ─────────────────────────────────────────────
      Integração host: gerado vs interpretador, 1.800 frames, PCM, save
      ─────────────────────────────────────────────
      Unidade host: CPU, MBC1, PPU, APU, save, input — muitos, rápidos
```

1. **Unidade (host, Python/C, rápido):** cada componente do runtime isolado. Ex.: MBC1 troca de banco, SRAM lê/escreve 8 KiB, paleta CGB converte 15→32 bits. Roda em `python3 -m unittest` / `ctest`, sem Switch e sem ROM.
2. **Integração / diferencial (host):** o padrão do GB Recompiled e do GBARecomp — rodar o **mesmo** input no código gerado e no interpretador e comparar passo a passo. Meta inicial, herdada deles: 500.000 passos sem divergência para Tetris DX, e 1.800 frames com o mesmo state SHA-256. Fallbacks do interpretador são **contados e registrados**, nunca escondidos.
3. **E2E (Switch):** boot até o título, jogar uma partida, salvar, fechar, reabrir com o recorde. Poucos testes, mas são os que decidem se uma release existe.

### Ciclo RED → GREEN → REFACTOR, aplicado aqui

- **RED:** escrever o teste do AC antes da implementação. Ele deve falhar por motivo certo (ex.: `test_switch_runtime_pending` — runtime Switch ainda não existe). Teste que passa sem implementação é teste errado.
- **GREEN:** implementar o mínimo para passar. Sem otimização prematura — o GB Recompiled documenta otimizações rejeitadas por medição (ex.: lazy PPU revertido); nós fazemos igual: medir antes de otimizar.
- **REFACTOR:** só com os testes verdes, e rodando a suíte inteira depois.

### O que é “verde” aqui

- `tools/run_tests.py` (ou `python3 -m unittest discover -s tests`) sai com código 0.
- Testes de ROM identidade passam sempre — são o portão de entrada.
- Testes pendentes são `expectedFailure` explícitos, com o ID da spec — não são testes apagados nem `skip` silencioso.
- Evidência diferencial (state hash, PCM hash, contagem de fallbacks) é salva em `tests/evidence/<data>-<spec>.json`, não só impressa no terminal.

## Ferramentas e convenções herdadas

- **Do PRET:** hash pinado da ROM, `make compare`-style — nosso `tools/check_rom.py` é o equivalente. Build reproduzível, toolchain pinada.
- **Do GB Recompiled:** `ctest` + testes em Python para o runner, captura determinística, Pan Docs como primeira referência de hardware, SameBoy como segunda.
- **Do TetroidDX:** patches com `sub_exact`/`replace_exact` — cada patch afirma quantas vezes casou e falha alto. Nenhum patch silencioso.
- **Do GBARecomp:** modo estrito (`STRICT_STATIC`-style) — um dia, um flag que aborta no primeiro fallback em vez de cair no interpretador, para medir cobertura real.
- **Do Switch/SDL2:** dois jobs — host (testes) + Switch (NRO) — como th075-switch. O job de host nunca depende de hardware Switch.

## O que NÃO fazer

- Não escrever código de runtime Switch antes da SPEC-010 estar escrita.
- Não “melhorar” o jogo (Hard Drop, Hold, etc.) antes da SPEC-009 — e sempre desligado por padrão, como o TetroidDX faz.
- Não commitar ROM, save real de jogador, nem código gerado com dados da ROM. O gerado é artefato de build, não fonte.
- Não afirmar compatibilidade sem evidência: “roda” sem log/hash/captura não conta.
