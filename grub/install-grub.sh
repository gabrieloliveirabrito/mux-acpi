#!/usr/bin/env bash
#
# Instala o módulo GRUB muxacpi.mod e configura a execução automática no boot.
#
# Uso:
#   ./grub/install-grub.sh --print              # mostra o que será feito (sem root)
#   sudo ./grub/install-grub.sh --install [--mode MsHybrid|dGPU|iGPU] [--apply] [--reboot]
#   sudo ./grub/install-grub.sh --uninstall
#
# O script:
#   1) compila grub/muxacpi.mod (se necessário)
#   2) copia para <prefixo-grub>/x86_64-efi/muxacpi.mod
#   3) acrescenta um bloco gerenciado em <prefixo-grub>/custom.cfg:
#        # >>> MUXACPI >>>
#        if insmod muxacpi; then
#          muxacpi --mode=<MODO> --apply --reboot
#        fi
#        # <<< MUXACPI <<<
#   Por padrão (sem --apply) o comando é read-only (só mostra o estado no boot).
#   --apply --reboot grava e reinicia UMA vez; no boot seguinte o estado já
#   coincide e o GRUB segue normalmente (sem loop).
#
# O custom.cfg é lido pelo grub.cfg padrão (bloco 41_custom). Se o seu grub.cfg
# não tiver esse source, adicione-o em /etc/grub.d/40_custom ou use a instrução
# manual do README.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
GRUB_PREFIX="${GRUB_PREFIX:-/boot/grub}"
MOD_DIR="$GRUB_PREFIX/x86_64-efi"
CUSTOM="$GRUB_PREFIX/custom.cfg"
MOD_NAME="muxacpi.mod"
BEGIN_MARK="# >>> MUXACPI >>>"
END_MARK="# <<< MUXACPI <<<"

MODE="MsHybrid"
ACTION=""
APPLY_FLAG=0
REBOOT_FLAG=0

while [ $# -gt 0 ]; do
  case "$1" in
    --install) ACTION="install" ;;
    --uninstall) ACTION="uninstall" ;;
    --print) ACTION="print" ;;
    --apply) APPLY_FLAG=1 ;;
    --reboot) REBOOT_FLAG=1 ;;
    --mode)
      shift
      [ $# -gt 0 ] || { echo "ERRO: --mode exige um valor" >&2; exit 1; }
      MODE="$1"
      ;;
    --mode=*) MODE="${1#--mode=}" ;;
    -h|--help)
      sed -n '1,30p' "$0" | sed 's/^# \{0,1\}//'
      exit 0
      ;;
    *)
      echo "ERRO: argumento desconhecido '$1'" >&2
      exit 1
      ;;
  esac
  shift
done

case "$MODE" in
  MsHybrid|MsDiscrete|dGPU|dgpu|iGPU|igpu|dynamic|hybrid|discrete|integrated|uma) ;;
  *) echo "ERRO: modo inválido '$MODE' (use MsHybrid, dGPU ou iGPU)" >&2; exit 1 ;;
esac

if [ -z "$ACTION" ]; then
  ACTION="print"
fi

block() {
  local cmd="muxacpi --mode=$MODE"
  if [ "$APPLY_FLAG" -eq 1 ]; then
    cmd="$cmd --apply"
    if [ "$REBOOT_FLAG" -eq 1 ]; then
      cmd="$cmd --reboot"
    fi
  fi
  printf '%s\n' "$BEGIN_MARK"
  printf '%s\n' "if insmod muxacpi; then"
  printf '  %s\n' "$cmd"
  printf '%s\n' "fi"
  printf '%s\n' "$END_MARK"
}

case "$ACTION" in
  print)
    echo "GRUB prefix: $GRUB_PREFIX"
    echo "Módulo:      $MOD_DIR/$MOD_NAME"
    echo "Custom cfg:  $CUSTOM"
    echo
    echo "Bloco que será inserido:"
    block
    echo
    echo "Para instalar de verdade: sudo $0 --install [--mode ...] [--apply] [--reboot]"
    ;;
  uninstall)
    if [ "$(id -u)" -ne 0 ]; then echo "ERRO: --uninstall requer root" >&2; exit 1; fi
    if [ -f "$CUSTOM" ]; then
      tmp="$(mktemp)"
      awk -v b="$BEGIN_MARK" -v e="$END_MARK" '
        $0==b {skip=1; next}
        $0==e {skip=0; next}
        !skip {print}
      ' "$CUSTOM" > "$tmp"
      if [ -s "$tmp" ]; then
        cat "$tmp" > "$CUSTOM"
      else
        rm -f "$CUSTOM"
      fi
      rm -f "$tmp"
      echo "Bloco MUXACPI removido de $CUSTOM"
    fi
    rm -f "$MOD_DIR/$MOD_NAME"
    echo "Módulo removido de $MOD_DIR"
    ;;
  install)
    if [ "$(id -u)" -ne 0 ]; then echo "ERRO: --install requer root" >&2; exit 1; fi
    if [ ! -f "$ROOT/grub/muxacpi.mod" ] || [ "$ROOT/grub/muxacpi_grub.c" -nt "$ROOT/grub/muxacpi.mod" ]; then
      "$ROOT/grub/build.sh"
    fi
    if [ ! -d "$MOD_DIR" ]; then
      echo "ERRO: diretório '$MOD_DIR' não encontrado. Ajuste GRUB_PREFIX." >&2
      exit 1
    fi
    install -m 0644 "$ROOT/grub/muxacpi.mod" "$MOD_DIR/$MOD_NAME"

    existing="$(mktemp)"
    if [ -f "$CUSTOM" ]; then
      cp -a "$CUSTOM" "$existing"
      cp -a "$CUSTOM" "$CUSTOM.bak.$(date +%Y%m%d%H%M%S)"
      awk -v b="$BEGIN_MARK" -v e="$END_MARK" '
        $0==b {skip=1; next}
        $0==e {skip=0; next}
        !skip {print}
      ' "$CUSTOM" > "$existing"
    else
      : > "$existing"
    fi
    block >> "$existing"
    # remove blank lines at the end? keep simple
    install -m 0644 "$existing" "$CUSTOM"
    rm -f "$existing"

    echo "Instalado: $MOD_DIR/$MOD_NAME"
    echo "Configurado em: $CUSTOM"
    block
    echo
    echo "Verifique se o grub.cfg carrega custom.cfg (bloco 41_custom). Reinicie para testar."
    ;;
esac
