#!/usr/bin/env bash
# setup-switch-toolchain.sh — instala o toolchain Switch (devkitPro) num Linux limpo.
#
# Caminho OFICIAL devkitPro (https://devkitpro.org/wiki/Getting_Started):
#   wget -U "dkp-apt" https://apt.devkitpro.org/install-devkitpro-pacman
#   sudo ./install-devkitpro-pacman
#   sudo dkp-pacman -S switch-dev switch-sdl2 switch-mesa
#
#   - switch-dev  : grupo devkitPro com devkitA64 + libnx + switch-tools
#                   (documentado no "Getting Started" oficial).
#   - switch-sdl2 : portlib SDL2 para Switch (usada pelo runtime).
#   - switch-mesa : portlib Mesa (dependência de vídeo do switch-sdl2).
#
# Uso:
#   tools/setup-switch-toolchain.sh [--check] [--dry-run] [--yes]
#
#   (sem flags)  Instala (ou confirma) o toolchain. Idempotente: se já
#                estiver instalado e verificado, não reinstala nada.
#   --check      Apenas verifica o que já está instalado e sai 0/1.
#                Não baixa nem instala nada. Útil em CI local.
#   --dry-run    Imprime os comandos que seriam executados, sem executar.
#   --yes        Não perguntar antes de instalar (padrão: pergunta).
#
# O script NÃO compila toolchain do zero (nada de buildscripts/GCC
# cruzado): só usa os binários oficiais devkitPro.
#
# Falha conhecida (2026-12-06, nesta VM): apt.devkitpro.org /
# pkg.devkitpro.org / devkitpro.org retornam HTTP 403 (Cloudflare) a
# partir de certas redes. Nesse caso o script aborta com mensagem clara
# e aponta o caminho alternativo: o workflow de CI
# (.github/workflows/switch.yml), que builda no container oficial
# devkitpro/devkita64. Tentar de novo depois, ou a partir de outra
# rede/máquina.
#
# Depois de instalar, o script imprime os exports para o shell atual;
# o instalador também cria /etc/profile.d/devkit-env.sh (relougue ou
# faça `source /etc/profile.d/devkit-env.sh`).
set -euo pipefail

INSTALLER_URL="https://apt.devkitpro.org/install-devkitpro-pacman"
INSTALLER_UA="dkp-apt"
DEVKITPRO_DEFAULT="/opt/devkitpro"
# Pacotes devkitPro (ver cabeçalho). --needed torna o -S idempotente.
PACKAGES=(switch-dev switch-sdl2 switch-mesa)

CHECK_ONLY=0
DRY_RUN=0
ASSUME_YES=0

log()  { printf '%s\n' "$*"; }
warn() { printf 'WARN: %s\n' "$*" >&2; }
die()  { printf 'ERRO: %s\n' "$*" >&2; exit "${2:-1}"; }

usage() {
    sed -n '2,30p' "${BASH_SOURCE[0]}" | sed 's/^# \?//'
    exit 2
}

while [ $# -gt 0 ]; do
    case "$1" in
        --check)   CHECK_ONLY=1; shift ;;
        --dry-run) DRY_RUN=1; shift ;;
        --yes)     ASSUME_YES=1; shift ;;
        -h|--help) usage ;;
        *) die "opção desconhecida: $1 (use --help)" 2 ;;
    esac
done

# --- helpers ------------------------------------------------------------

# Roda um comando, ou só o imprime em --dry-run.
run() {
    if [ "$DRY_RUN" -eq 1 ]; then
        printf '+ %s\n' "$*"
    else
        "$@"
    fi
}

# sudo quando não somos root; nada quando já somos root.
maybe_sudo() {
    if [ "$(id -u)" -eq 0 ]; then
        "$@"
    elif command -v sudo >/dev/null 2>&1; then
        sudo "$@"
    else
        die "preciso de root (rode como root ou instale sudo)"
    fi
}

# --- verificação (usada por --check e no final da instalação) -----------

