#!/usr/bin/env bash
#
# MUXACPI - teste seguro do módulo Linux (insmod/rmmod)
#
# Uso:
#   ./test_module.sh build                 # apenas compila (não precisa root)
#   sudo ./test_module.sh status           # read-only: insmod (apply=0), mostra estado, rmmod
#   sudo ./test_module.sh apply [MODO]     # grava o modo no firmware (sem reboot automático)
#
# Opções de build (variáveis de ambiente):
#   KVER=7.4.0-6-cachyos ./test_module.sh build
#   KDIR=/usr/src/linux-cachyos ./test_module.sh build
#
# Segurança:
#   - O padrão é SOMENTE LEITURA (apply=0). Nada é escrito no firmware.
#   - Mesmo com "apply", auto_reboot=0: o script nunca reinicia a máquina.
#   - Nunca carrega os .ko antigos/inseguros (hardcoded ioremap 0x80000000).
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
MOD="$ROOT/src/mux_ko.ko"
MODNAME="mux_ko"
KVER_ENV="${KVER:-}"
KDIR_ENV="${KDIR:-}"
KVER="${KVER_ENV:-$(uname -r)}"
KDIR="${KDIR_ENV:-/lib/modules/$KVER/build}"

# If the running kernel's headers are not installed but the matching headers
# package is still in the pacman cache, extract it to a temporary directory and
# build against it (no system changes needed).
resolve_kdir() {
  if [ -n "$KDIR_ENV" ] || [ -d "$KDIR" ]; then
    return 0
  fi

  local cache="${TMPDIR:-/tmp}/muxacpi-headers-$KVER"
  local bdir="$cache/usr/lib/modules/$KVER/build"
  if [ ! -d "$bdir" ]; then
    local pkg="" pat
    # Kernel release is e.g. 7.4.0-2-cachyos, while the package file may be
    # named linux-cachyos-headers-7.4.0-2-x86_64_v3.pkg.tar.zst.
    for pat in "$KVER" "${KVER%-cachyos}" "${KVER%-arch*}"; do
      [ -n "$pat" ] || continue
      pkg="$(ls -1 /var/cache/pacman/pkg/*headers*"$pat"*.pkg.tar.zst 2>/dev/null | head -n 1 || true)"
      [ -n "$pkg" ] && break
    done
    if [ -n "$pkg" ]; then
      echo ">> Headers de $KVER não instalados; extraindo $pkg para $cache"
      mkdir -p "$cache"
      tar --zstd -xf "$pkg" -C "$cache"
    fi
  fi
  if [ -d "$bdir" ]; then
    KDIR="$bdir"
  fi
}

build() {
  resolve_kdir
  if [ ! -d "$KDIR" ]; then
    echo "ERRO: headers do kernel não encontrados em '$KDIR' e nenhum pacote em cache para $KVER." >&2
    echo "Instale os headers de $KVER ou passe KVER=<versão> / KDIR=<caminho>." >&2
    exit 1
  fi
  echo ">> Compilando $MODNAME para KVER=$KVER (KDIR=$KDIR)"
  # Clean previous objects so switching KDIR/version never reuses stale ones.
  make -C "$KDIR" M="$ROOT/src" clean >/dev/null 2>&1 || true
  make -C "$ROOT" linux KVER="$KVER" KDIR="$KDIR"
  if [ ! -f "$MOD" ]; then
    echo "ERRO: $MOD não foi gerado." >&2
    exit 1
  fi
  modinfo -F vermagic "$MOD" 2>/dev/null | sed 's/^/   vermagic: /' || true
}

need_root() {
  if [ "$(id -u)" -ne 0 ]; then
    echo "ERRO: esta operação usa insmod/rmmod e precisa de root." >&2
    echo "      Rode: sudo $0 $*" >&2
    exit 1
  fi
}

show_state() {
  if [ -r /proc/mux_state ]; then
    echo "--- /proc/mux_state ---"
    cat /proc/mux_state
  else
    echo "(aviso: /proc/mux_state não existe)"
  fi
  echo "--- dmesg (muxacpi) ---"
  dmesg 2>/dev/null | grep 'muxacpi:' | tail -n 20 || echo "(sem mensagens no dmesg)"
}

unload_if_loaded() {
  if lsmod | awk '{print $1}' | grep -qx "$MODNAME"; then
    echo ">> Removendo módulo $MODNAME já carregado"
    rmmod "$MODNAME"
  fi
}

module_needs_build() {
  [ ! -f "$MOD" ] ||
    [ "$ROOT/src/mux_ko.c" -nt "$MOD" ] ||
    [ "$ROOT/include/mux_protocol.h" -nt "$MOD" ] ||
    [ "$ROOT/src/Makefile" -nt "$MOD" ]
}

load_and_show() {
  local apply_flag="$1" mode="$2"
  need_root "$@"

  local running vermagic
  running="$(uname -r)"

  # Runtime tests must match the running kernel.  If the cached .ko was built
  # for another version (e.g. after a kernel update/reboot), rebuild for the
  # running kernel using installed or cached pacman headers.
  if [ -z "$KVER_ENV" ]; then
    KVER="$running"
  fi
  if [ -z "$KDIR_ENV" ]; then
    KDIR="/lib/modules/$KVER/build"
  fi
  resolve_kdir

  vermagic="$(modinfo -F vermagic "$MOD" 2>/dev/null | awk '{print $1}' || true)"
  if module_needs_build || [ "$vermagic" != "$running" ]; then
    if [ "$vermagic" != "$running" ] && [ "$vermagic" != "" ]; then
      echo ">> Módulo atual é para '$vermagic'; recompilando para o kernel em execução '$running'"
    fi
    build
    vermagic="$(modinfo -F vermagic "$MOD" 2>/dev/null | awk '{print $1}')"
  fi

  if [ "$vermagic" != "$running" ]; then
    echo "ERRO: módulo compilado para '$vermagic' mas kernel em execução é '$running'." >&2
    echo "      Instale os headers de $running (ou passe KDIR=... apontando para eles)." >&2
    exit 1
  fi

  unload_if_loaded

  echo ">> insmod $MOD src/mux_ko.ko mode=$mode apply=$apply_flag auto_reboot=0"
  insmod "$MOD" "mode=$mode" "apply=$apply_flag" "auto_reboot=0"

  show_state

  echo ">> rmmod $MODNAME"
  rmmod "$MODNAME"

  if [ "$apply_flag" = "1" ]; then
    echo
    echo "Se 'changed: yes' apareceu acima, a variável de firmware foi gravada."
    echo "Reinicie manualmente para o BIOS aplicar o novo modo (POST)."
  fi
}

usage() {
  cat <<'EOF'
Uso:
  ./test_module.sh build                 compila o módulo (sem root)
  sudo ./test_module.sh status           teste read-only (apply=0)
  sudo ./test_module.sh apply [MODO]     grava MODO no firmware, sem auto-reboot
                                         MODO: MsHybrid (padrão), dGPU ou iGPU

Variáveis: KVER=<versão> KDIR=<build-dir> para escolher os headers do kernel.
EOF
}

cmd="${1:-status}"
case "$cmd" in
  build)
    build
    ;;
  status)
    load_and_show 0 "${MODE:-MsHybrid}"
    ;;
  apply)
    mode="${2:-${MODE:-MsHybrid}}"
    load_and_show 1 "$mode"
    ;;
  -h|--help|help)
    usage
    ;;
  *)
    echo "ERRO: comando desconhecido '$cmd'" >&2
    usage
    exit 1
    ;;
esac
