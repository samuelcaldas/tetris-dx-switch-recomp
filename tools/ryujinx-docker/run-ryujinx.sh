#!/usr/bin/env bash
# run-ryujinx.sh — entrypoint do container tdx-ryujinx.
#
# Roda o Ryujinx sob Xvfb, headless (--no-gui), com timeout, e emite o
# veredicto com o mesmo vocabulário do harness tools/ryujinx_test.sh:
#   LOAD_FAIL / CRASHED / RUNNING_AT_TIMEOUT / INCONCLUSIVE_ALIVE / EXITED_EARLY
# (CONTAMINATED não se aplica aqui: a checagem de vazamento de ROM é feita
# antes, no harness da VM — ver tools/check_rom_leak.py.)
#
# Uso:
#   run-ryujinx.sh --help-check
#       Só valida o ambiente: Ryujinx --no-gui --help + vulkaninfo.
#   run-ryujinx.sh [--timeout SEG] [--docked|--handheld] <hello|tetrisdx|/caminho/nro>
#       Roda o NRO indicado. `hello` e `tetrisdx` são os NROs embutidos em
#       /home/ryujinx/nros/. O modo padrão é docked (1920x1080); handheld
#       usa --disable-docked-mode (1280x720). Não há troca em runtime.
#
# Saída por execução em /home/ryujinx/runs/ryujinx-<stamp>/:
#   ryujinx.log, xvfb.log, screenshot-1/2.png, verdict.json
# (esse diretório normalmente é um volume montado do host.)
set -u

RYU_BIN="/home/ryujinx/ryujinx/publish/Ryujinx"
RYU_SH="/home/ryujinx/ryujinx/publish/Ryujinx.sh"
RUNS_DIR="/home/ryujinx/runs"
NROS_DIR="/home/ryujinx/nros"
SDCARD_MOUNT="/home/ryujinx/sdcard"

TIMEOUT_SEC=120
DOCKED_MODE="docked"
TARGET=""

log() { printf '%s\n' "$*"; }

while [ $# -gt 0 ]; do
    case "$1" in
        --help-check) MODE="check"; shift ;;
        --docked)     DOCKED_MODE="docked"; shift ;;
        --handheld)   DOCKED_MODE="handheld"; shift ;;
        --timeout)    TIMEOUT_SEC="$2"; shift 2 ;;
        --timeout=*)  TIMEOUT_SEC="${1#--timeout=}"; shift ;;
        -h|--help)    echo "Uso: $0 [--help-check] [--timeout SEG] [--docked|--handheld] <hello|tetrisdx|/caminho/nro>"; exit 0 ;;
        *)            TARGET="$1"; shift ;;
    esac
done

mkdir -p "$XDG_RUNTIME_DIR" 2>/dev/null && chmod 700 "$XDG_RUNTIME_DIR" 2>/dev/null || true

# ---------------------------------------------------------------------------
# --help-check: valida o ambiente sem rodar jogo.
# ---------------------------------------------------------------------------
if [ "${MODE:-run}" = "check" ]; then
    log "== tdx-ryujinx environment check =="
    "$RYU_BIN" --no-gui --help 2>&1 | head -2
    log "-- vulkaninfo --summary --"
    vulkaninfo --summary 2>&1 | head -20
    log "-- /dev/dri --"
    ls -la /dev/dri/ 2>&1
    exit 0
fi

[ -n "$TARGET" ] || { echo "nenhum NRO informado (hello | tetrisdx | /caminho/nro)" >&2; exit 2; }

case "$TARGET" in
    hello)    NRO="$NROS_DIR/hello.nro" ;;
    tetrisdx) NRO="$NROS_DIR/tetrisdx.nro" ;;
    *)        NRO="$TARGET" ;;
esac
[ -f "$NRO" ] || { echo "NRO não encontrado: $NRO" >&2; exit 2; }

STAMP="$(date +%Y-%m-%d_%H%M%S)"
EVDIR="$RUNS_DIR/ryujinx-$STAMP"
mkdir -p "$EVDIR/data"
log "== Ryujinx em container: $NRO =="
log "NRO SHA-256: $(sha256sum "$NRO" | cut -d' ' -f1)"
log "NRO tamanho: $(stat -c%s "$NRO") bytes"
log "Modo: $DOCKED_MODE (docked=1920x1080, handheld=1280x720)"
sha256sum "$NRO" > "$EVDIR/nro.sha256"

