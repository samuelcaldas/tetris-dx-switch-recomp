#!/usr/bin/env bash
# ryujinx_test.sh — harness de teste do NRO Tetris DX (Switch homebrew) no Ryujinx.
#
# Uso:
#   tools/ryujinx_test.sh --check
#       Valida o ambiente Ryujinx (binário, versão, Vulkan/llvmpipe, Xvfb,
#       screenshot, usuário não-root). Não precisa de NRO. Saída 0 = OK.
#
#   tools/ryujinx_test.sh [--gui] [--timeout SEG] [--docked|--handheld] <caminho-do.nro>
#       1. Verifica que o NRO NÃO contém bytes da ROM original (header
#          0x100-0x14F, primeiros 256 bytes, SHA-256/MD5 hex em ASCII).
#       2. Roda o Ryujinx com o NRO (headless --no-gui por padrão; --gui abre
#          a janela) sob Xvfb, com timeout, capturando o log.
#       3. Salva logs + screenshots em tests/evidence/ryujinx-<data>/ e
#          imprime o veredicto: load / boot / título / gameplay / save.
#   --docked (padrão): modo docked do Ryujinx (EnableDockedMode=True,
#          1920x1080). --handheld: adiciona --disable-docked-mode
#          (1280x720). Trocar o modo exige reiniciar o emulador: não há
#          troca docked/handheld em runtime no Ryujinx — a troca em
#          runtime só é testável em hardware (ver build/RYUJINX.md).
#   Se o binário de runtime sumiu (VM substituída), o harness tenta
#   recriá-lo com tools/setup-ryujinx.sh a partir do tarball guardado
#   em tools/ryujinx/ (persistente). Sem o tarball, falha explicando.
#
# Notas de ambiente (VM Muse, 2026-12-06):
#   - Ryujinx 1.4.0 (Ryubing, build oficial de https://ryujinx.app/)
#     instalado em /home/ryujinx/ryujinx/publish/Ryujinx (self-contained,
#     .NET 10.0.10 embutido). NÃO roda como root: o próprio Ryujinx recusa
#     ("not intended to be run as administrator") e sai com código 0
#     silencioso. O harness roda o emulador como o usuário dedicado
#     `ryujinx` (uid 1000) quando invocado como root.
#   - ATENÇÃO — VM substituída em 2026-12-06 ~04:19: /home/ryujinx e o
#     usuário `ryujinx` sumiram (fora de /home/hatch é efêmero). O
#     tarball oficial agora fica guardado em tools/ryujinx/ (persistente)
#     e tools/setup-ryujinx.sh recria usuário + runtime a partir dele;
#     este harness chama o setup sozinho se o binário sumir.
#   - Sem GPU nesta VM: Vulkan via llvmpipe (mesa-vulkan-drivers,
#     dispositivo "llvmpipe (LLVM 20.1.2)", Vulkan 1.4.318). Lento, mas
#     suficiente para boot/título. Sem prod.keys e sem firmware instalados:
#     o modo GUI mostra o diálogo RYU-0001 (Keys not found) na primeira
#     execução; homebrew NRO não precisa de keys/firmware.
#   - Nenhum NRO existe ainda nesta fase; --check é o modo usado até lá.
#
# Comando exato que será usado quando o NRO existir:
#   tools/ryujinx_test.sh build/switch/tetrisdx.nro
#   (ou: tools/ryujinx_test.sh --gui --timeout 120 build/switch/tetrisdx.nro)
set -u

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
ROM_SHA256="d349dc93423c6abcd775d3b6a8797df715a44a42ec837afb21bf17ae43b40a9e"
ROM_MD5="65973d7a1446346294f8ca9d2d1b7e66"
ROM_SIZE=524288
EMU_HOME="/home/ryujinx"
EMU_USER="ryujinx"
RYU_BIN="$EMU_HOME/ryujinx/publish/Ryujinx"
RYU_SH="$EMU_HOME/ryujinx/publish/Ryujinx.sh"
EVIDENCE_BASE="$PROJECT_DIR/tests/evidence"

TIMEOUT_SEC=60
GUI_MODE=0
CHECK_MODE=0
DOCKED_MODE="docked"
NRO=""

usage() {
    sed -n '2,32p' "${BASH_SOURCE[0]}" | sed 's/^# \?//'
    exit 2
}