# Retorna 0 se o toolchain está completo; imprime um relatório e retorna
# 1 caso contrário. Nunca instala nada.
verify_toolchain() {
    local ok=1
    local devkitpro="${DEVKITPRO:-$DEVKITPRO_DEFAULT}"
    log "== Verificando toolchain Switch (DEVKITPRO=$devkitpro) =="

    if [ -x "$devkitpro/devkitA64/bin/aarch64-none-elf-gcc" ]; then
        log "PASS: aarch64-none-elf-gcc: $("$devkitpro/devkitA64/bin/aarch64-none-elf-gcc" --version | head -1)"
    elif command -v aarch64-none-elf-gcc >/dev/null 2>&1; then
        log "PASS: aarch64-none-elf-gcc no PATH: $(aarch64-none-elf-gcc --version | head -1)"
    else
        log "FAIL: aarch64-none-elf-gcc ausente"
        ok=0
    fi

    if [ -f "$devkitpro/cmake/Switch.cmake" ]; then
        log "PASS: toolchain file $devkitpro/cmake/Switch.cmake"
    else
        log "FAIL: $devkitpro/cmake/Switch.cmake ausente"
        ok=0
    fi

    for tool in elf2nro nacptool; do
        if [ -x "$devkitpro/tools/bin/$tool" ]; then
            log "PASS: $devkitpro/tools/bin/$tool"
        else
            log "FAIL: $tool ausente em $devkitpro/tools/bin/"
            ok=0
        fi
    done

    if command -v dkp-pacman >/dev/null 2>&1; then
        log "PASS: dkp-pacman: $(command -v dkp-pacman)"
        for pkg in devkitA64 libnx switch-sdl2 switch-mesa; do
            if dkp-pacman -Q "$pkg" 2>/dev/null | grep -q .; then
                log "PASS: pacote $pkg: $(dkp-pacman -Q "$pkg" 2>/dev/null)"
            else
                log "FAIL: pacote $pkg não instalado (dkp-pacman -Q $pkg)"
                ok=0
            fi
        done
    else
        log "FAIL: dkp-pacman ausente (pacman devkitPro não instalado)"
        ok=0
    fi

    if [ "$ok" -eq 1 ]; then
        log "== CHECK OK: toolchain Switch completo =="
        return 0
    fi
    log "== CHECK FALHOU: toolchain incompleto/ausente =="
    return 1
}

# --- --check: só verifica ------------------------------------------------

if [ "$CHECK_ONLY" -eq 1 ]; then
    # Carrega o env do instalador se existir, para o --check enxergar
    # um toolchain instalado numa sessão anterior.
    [ -f /etc/profile.d/devkit-env.sh ] && . /etc/profile.d/devkit-env.sh || true
    verify_toolchain
    exit $?
fi

# --- pré-checagens --------------------------------------------------------

if [ "$(uname -m)" != "x86_64" ]; then
    die "arquitetura $(uname -m) não suportada por este script (só Linux x86_64; no macOS use o .pkg de https://github.com/devkitPro/pacman/releases/latest)"
fi
if [ "$(uname -s)" != "Linux" ]; then
    die "só Linux é suportado por este script (no macOS use o .pkg de https://github.com/devkitPro/pacman/releases/latest)"
fi
if [ -f /etc/os-release ]; then
    # shellcheck disable=SC1091
    . /etc/os-release
    case "${ID:-}" in
        debian|ubuntu|linuxmint|pop|elementary) ;;
        *) warn "distro '$ID' não testada com o instalador devkitPro (esperado: Debian/Ubuntu). Continuando mesmo assim." ;;
    esac
fi
for dep in curl wget; do
    command -v "$dep" >/dev/null 2>&1 || die "dependência ausente: $dep (apt install $dep)"
done

# Idempotência: se já está tudo instalado, não faz nada.
if [ -f /etc/profile.d/devkit-env.sh ]; then
    # shellcheck disable=SC1091
    . /etc/profile.d/devkit-env.sh
fi
if verify_toolchain >/dev/null 2>&1; then
    log "Toolchain Switch já instalado e verificado — nada a fazer."
    log "Env: DEVKITPRO=${DEVKITPRO:-$DEVKITPRO_DEFAULT} DEVKITA64=${DEVKITA64:-${DEVKITPRO:-$DEVKITPRO_DEFAULT}/devkitA64}"
    exit 0
fi

if [ "$DRY_RUN" -eq 0 ] && [ "$ASSUME_YES" -eq 0 ]; then
    printf 'Instalar o toolchain Switch (devkitPro) nesta máquina? [s/N] '
    read -r ans
    case "$ans" in
        s|S|sim|SIM|y|Y|yes|YES) ;;
        *) log "Cancelado pelo usuário."; exit 0 ;;
    esac
fi

# --- 1. Alcançabilidade da rede devkitPro --------------------------------
# O instalador e os pacotes vêm de apt.devkitpro.org / pkg.devkitpro.org.
# A partir de certas redes esses hosts devolvem HTTP 403 (Cloudflare
# "Sorry, you have been blocked") mesmo com o user-agent documentado.
# Detectamos isso ANTES de baixar qualquer coisa e abortamos com a
# alternativa (CI), em vez de falhar no meio da instalação.
log "== 1. Testando acesso a $INSTALLER_URL =="
if [ "$DRY_RUN" -eq 1 ]; then
    run curl -fsSI -A "$INSTALLER_UA" "$INSTALLER_URL"
else
    http_code="$(curl -s -o /dev/null -w '%{http_code}' -A "$INSTALLER_UA" -I "$INSTALLER_URL" || echo "000")"
    case "$http_code" in
        200)
            log "PASS: $INSTALLER_URL responde HTTP 200"
            ;;
        403)
            die "rede bloqueada: $INSTALLER_URL retorna HTTP 403 (Cloudflare) a partir desta máquina/rede.

