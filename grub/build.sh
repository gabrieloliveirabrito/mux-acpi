#!/usr/bin/env bash
# Build the native GRUB x86_64-efi module grub/muxacpi.mod
#
# Usage:
#   ./grub/build.sh
#   GRUB_SRC=/path/to/grub-source ./grub/build.sh   # use official GRUB headers
#
# Without GRUB_SRC the self-contained minimal GRUB ABI header is used, so only
# gcc/binutils are required.  The result loads via `insmod muxacpi` in GRUB.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SRC="$ROOT/grub/muxacpi_grub.c"
OUT="$ROOT/grub/muxacpi.mod"
CC="${CC:-gcc}"
LD="${LD:-ld}"
OBJCOPY="${OBJCOPY:-objcopy}"
STRIP="${STRIP:-strip}"

TMP="$(mktemp -d "${TMPDIR:-/tmp}/muxacpi-grub.XXXXXX")"
trap 'rm -rf "$TMP"' EXIT

# Flags match GRUB's x86_64-efi module build (mcmodel=large, -fno-PIC).
CFLAGS=(
  -std=gnu99 -Os -m64 -mcmodel=large -fno-PIC -fno-pie -fno-PIE
  -ffreestanding -fno-builtin -fno-strict-aliasing -fno-common
  -fno-stack-protector -fno-asynchronous-unwind-tables -fno-unwind-tables
  -fno-ident -fno-omit-frame-pointer -mno-red-zone -mno-mmx -mno-sse -mno-sse2
  -mno-stack-arg-probe -msoft-float -Wall -Wextra
)

if [ -n "${GRUB_SRC:-}" ]; then
  if [ ! -f "$GRUB_SRC/include/grub/dl.h" ] || [ ! -f "$GRUB_SRC/config.h" ]; then
    echo "ERRO: GRUB_SRC='$GRUB_SRC' deve apontar para uma árvore do GRUB já configurada (com config.h)." >&2
    exit 1
  fi
  CFLAGS+=(
    -DMUXACPI_USE_GRUB_HEADERS=1
    -DGRUB_FILE=\"muxacpi_grub.c\"
    -I"$GRUB_SRC/include"
    -I"$GRUB_SRC"
    -I"$GRUB_SRC/include/x86_64"
    -I"$GRUB_SRC/include/x86_64-efi"
  )
else
  CFLAGS+=(-DMUXACPI_USE_GRUB_HEADERS=0)
fi

echo "Compilando módulo GRUB (x86_64-efi)..."
"$CC" "${CFLAGS[@]}" -c "$SRC" -o "$TMP/muxacpi.o"

"$LD" -r -nostdlib -m elf_x86_64 -N -o "$TMP/muxacpi.mod" "$TMP/muxacpi.o"

printf 'muxacpi\0' > "$TMP/modname"
"$OBJCOPY" --remove-section .eh_frame --remove-section .note.GNU-stack \
  --remove-section .comment --remove-section .note.gnu.property \
  --add-section .modname="$TMP/modname" "$TMP/muxacpi.mod"

if "$STRIP" --version 2>/dev/null | grep -q 'GNU'; then
  "$STRIP" --strip-unneeded -K grub_mod_init -K grub_mod_fini \
    -R .note.GNU-stack -R .note.gnu.property -R .note.gnu.gold-version \
    -R .gnu.build.attributes -R '.llvm*' -R .eh_frame -R .note -R .comment \
    "$TMP/muxacpi.mod" 2>/dev/null || true
fi

install -m 0644 "$TMP/muxacpi.mod" "$OUT"

echo "OK: $OUT"
echo "Símbolos indefinidos (resolvidos pelo kernel do GRUB em runtime):"
readelf -sW "$OUT" | awk '$7=="UND" && $8!="" {print "  " $8}' | sort -u
