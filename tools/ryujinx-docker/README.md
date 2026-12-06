# Ryujinx em container (mc106475, Docker remoto)

Por que: na VM do Muse o Ryujinx headless aborta (SIGABRT, exit 134) logo
após a init da GPU, sob llvmpipe com 1,5 CPU. O mc106475 tem 16 CPUs e
uma GPU AMD Ellesmere (RX 470/480/570/580) com `/dev/dri/card1` +
`renderD128` — dá para testar o NRO lá, com Vulkan RADV de verdade,
sem depender da VM.

## Arquivos

- `Dockerfile` — imagem `tdx-ryujinx:1.4.0` (ubuntu:24.04 + Mesa Vulkan +
  Xvfb + Ryujinx 1.4.0 Ryubing, usuário não-root `ryujinx` uid 1000).
- `run-ryujinx.sh` — entrypoint: sobe Xvfb, roda o NRO headless com
  timeout, tira screenshots, emite o veredicto (mesmo vocabulário de
  `tools/ryujinx_test.sh`).
- O tarball do Ryujinx e os NROs **não** vivem aqui: entram no contexto
  de build na hora de montar o stage no servidor (ver abaixo). A ROM do
  jogador **nunca** entra na imagem — é bind-mountada só-leitura em
  `/home/ryujinx/sdcard` na hora de rodar.

## Montar o stage no servidor e buildar

```sh
# na VM do Muse (contexto docker mc106475 já ativo):
ssh mc106475-wg 'mkdir -p ~/ryujinx-docker-test/build ~/ryujinx-docker-test/rom/switch/tetrisdx ~/ryujinx-docker-test/runs'
scp tools/ryujinx-docker/Dockerfile tools/ryujinx-docker/run-ryujinx.sh \
    mc106475-wg:~/ryujinx-docker-test/build/
scp tools/ryujinx/ryujinx-1.4.0-linux_x64.tar.gz \
    mc106475-wg:~/ryujinx-docker-test/build/
scp ../tdx-repos-copy/build/switch/build/tetrisdx.nro \
    build/devkitpro-image/hello/hello.nro \
    mc106475-wg:~/ryujinx-docker-test/build/
scp "rom/original/Tetris DX (World) (SGB Enhanced) (GB Compatible).gbc" \
    mc106475-wg:~/ryujinx-docker-test/rom/switch/tetrisdx/
ssh mc106475-wg 'cd ~/ryujinx-docker-test/build && docker build -t tdx-ryujinx:1.4.0 .'
```

## Rodar

> **Aprendido em 2026-12-06 (ver `tests/evidence/2026-12-06-ryujinx-docker.md`):**
>
> - `--shm-size=4g` é obrigatório: o `/dev/shm` padrão de 64 MB faz o
>   Ryujinx abortar (`AccessViolationException` em `SetHeapSize64`,
>   exit 134) logo após a init da GPU.
> - `--group-add` precisa dos **GIDs numéricos** do host (`video` 44,
>   `render` **990** — não 109): o nome resolve dentro da imagem e o
>   acesso a `renderD128` continua negado.
> - **Nunca rodar o NRO a partir de bind-mount `:ro`**: o Ryujinx
>   rejeita o arquivo (`LOAD_FAIL`). Copiar o NRO para um volume
>   gravável antes (ex.: o próprio `runs/`).
> - Sem DRI3 sob Xvfb o Ryujinx cai para llvmpipe mesmo com a GPU
>   passada — boot/título ok, performance real não testável assim.

```sh
G1=$(stat -c %g /dev/dri/card1); G2=$(stat -c %g /dev/dri/renderD128)

# Checagem de ambiente (Ryujinx --help + vulkaninfo, sem jogo):
docker run --rm --name tdx-ryujinx-check --shm-size=4g \
  --device /dev/dri/card1 --device /dev/dri/renderD128 \
  --group-add $G1 --group-add $G2 \
  tdx-ryujinx:1.4.0 --help-check

# hello-world (controle ambiental — se ele abortar, o problema é o
# emulador/GPU, não o jogo):
docker run --rm --name tdx-ryujinx-hello --shm-size=4g \
  --device /dev/dri/card1 --device /dev/dri/renderD128 \
  --group-add $G1 --group-add $G2 \
  -v ~/ryujinx-docker-test/runs:/home/ryujinx/runs \
  tdx-ryujinx:1.4.0 --timeout 90 hello

# Tetris DX (NRO do CI copiado para volume gravável; ROM do repo montada
# só-leitura — a ROM pode ser :ro, o NRO não):
cp ~/ci-nro-47656487531/build/switch/build/tetrisdx.nro ~/ryujinx-docker-test/runs/
docker run --rm --name tdx-ryujinx-test --shm-size=4g \
  --device /dev/dri/card1 --device /dev/dri/renderD128 \
  --group-add $G1 --group-add $G2 \
  -v ~/repos/tetris-dx-switch-recomp/rom/original:/home/ryujinx/sdcard/switch/tetrisdx:ro \
  -v ~/ryujinx-docker-test/runs:/home/ryujinx/runs \
  tdx-ryujinx:1.4.0 --timeout 120 /home/ryujinx/runs/tetrisdx.nro

# Fallback llvmpipe (sem iGPU): tirar as flags --device/--group-add.
# Handheld (1280x720): acrescentar --handheld antes do alvo.
```

Evidência por execução: `~/ryujinx-docker-test/runs/ryujinx-<stamp>/`
(`ryujinx.log`, `xvfb.log`, `screenshot-1/2.png`, `verdict.json`).
O relatório consolidado vive em
`tests/evidence/2026-12-06-ryujinx-docker.md` (na VM do Muse).

## Limpeza

A imagem tem 982 MB. Para liberar disco no servidor depois do teste:
`docker rmi tdx-ryujinx:1.4.0` e apagar `~/ryujinx-docker-test/`.
**Não rodar `docker builder prune` sem filtro**: em 2026-12-06 o cache
total marcava 67,78 GB reclamáveis, quase todo de outros projetos do
Samuel — um prune geral destruiria o cache alheio. (Só o cache deste
build; nunca tocar nos containers/imagens alheios.)