O instalador devkitPro não pode ser baixado aqui. NÃO tente compilar o
toolchain do zero (buildscripts/GCC cruzado) — o caminho suportado é:

  1. Use o workflow de CI (.github/workflows/switch.yml): ele builda o
     NRO no container oficial devkitpro/devkita64, sem toolchain local.
  2. Ou rode este script de novo a partir de outra rede/máquina onde
     apt.devkitpro.org responda HTTP 200." 2
            ;;
        000)
            die "sem acesso à rede (curl falhou) em $INSTALLER_URL. Verifique a conexão e tente de novo." 2
            ;;
        *)
            die "resposta inesperada HTTP $http_code de $INSTALLER_URL. Aborto sem instalar nada." 2
            ;;
    esac
fi

# --- 2. Baixar e rodar o instalador oficial ------------------------------
log "== 2. Instalando o pacman devkitPro (instalador oficial) =="
TMPDIR_INSTALL="$(mktemp -d)"
trap 'rm -rf "$TMPDIR_INSTALL"' EXIT
if [ "$DRY_RUN" -eq 1 ]; then
    run wget -U "$INSTALLER_UA" "$INSTALLER_URL" -O "$TMPDIR_INSTALL/install-devkitpro-pacman"
    run sudo "$TMPDIR_INSTALL/install-devkitpro-pacman"
else
    ( cd "$TMPDIR_INSTALL" && wget -U "$INSTALLER_UA" "$INSTALLER_URL" -O install-devkitpro-pacman ) \
        || ( cd "$TMPDIR_INSTALL" && curl -fsSL -A "$INSTALLER_UA" "$INSTALLER_URL" -o install-devkitpro-pacman ) \
        || die "falha ao baixar o instalador de $INSTALLER_URL"
    chmod +x "$TMPDIR_INSTALL/install-devkitpro-pacman"
    maybe_sudo "$TMPDIR_INSTALL/install-devkitpro-pacman" \
        || die "o instalador devkitPro falhou (ver saída acima)"
fi

# --- 3. Instalar os pacotes Switch ---------------------------------------
log "== 3. Instalando pacotes: ${PACKAGES[*]} =="
if [ "$DRY_RUN" -eq 1 ]; then
    run sudo dkp-pacman -S --noconfirm --needed "${PACKAGES[@]}"
else
    command -v dkp-pacman >/dev/null 2>&1 \
        || die "dkp-pacman não apareceu no PATH após o instalador. Relogue (ou source /etc/profile.d/devkit-env.sh) e rode de novo."
    maybe_sudo dkp-pacman -S --noconfirm --needed "${PACKAGES[@]}" \
        || die "dkp-pacman -S falhou (ver saída acima)"
fi

# --- 4. Ambiente ----------------------------------------------------------
log "== 4. Configurando ambiente =="
if [ "$DRY_RUN" -eq 1 ]; then
    run source /etc/profile.d/devkit-env.sh
else
    if [ -f /etc/profile.d/devkit-env.sh ]; then
        # shellcheck disable=SC1091
        . /etc/profile.d/devkit-env.sh
        log "PASS: /etc/profile.d/devkit-env.sh carregado (criado pelo instalador)"
    else
        warn "/etc/profile.d/devkit-env.sh não existe; definindo vars só nesta sessão"
    fi
fi
export DEVKITPRO="${DEVKITPRO:-$DEVKITPRO_DEFAULT}"
export DEVKITA64="$DEVKITPRO/devkitA64"
export PATH="$DEVKITPRO/tools/bin:$DEVKITPRO/devkitA64/bin:$PATH"
log "DEVKITPRO=$DEVKITPRO"
log "DEVKITA64=$DEVKITA64"

# --- 5. Verificação final --------------------------------------------------
if [ "$DRY_RUN" -eq 1 ]; then
    log "(dry-run: verificação final pulada — nada foi instalado)"
    log "Próximo passo real: $0 --check"
    exit 0
fi
verify_toolchain || die "instalação terminou mas a verificação falhou (ver FAIL acima)"
log
log "Toolchain Switch instalado e verificado."
log "Para usar num shell novo, relogue ou rode:"
log "  source /etc/profile.d/devkit-env.sh"
log "Ou exporte manualmente:"
log "  export DEVKITPRO=$DEVKITPRO"
log "  export DEVKITA64=$DEVKITA64"
log "  export PATH=\$DEVKITPRO/tools/bin:\$DEVKITPRO/devkitA64/bin:\$PATH"
log "Build do NRO:"
log "  cmake -DCMAKE_TOOLCHAIN_FILE=\$DEVKITPRO/cmake/Switch.cmake -S build/switch -B build/switch/build -DCMAKE_BUILD_TYPE=Release"
log "  cmake --build build/switch/build -- -j2"