while [ $# -gt 0 ]; do
    case "$1" in
        --check)   CHECK_MODE=1; shift ;;
        --gui)     GUI_MODE=1; shift ;;
        --docked)  DOCKED_MODE="docked"; shift ;;
        --handheld) DOCKED_MODE="handheld"; shift ;;
        --timeout) TIMEOUT_SEC="$2"; shift 2 ;;
        --timeout=*) TIMEOUT_SEC="${1#--timeout=}"; shift ;;
        -h|--help) usage ;;
        --) shift; NRO="${1:-}"; shift; break ;;
        -*) echo "Opção desconhecida: $1" >&2; usage ;;
        *)  NRO="$1"; shift ;;
    esac
done

log() { printf '%s\n' "$*"; }
fail() { printf 'FAIL: %s\n' "$*" >&2; }

# ---------------------------------------------------------------------------
# Quem executa o emulador: nunca root (o Ryujinx recusa e sai 0 silencioso).
# ---------------------------------------------------------------------------
if [ "$(id -u)" -eq 0 ]; then
    EMU_RUN=(runuser -u "$EMU_USER" --)
    EMU_UID="$(id -u "$EMU_USER")"
else
    EMU_RUN=()
    EMU_UID="$(id -u)"
    if [ "$(id -un)" = "root" ]; then fail "não rode como root"; exit 1; fi
fi

# XDG_RUNTIME_DIR válido é exigido pelo SDL3/.NET (sem ele: erro
# "XDG_RUNTIME_DIR is invalid or not set" no log e possível abort).
setup_xdg_runtime() {
    local dir="/run/user/$EMU_UID"
    if [ -w "/run/user" ] 2>/dev/null || [ "$(id -u)" -eq 0 ]; then
        mkdir -p "$dir" 2>/dev/null && chown "$EMU_USER:$EMU_USER" "$dir" 2>/dev/null \
            && chmod 700 "$dir" 2>/dev/null
    fi
    if [ ! -d "$dir" ] || [ ! -w "$dir" ]; then
        dir="/tmp/xdg-runtime-$EMU_UID"
        mkdir -p "$dir" && chmod 700 "$dir"
        if [ "$(id -u)" -eq 0 ]; then chown "$EMU_USER:$EMU_USER" "$dir" 2>/dev/null; fi
    fi
    export XDG_RUNTIME_DIR="$dir"
}

# ---------------------------------------------------------------------------
# Auto-reparo: a VM é substituída e /home/ryujinx some. Se o binário de
# runtime sumiu mas o tarball persistente existe, recria o runtime.
# ---------------------------------------------------------------------------
ensure_runtime() {
    if [ -x "$RYU_BIN" ]; then return 0; fi
    local setup="$PROJECT_DIR/tools/setup-ryujinx.sh"
    if [ "$(id -u)" -ne 0 ]; then
        fail "binário Ryujinx ausente em $RYU_BIN e este shell não é root (não dá para recriar); rode tools/setup-ryujinx.sh como root"
        return 1
    fi
    if [ ! -x "$setup" ]; then fail "binário ausente e $setup não encontrado"; return 1; fi
    log "Binário de runtime ausente — recriando com $setup ..."
    "$setup" || return 1
    [ -x "$RYU_BIN" ]
}