# O jogo lê a ROM do jogador em sdmc:/switch/tetrisdx/ e verifica o SHA-256
# no startup (SPEC-001). A ROM vem bind-mountada (só leitura) em
# /home/ryujinx/sdcard; aqui ela é copiada para o data-dir da execução.
if [ -d "$SDCARD_MOUNT/switch/tetrisdx" ]; then
    mkdir -p "$EVDIR/data/sdcard/switch/tetrisdx"
    cp "$SDCARD_MOUNT"/switch/tetrisdx/*.gbc "$EVDIR/data/sdcard/switch/tetrisdx/" 2>/dev/null \
        && log "ROM do jogador copiada para o SD emulado (sdcard/switch/tetrisdx/)" \
        || log "WARN: nenhuma .gbc em $SDCARD_MOUNT/switch/tetrisdx/ — o jogo vai falhar na verificação de ROM"
else
    log "INFO: sem SD montado em $SDCARD_MOUNT (ok para hello.nro; tetrisdx precisa da ROM)"
fi

# Xvfb próprio, na resolução do modo.
DISPLAY=":99"
if [ "$DOCKED_MODE" = "handheld" ]; then
    Xvfb "$DISPLAY" -screen 0 1280x720x24 > "$EVDIR/xvfb.log" 2>&1 &
else
    Xvfb "$DISPLAY" -screen 0 1920x1080x24 > "$EVDIR/xvfb.log" 2>&1 &
fi
XVFB_PID=$!
sleep 3

RYU_ARGS=(--no-gui)
[ "$DOCKED_MODE" = "handheld" ] && RYU_ARGS+=(--disable-docked-mode)
RYU_ARGS+=(--root-data-dir "$EVDIR/data" --disable-shader-cache "$NRO")

RUNLOG="$EVDIR/ryujinx.log"
(
    cd "$EVDIR" || exit 1
    DISPLAY="$DISPLAY" timeout "$TIMEOUT_SEC" "$RYU_SH" "${RYU_ARGS[@]}" > "$RUNLOG" 2>&1
    echo "RYUJINX_EXIT=$?" >> "$RUNLOG"
)

# Screenshot do X ainda com o Xvfb no ar.
DISPLAY="$DISPLAY" import -window root "$EVDIR/screenshot-1.png" 2>/dev/null || log "WARN: screenshot-1 falhou"
sleep 2
DISPLAY="$DISPLAY" import -window root "$EVDIR/screenshot-2.png" 2>/dev/null || true
kill "$XVFB_PID" 2>/dev/null; wait "$XVFB_PID" 2>/dev/null

# ---------------------------------------------------------------------------
# Veredicto (mesma lógica de tools/ryujinx_test.sh).
# ---------------------------------------------------------------------------
VERDICT="UNKNOWN" BOOT="?"
if grep -qE "Couldn't load|not supported by Ryujinx" "$RUNLOG"; then
    VERDICT="LOAD_FAIL"; BOOT="NO"
    log "LOAD_FAIL: Ryujinx recusou o arquivo"
elif grep -qiE "InvalidResultException|Aborted|Unhandled exception|Fatal error" "$RUNLOG" \
    || grep -qE "RYUJINX_EXIT=(134|139)" "$RUNLOG"; then
    # 134 = SIGABRT, 139 = SIGSEGV. "Fatal error" é o marcador do crash
    # .NET no log; "Aborted" só aparece na mensagem do shell, não no log.
    VERDICT="CRASHED"; BOOT="?"
    log "CRASHED: exceção/abort no log do Ryujinx"
elif grep -q "RYUJINX_EXIT=124" "$RUNLOG"; then
    # Processo vivo até o timeout NÃO prova boot por si só — mas o
    # "Application Loaded" + loop de render (PrintGpuInformation) +
    # serviços HLE (SurfaceFlinger/Hid) provam que o jogo rodou.
    # (hello.nro 2026-12-06: vivo 90 s com SurfaceFlinger CreateLayer.)
    if grep -qE "Application Loaded|PrintGpuInformation|SurfaceFlinger|ServiceHid" "$RUNLOG"; then
        VERDICT="RUNNING_AT_TIMEOUT"; BOOT="YES"
        log "RUNNING_AT_TIMEOUT: emulador seguiu rodando até o timeout — boot aparente OK"
    else
        VERDICT="INCONCLUSIVE_ALIVE"; BOOT="UNKNOWN"
        log "INCONCLUSIVE_ALIVE: processo vivo até o timeout, sem evidência no log de que o jogo carregou"
    fi
else
    VERDICT="EXITED_EARLY"; BOOT="?"
    log "EXITED_EARLY: processo saiu antes do timeout (código em ryujinx.log)"
fi

# Linhas de GPU para o relatório (o que importa aqui é se o Vulkan
# inicializou e com qual dispositivo — llvmpipe vs AMD RADV).
GPU_LINE="$(grep -iE 'Vulkan|deviceName|Physical Device|GPU' "$RUNLOG" | head -5 | tr '\n' '; ')"

log "boot: $BOOT"
log "gpu: ${GPU_LINE:-"(nenhuma linha de GPU no log)"}"
log "Evidência: $EVDIR"
printf '{"nro": "%s", "nro_sha256": "%s", "verdict": "%s", "boot": "%s", "mode": "%s", "timeout_sec": %s, "gpu": "%s", "evidence": "%s"}\n' \
    "$NRO" "$(cut -d' ' -f1 "$EVDIR/nro.sha256")" "$VERDICT" "$BOOT" "$DOCKED_MODE" "$TIMEOUT_SEC" \
    "$(printf '%s' "$GPU_LINE" | sed 's/"/\\"/g')" "$EVDIR" > "$EVDIR/verdict.json"
log "VEREDICTO: $VERDICT"
[ "$VERDICT" = "LOAD_FAIL" ] || [ "$VERDICT" = "CRASHED" ] || [ "$VERDICT" = "INCONCLUSIVE_ALIVE" ] || [ "$VERDICT" = "EXITED_EARLY" ] && exit 1
exit 0
