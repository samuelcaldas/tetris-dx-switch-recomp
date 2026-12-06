#!/usr/bin/env bash
# setup-ryujinx.sh — (re)instala o ambiente de testes Ryujinx nesta VM.
#
# Por que este script existe: a VM do Muse é substituída de tempos em
# tempos. Tudo fora de /home/hatch é efêmero — o /home/ryujinx e o usuário
# `ryujinx` somem, e até pacotes apt podem sumir. O que persiste é
# ~/workspace. Por isso:
#   - o tarball oficial fica guardado em tools/ryujinx/ (persistente);
#   - este script recria, a partir dele, o usuário e a cópia de runtime
#     em /home/ryujinx/ryujinx/publish/ (efêmera, mas recriável).
#
# Uso (como root):
#   tools/setup-ryujinx.sh            # instala/verifica tudo
#   tools/setup-ryujinx.sh --check    # só verifica, não instala nada
#
# O que ele faz:
#   1. Garante o tarball tools/ryujinx/ryujinx-1.4.0-linux_x64.tar.gz
#      (baixa do endpoint oficial se faltar e confere o SHA-256).
#   2. Cria o usuário dedicado `ryujinx` (uid 1000) se não existir.
#      O Ryujinx RECUSA rodar como root (sai 0 silencioso).
#   3. Extrai o tarball para /home/ryujinx/ryujinx/publish/ e ajusta
#      dono/permissões (inclui /home/ryujinx/runs com 755 — sem isso o
#      usuário `ryujinx` não atravessa o diretório e o --root-data-dir
#      do harness falha com "Custom Data Directory does not exist").
#   4. Verifica: Ryujinx --no-gui --help como usuário `ryujinx`.
#
# NÃO use a cópia em tools/ryujinx/publish/ para rodar diretamente:
# o usuário `ryujinx` não consegue atravessar ~/workspace nesta VM
# (o overlay ignora o grupo nogroup ali) — Permission denied.
# Rode sempre a cópia de /home/ryujinx/ (é o que o harness faz).
set -u

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TARBALL_DIR="$PROJECT_DIR/tools/ryujinx"
TARBALL="$TARBALL_DIR/ryujinx-1.4.0-linux_x64.tar.gz"
TARBALL_SHA256="a1fba9f2036af5bb8550b92b8aeaf3e5aba3ff5cdab9438bc64236a19307eeb9"
TARBALL_URL="https://update.ryujinx.app/download/query?os=linux&arch=x64&rc=stable"
EMU_USER="ryujinx"
EMU_UID=1000
EMU_HOME="/home/ryujinx"
RYU_BIN="$EMU_HOME/ryujinx/publish/Ryujinx"

CHECK_ONLY=0
[ "${1:-}" = "--check" ] && CHECK_ONLY=1

log() { printf '%s\n' "$*"; }
fail() { printf 'FAIL: %s\n' "$*" >&2; }

if [ "$(id -u)" -ne 0 ]; then fail "rode como root (o script cria usuário e escreve em /home/ryujinx)"; exit 1; fi

# 1. Tarball (persistente) -------------------------------------------------
if [ ! -f "$TARBALL" ]; then
    if [ "$CHECK_ONLY" -eq 1 ]; then fail "tarball ausente em $TARBALL"; exit 1; fi
    log "Baixando Ryujinx 1.4.0 do endpoint oficial ($TARBALL_URL)..."
    mkdir -p "$TARBALL_DIR"
    curl -sL -o "$TARBALL" "$TARBALL_URL" || { fail "download falhou"; exit 1; }
fi
actual_sha="$(sha256sum "$TARBALL" | cut -d' ' -f1)"
if [ "$actual_sha" != "$TARBALL_SHA256" ]; then
    fail "SHA-256 do tarball divergiu: esperado $TARBALL_SHA256, obtido $actual_sha"
    exit 1
fi
log "PASS: tarball $TARBALL (SHA-256 $TARBALL_SHA256)"

if [ "$CHECK_ONLY" -eq 1 ]; then
    [ -x "$RYU_BIN" ] && log "PASS: binário de runtime em $RYU_BIN" || { fail "binário de runtime ausente em $RYU_BIN (rode sem --check)"; exit 1; }
    id "$EMU_USER" >/dev/null 2>&1 && log "PASS: usuário $EMU_USER existe" || { fail "usuário $EMU_USER ausente"; exit 1; }
    log "== SETUP CHECK OK =="
    exit 0
fi

# 2. Usuário dedicado (Ryujinx recusa root) --------------------------------
if ! id "$EMU_USER" >/dev/null 2>&1; then
    useradd -m -u "$EMU_UID" -s /bin/bash "$EMU_USER"
    log "Criado usuário $EMU_USER (uid $EMU_UID)"
else
    log "Usuário $EMU_USER já existe (uid $(id -u "$EMU_USER"))"
fi
usermod -aG nogroup "$EMU_USER" 2>/dev/null || true

# 3. Cópia de runtime em /home/ryujinx --------------------------------------
mkdir -p "$EMU_HOME/runs" "$EMU_HOME/Ryujinx"
chmod 755 "$EMU_HOME" "$EMU_HOME/runs"
tmpdir="$(mktemp -d /tmp/ryujinx-install.XXXXXX)"
tar xzf "$TARBALL" -C "$tmpdir"
rm -rf "$EMU_HOME/ryujinx"
mkdir -p "$EMU_HOME/ryujinx"
mv "$tmpdir/publish" "$EMU_HOME/ryujinx/publish"
cp "$TARBALL" "$EMU_HOME/ryujinx/" 2>/dev/null || true
rmdir "$tmpdir" 2>/dev/null || rm -rf "$tmpdir"
chown -R "$EMU_USER:$EMU_USER" "$EMU_HOME"
chmod 755 "$EMU_HOME" "$EMU_HOME/runs" "$EMU_HOME/ryujinx"
log "PASS: runtime extraído em $EMU_HOME/ryujinx/publish/"

# 4. Verificação -------------------------------------------------------------
mkdir -p "/run/user/$EMU_UID" && chown "$EMU_USER:$EMU_USER" "/run/user/$EMU_UID" && chmod 700 "/run/user/$EMU_UID"
if runuser -u "$EMU_USER" -- env XDG_RUNTIME_DIR="/run/user/$EMU_UID" "$RYU_BIN" --no-gui --help 2>&1 | head -1 | grep -q "Ryujinx 1.4.0"; then
    log "PASS: Ryujinx --no-gui --help executou como $EMU_USER: Ryujinx 1.4.0+a2b8127"
else
    fail "Ryujinx não executou como $EMU_USER"
    exit 1
fi
log "== SETUP OK: ambiente Ryujinx pronto =="
log "Próximo passo: tools/ryujinx_test.sh --check"