# ---------------------------------------------------------------------------
# --check: valida o ambiente sem precisar de NRO.
# ---------------------------------------------------------------------------
do_check() {
    local ok=1
    log "== Ryujinx --check (sem NRO) =="
    log "Projeto: $PROJECT_DIR"
    if [ -x "$RYU_BIN" ]; then
        log "PASS: binário Ryujinx em $RYU_BIN"
    else
        if ensure_runtime; then
            log "PASS: binário Ryujinx recriado em $RYU_BIN"
        else
            fail "binário Ryujinx ausente em $RYU_BIN"; ok=0
        fi
    fi
    setup_xdg_runtime
    local help_out
    if help_out="$("${EMU_RUN[@]}" "$RYU_BIN" --no-gui --help 2>&1)"; then
        local ver; ver="$(printf '%s' "$help_out" | head -1)"
        log "PASS: --no-gui --help executou como usuário '$EMU_USER': $ver"
    else
        fail "--no-gui --help falhou (código $?)"; ok=0
    fi
    if command -v vulkaninfo >/dev/null 2>&1; then
        if vulkaninfo --summary 2>/dev/null | grep -q "llvmpipe\|lavapipe\|LLVM"; then
            log "PASS: Vulkan via software (llvmpipe) presente: $(vulkaninfo --summary 2>/dev/null | grep -m1 deviceName | sed 's/^[[:space:]]*//')"
        else
            log "WARN: vulkaninfo sem dispositivo llvmpipe visível (ver saída manual)"
        fi
    else
        fail "vulkaninfo ausente (apt install vulkan-tools)"; ok=0
    fi
    for t in Xvfb xvfb-run import python3 timeout; do
        if command -v "$t" >/dev/null 2>&1; then log "PASS: $t presente ($(command -v "$t"))";
        else fail "$t ausente"; ok=0; fi
    done
    if [ "$(id -u)" -eq 0 ] && id "$EMU_USER" >/dev/null 2>&1; then
        log "PASS: usuário não-root '$EMU_USER' (uid $EMU_UID) disponível para rodar o emulador"
    elif [ "$(id -u)" -ne 0 ]; then
        log "PASS: rodando como usuário não-root '$(id -un)'"
    else
        fail "usuário '$EMU_USER' não existe e este shell é root"; ok=0
    fi
    if [ -f "$PROJECT_DIR/rom/verified/SHA256SUMS.txt" ]; then
        log "PASS: ROM de referência pinada em rom/verified/SHA256SUMS.txt (SHA-256 $ROM_SHA256)"
    else
        log "WARN: rom/verified/SHA256SUMS.txt não encontrado; checagem de contaminação usa o hash pinado neste script"
    fi
    if [ "$ok" -eq 1 ]; then log "== CHECK OK: ambiente Ryujinx pronto (sem NRO) =="; return 0;
    else log "== CHECK FALHOU =="; return 1; fi
}

# ---------------------------------------------------------------------------
# Checagem de contaminação: o NRO não pode conter bytes da ROM original.
# Padrões (ROM Tetris DX, SHA-256 $ROM_SHA256):
#   A. header completo 0x100-0x14F (logo Nintendo + "TETRIS DX" + checksum)
#   B. primeiros 256 bytes da ROM (vetores de entrada / código inicial GB)
#   C. SHA-256 e MD5 da ROM como texto ASCII (hex) dentro do NRO
# Nota: o título "Tetris DX" SOZINHO não é verificado: o NACP do próprio
# NRO (homebrew) legitimately carrega o nome do jogo. O que não pode
# aparecer é o bloco de header da ROM / bytes de código GB.
# ---------------------------------------------------------------------------
check_contamination() {
    local nro="$1" out="$2"
    python3 - "$nro" "$out" "$PROJECT_DIR/rom/original/Tetris DX (World) (SGB Enhanced) (GB Compatible).gbc" <<'PYEOF'
import hashlib, sys
nro_path, out_path, ROM = sys.argv[1], sys.argv[2], sys.argv[3]
ROM_SHA256 = "d349dc93423c6abcd775d3b6a8797df715a44a42ec837afb21bf17ae43b40a9e"
ROM_MD5 = "65973d7a1446346294f8ca9d2d1b7e66"
data = open(nro_path, "rb").read()
lines, failed = [], False
def check(name, pattern):
    global failed
    idx = data.find(pattern)
    if idx >= 0:
        lines.append(f"FAIL: {name} encontrado no NRO (offset 0x{idx:x}, {len(pattern)} bytes)")
        failed = True
    else:
        lines.append(f"PASS: {name} ausente do NRO")
try:
    rom = open(ROM, "rb").read()
    assert hashlib.sha256(rom).hexdigest() == ROM_SHA256, "ROM de referência divergiu do hash pinado!"
    assert len(rom) == 524288
    check("header da ROM 0x100-0x14F (logo Nintendo + TETRIS DX)", rom[0x100:0x150])
    check("primeiros 256 bytes da ROM (entry point GB)", rom[:256])
    check("bytes 0x150-0x400 da ROM (código inicial GB)", rom[0x150:0x400])
except FileNotFoundError:
    lines.append("WARN: ROM original não encontrada em rom/original/; checagem de bytes da ROM pulada (hashes ASCII ainda verificados)")
check("SHA-256 da ROM como texto ASCII", ROM_SHA256.encode())
check("SHA-256 da ROM como texto ASCII (maiúsculo)", ROM_SHA256.upper().encode())
check("MD5 da ROM como texto ASCII", ROM_MD5.encode())
open(out_path, "w").write("\n".join(lines) + "\n")
sys.exit(1 if failed else 0)
PYEOF
}

