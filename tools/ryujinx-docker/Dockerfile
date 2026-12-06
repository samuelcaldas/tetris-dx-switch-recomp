# Ryujinx test image — tdx-ryujinx:1.4.0
#
# Purpose: run the Tetris DX Switch NRO under Ryujinx on mc106475 (remote
# Docker), where the host has a real AMD GPU (Ellesmere RX 470/480/570/580)
# and 16 CPUs — unlike the Muse VM, where headless Ryujinx aborts with
# SIGABRT (exit 134) right after GPU init under llvmpipe.
#
# Build (on mc106475, from the staged context in ~/ryujinx-docker-test/build):
#   docker build -t tdx-ryujinx:1.4.0 .
#
# The build context must contain, next to this Dockerfile:
#   ryujinx-1.4.0-linux_x64.tar.gz  (official Ryubing 1.4.0 tarball, SHA-256
#                                    a1fba9f2036af5bb8550b92b8aeaf3e5aba3ff5cdab9438bc64236a19307eeb9)
#   tetrisdx.nro                    (project NRO to test; baked in for a self-contained test image)
#   hello.nro                       (libnx hello-world NRO — environmental control: if this
#                                    aborts too, the failure is the emulator/GPU path, not the game)
#   run-ryujinx.sh                  (entrypoint)
#
# The player ROM is NOT baked into the image. It is bind-mounted at run
# time (read-only) at /home/ryujinx/sdcard and staged by the entrypoint
# into the per-run data dir, because the game verifies the player's ROM
# at startup (SPEC-001). ROM path on the server: ~/ryujinx-docker-test/rom/
#
# Run (iGPU /dev/dri first; fall back to llvmpipe by dropping --device):
#   docker run --rm --name tdx-ryujinx-test \
#     --device /dev/dri/card1 --device /dev/dri/renderD128 \
#     --group-add video --group-add render \
#     -v ~/ryujinx-docker-test/rom:/home/ryujinx/sdcard:ro \
#     -v ~/ryujinx-docker-test/runs:/home/ryujinx/runs \
#     tdx-ryujinx:1.4.0 --timeout 120 tetrisdx
#   docker run --rm --name tdx-ryujinx-hello \
#     --device /dev/dri/card1 --device /dev/dri/renderD128 \
#     --group-add video --group-add render \
#     -v ~/ryujinx-docker-test/runs:/home/ryujinx/runs \
#     tdx-ryujinx:1.4.0 --timeout 90 hello
#
# Ryujinx refuses to run as root, so the image runs as user `ryujinx`
# (uid 1000). Logs, screenshots and verdict.json land in
# ~/ryujinx-docker-test/runs/ryujinx-<stamp>/ on the host.
FROM ubuntu:24.04

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update && apt-get install -y --no-install-recommends \
    xvfb \
    x11-apps \
    imagemagick \
    mesa-vulkan-drivers \
    libvulkan1 \
    vulkan-tools \
    libgl1 \
    libdrm2 \
    libxkbcommon0 \
    libwayland-client0 \
    libicu74 \
    libssl3 \
    ca-certificates \
    libfontconfig1 \
    libfreetype6 \
    libx11-6 libxext6 libxrandr2 libxcursor1 libxi6 libxinerama1 libxss1 \
    libasound2t64 \
    python3 \
    procps \
    && rm -rf /var/lib/apt/lists/*

# A imagem ubuntu:24.04 já traz o usuário `ubuntu` (uid 1000, já no grupo
# video 44) e não traz o grupo `render`: renomeia o usuário para ryujinx
# (mantendo uid 1000 — o mesmo do samuelcaldas no host, então o volume
# de runs alinha a posse dos arquivos) e cria/adiciona o grupo render.
RUN (getent group render || groupadd -g 109 render) \
    && usermod -l ryujinx -d /home/ryujinx -m ubuntu \
    && groupmod -n ryujinx ubuntu \
    && usermod -aG render ryujinx \
    && id ryujinx

COPY ryujinx-1.4.0-linux_x64.tar.gz /tmp/ryujinx.tar.gz
RUN mkdir -p /home/ryujinx/ryujinx \
    && tar xzf /tmp/ryujinx.tar.gz -C /tmp \
    && mv /tmp/publish /home/ryujinx/ryujinx/publish \
    && rm /tmp/ryujinx.tar.gz \
    && mkdir -p /home/ryujinx/runs /home/ryujinx/nros /home/ryujinx/sdcard \
    && chown -R ryujinx:ryujinx /home/ryujinx \
    && chmod 755 /home/ryujinx /home/ryujinx/runs

# Test NROs baked in (build artifacts, not the ROM — no ROM bytes inside).
COPY tetrisdx.nro hello.nro /home/ryujinx/nros/
RUN chown ryujinx:ryujinx /home/ryujinx/nros/*.nro

COPY run-ryujinx.sh /usr/local/bin/run-ryujinx.sh
# 755 (não só +x): o script roda como o usuário ryujinx, que precisa de
# LEITURA para o interpretador abrir o shebang — modo 771 (--x para
# others) dá "Permission denied" no exec.
RUN chmod 755 /usr/local/bin/run-ryujinx.sh

USER ryujinx
ENV XDG_RUNTIME_DIR=/tmp/xdg-runtime-1000 \
    SDL_AUDIODRIVER=dummy \
    LANG=C.UTF-8

ENTRYPOINT ["/usr/local/bin/run-ryujinx.sh"]
