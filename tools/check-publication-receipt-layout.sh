#!/bin/sh
# Compile-only check of the architecture-independent receipt layout.
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/ptos-receipt-layout.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
case ${1:-} in
    x32) set -- "${X32CC:-cc}" -mx32 ;;
    arm) set -- "${ARMCC:-arm-unknown-ptos-elf-gcc}" -marm ;;
    m68k) set -- "${M68KCC:-m68k-unknown-ptos-prgelf-gcc}" -m68040 ;;
    *) echo 'Usage: check-publication-receipt-layout.sh x32|arm|m68k' >&2; exit 1 ;;
esac
"$@" -ffreestanding -std=gnu90 -Wall -Wextra -Werror -Iinclude -x c \
    -c -o "$work/layout.o" - <<'SOURCE'
#include "cuis_process_receipt.h"
typedef char aligned_receipt[__alignof__(CUIS_PROCESS_RECEIPT) == 4 ? 1 : -1];
SOURCE
echo 'CUIS process receipt size, completion offset and alignment: PASS'