# ---------------------------------------------------------------------------
# Execução do NRO
# ---------------------------------------------------------------------------
run_nro() {
    local nro="$1"
    ensure_runtime || return 1
    local stamp; stamp="$(date +%Y-%m-%d_%H%M%S)"
    local evdir="$EVIDENCE_BASE/ryujinx-$stamp"
    mkdir -p "$evdir"
    log "Modo: $DOCKED_MODE (docked=1920x1080, handheld=1280x720; sem troca em runtime no Ryujinx)"

    log "== Teste Ryujinx: $nro =="
    log "NRO SHA-256: $(sha256sum "$nro" | cut -d' ' -f1)"
    log "NRO tamanho: $(stat -c%s "$nro") bytes"
    sha256sum "$nro" > "$evdir/nro.sha256"

    # (i) contaminação
    log "-- (i) checagem de contaminação por bytes da ROM --"
    if check_contamination "$nro" "$evdir/contamination.txt"; then
        cat "$evdir/contamination.txt"
    else
        cat "$evdir/contamination.txt"
        log "VEREDICTO: CONTAMINADO — NRO contém bytes da ROM original. Abortando antes de executar."
        printf '{"nro": "%s", "verdict": "CONTAMINATED", "evidence": "%s"}\n' "$nro" "$evdir" > "$evdir/verdict.json"
        return 1
    fi

    # Workdir do emulador: o usuário `ryujinx` não atravessa ~/workspace
    # (permissões do overlay nesta VM), então o NRO é copiado para staging
    # sob $EMU_HOME e o Ryujinx roda com CWD lá dentro.
    local workdir
    if [ "$(id -u)" -eq 0 ]; then
        workdir="$EMU_HOME/runs/ryujinx-$stamp"
        mkdir -p "$workdir/data"
        # O runs/ nasce 770 root:root (umask 0007): sem o chmod 755 o
        # usuário `ryujinx` não atravessa o diretório, o --root-data-dir
        # falha com "Custom Data Directory does not exist" e o NRO
        # staged fica ilegível (bug encontrado em 2026-12-06).
        chmod 755 "$EMU_HOME" "$EMU_HOME/runs"
        cp "$nro" "$workdir/tetrisdx.nro"
        chown -R "$EMU_USER:$EMU_USER" "$workdir"
    else
        workdir="$evdir/run"
        mkdir -p "$workdir/data"
        cp "$nro" "$workdir/tetrisdx.nro"
    fi
    local staged_nro="$workdir/tetrisdx.nro"
    # Re-verifica a cópia (a cópia é o que o emulador de fato lê).
    check_contamination "$staged_nro" "$evdir/contamination-staged.txt" \
        || log "WARN: cópia staged divergiu na checagem (ver contamination-staged.txt)"

    setup_xdg_runtime
    export SDL_AUDIODRIVER=dummy
    export LANG=C.UTF-8

    # (ii) roda o Ryujinx sob Xvfb com timeout + captura de log
    local display=":99"
    local runlog="$workdir/ryujinx.log"
    log "-- (ii) executando Ryujinx ($([ "$GUI_MODE" -eq 1 ] && echo GUI || echo headless --no-gui), timeout ${TIMEOUT_SEC}s) --"
    Xvfb "$display" -screen 0 1280x720x24 > "$workdir/xvfb.log" 2>&1 &
    local xvfb_pid=$!
    sleep 3
    local ryu_args=()
    [ "$GUI_MODE" -eq 0 ] && ryu_args+=(--no-gui)
    [ "$DOCKED_MODE" = "handheld" ] && ryu_args+=(--disable-docked-mode)
    ryu_args+=(--root-data-dir "$workdir/data" --disable-shader-cache "$staged_nro")
    (
        cd "$workdir" || exit 1
        DISPLAY="$display" timeout "$TIMEOUT_SEC" \
            "${EMU_RUN[@]}" "$RYU_SH" "${ryu_args[@]}" > "$runlog" 2>&1
        echo "RYUJINX_EXIT=$?" >> "$runlog"
    )
    # Screenshot do X (janela do jogo / GUI) ainda com o Xvfb no ar.
    DISPLAY="$display" import -window root "$workdir/screenshot-1.png" 2>/dev/null \
        || log "WARN: screenshot falhou (import)"
    sleep 2
    DISPLAY="$display" import -window root "$workdir/screenshot-2.png" 2>/dev/null || true
    kill "$xvfb_pid" 2>/dev/null; wait "$xvfb_pid" 2>/dev/null

    cp "$runlog" "$evdir/ryujinx.log"
    cp "$workdir"/screenshot-*.png "$evdir/" 2>/dev/null
    cp "$workdir/xvfb.log" "$evdir/" 2>/dev/null
    # Saves/estado que o JOGO escreveu durante a sessão.
    # O Ryujinx cria sozinho Config.json, gamecontrollerdb.txt,
    # system/Profiles.json e bis/system/save/* na primeira execução —
    # esses NÃO são save do jogo e vão para ryujinx-files.txt.
    # Save do jogo (homebrew, via sdmc) cai em sdcard/; save de
    # sistema, se houver, em bis/user/.
    ( cd "$workdir/data" 2>/dev/null && find . -type f -newer "$staged_nro" 2>/dev/null | sort ) > "$evdir/all-new-files.txt" || true
    grep -E '^\./(sdcard|bis/user)/' "$evdir/all-new-files.txt" > "$evdir/save-files.txt" || true
    grep -vE '^\./(sdcard|bis/user)/' "$evdir/all-new-files.txt" > "$evdir/ryujinx-files.txt" || true

    # (iv) veredicto a partir do log
    log "-- (iv) veredicto --"
    local verdict="UNKNOWN" boot="?" title="?" gameplay="?" save="?"
    if grep -qE "Couldn't load|not supported by Ryujinx" "$runlog"; then
        verdict="LOAD_FAIL"; boot="NO"
        log "LOAD_FAIL: Ryujinx recusou o arquivo (ver ryujinx.log: 'Couldn't load' / 'not supported by Ryujinx')"
    elif grep -qiE "InvalidResultException|Aborted|Unhandled exception" "$runlog"; then
        verdict="CRASHED"; boot="?"
        log "CRASHED: exceção/abort no log do Ryujinx"
    elif grep -q "RYUJINX_EXIT=124" "$runlog"; then
        # Processo vivo até o timeout NÃO prova boot: em 2026-12-06 um
        # NRO falso ficou vivo 30 s sem nenhuma linha de load no log
        # (init lenta/travada sob carga). Só é RUNNING com evidência de
        # atividade do jogo (GPU/áudio/threads HLE sem exceção).
        if grep -qiE "HLE\.(Gpu|Audio)|Renderer|Application Start" "$runlog"; then
            verdict="RUNNING_AT_TIMEOUT"; boot="YES (processo vivo até o timeout de ${TIMEOUT_SEC}s, com atividade HLE no log)"
            log "RUNNING_AT_TIMEOUT: emulador seguiu rodando até o timeout — boot aparente OK"
        else
            verdict="INCONCLUSIVE_ALIVE"; boot="UNKNOWN"
            log "INCONCLUSIVE_ALIVE: processo vivo até o timeout, mas sem evidência no log de que o jogo carregou (pode ser init lenta/travada) — NÃO contar como boot OK"
        fi
    else
        verdict="EXITED_EARLY"; boot="?"
        log "EXITED_EARLY: processo saiu antes do timeout (código em ryujinx.log)"
    fi
    # Título/gameplay: só determináveis por inspeção visual dos screenshots
    # (o log do Ryujinx não anuncia a tela de título do jogo).
    title="MANUAL (ver screenshots em $evdir)"
    gameplay="MANUAL (ver screenshots em $evdir)"
    if [ -s "$evdir/save-files.txt" ]; then
        save="ARQUIVOS ESCRITOS (ver save-files.txt)"
    else
        save="NENHUM arquivo novo no data-dir durante a sessão"
    fi
    log "boot: $boot"
    log "título: $title"
    log "gameplay: $gameplay"
    log "save: $save"
    log "Evidência: $evdir"
    printf '{"nro": "%s", "nro_sha256": "%s", "verdict": "%s", "boot": "%s", "title": "MANUAL", "gameplay": "MANUAL", "save": "%s", "mode": "%s", "evidence": "%s"}\n' \
        "$nro" "$(cut -d' ' -f1 "$evdir/nro.sha256")" "$verdict" "$boot" "$save" "$DOCKED_MODE" "$evdir" > "$evdir/verdict.json"
    [ "$verdict" = "LOAD_FAIL" ] || [ "$verdict" = "CRASHED" ] || [ "$verdict" = "INCONCLUSIVE_ALIVE" ] && return 1
    return 0
}

if [ "$CHECK_MODE" -eq 1 ]; then
    do_check; exit $?
fi
if [ -z "$NRO" ]; then
    fail "nenhum NRO informado. Uso: $0 [--check] [--gui] [--timeout SEG] <arquivo.nro>"
    usage
fi
if [ ! -f "$NRO" ]; then fail "NRO não encontrado: $NRO"; exit 1; fi
run_nro "$(readlink -f "$NRO")"
exit $?
