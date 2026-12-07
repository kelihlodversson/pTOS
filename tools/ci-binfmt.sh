#!/bin/bash
# Build a kernel and ordinary native interpreter fixtures, then boot-test #944.
# Like ci-regression.sh, this changes the ignored kernel/pt/libc configuration.
set -euo pipefail
cd "$(dirname "$0")/.."
arch=${1:?usage: tools/ci-binfmt.sh arm|x32|m68k|m68k-fastcall}
vector_args=-DNATIVE_VECTOR_FIXTURE
case $arch in
    arm)
        config=virt-arm-aspace; prefix=arm-unknown-ptos-elf-; libc_config=ptos_arm_defconfig
        flags='-march=armv6 -marm -mfpu=vfp -mfloat-abi=hard -mword-relocations'
        libs=-lgcc ;;
    x32)
        config=pc-x86_64; prefix=x86_64-unknown-ptos-elfx32-; libc_config=ptos_x86_64_defconfig
        flags='-mx32 -march=x86-64 -fcf-protection=none'
        libs= ;;
    m68k|m68k-fastcall)
        arch=m68k
        config=virt-m68k-aspace; prefix=m68k-unknown-ptos-prgelf-; libc_config=mintelf_defconfig
        flags=-m68000; libs=-lgcc ;;
    *) echo "unknown architecture: $arch" >&2; exit 2 ;;
esac
make "${config}_defconfig"
CONFIG_= python3 - "$1" <<'PY'
import sys
import kconfiglib
c = kconfiglib.Kconfig()
c.load_config()
for key, value in (("CONF_WITH_BINFMT", 2), ("CONF_WITH_MMAP", 2),
                   ("CONF_WITH_X86_64_MEMTEST", 0), ("CONF_WITH_ELF_SHARED", 0)):
    c.syms[key].set_value(value)
if sys.argv[1] in ("m68k", "m68k-fastcall"):
    c.syms["CONF_WITH_PRIVATE_CLONE_TEST"].set_value(2)
    c.syms["CONF_WITH_CUIS_WAIT_TEST"].set_value(2)
    assert c.syms["CONF_WITH_CUIS_WAIT_TEST"].tri_value == 2
if sys.argv[1] == "m68k-fastcall":
    c.syms["CONF_WITH_MFASTCALL"].set_value(2)
    assert c.syms["CONF_WITH_MFASTCALL"].tri_value == 2
c.write_config()
PY
make CROSS_COMPILE="$prefix" -j4
process_directory=
if grep -qx '#define CONF_WITH_FPOLL_TIME64 1' obj/autoconf.h; then
    process_directory=-DPROCESS_DIRECTORY_TEST
fi
build=$PWD/obj/binfmt/$arch
libc=$build/pt-libc
mkdir -p "$build"
rm -rf "$libc"
make -C lib/pt-libc BUILDDIR="$libc" CROSSPREFIX="$prefix" "$libc_config"
common='-fno-pie -fno-stack-protector -fno-unwind-tables -fno-asynchronous-unwind-tables'
make -C lib/pt-libc BUILDDIR="$libc" CROSSPREFIX="$prefix" ONLY_68K=y dirs
make -C lib/pt-libc BUILDDIR="$libc" CROSSPREFIX="$prefix" ONLY_68K=y \
    ARCH_CFLAGS="$flags $common" -j4 "$libc/./libc.a" "$libc/./objs/elfcrt0.o"
includes=$(${prefix}gcc -print-file-name=include)
for fixture in driver interpreter; do
    link='-Wl,--emit-relocs,--build-id=none'
    if [ "$arch" != m68k ]; then
        address=0x00400000
        if [ "$fixture" = interpreter ]; then address=0x41000000; fi
        link="$link -Wl,-Ttext-segment=$address,-z,max-page-size=0x1000,-z,noseparate-code,-z,noexecstack"
    fi
    extra=()
    if [[ $arch == m68k && $fixture == driver ]]; then
        extra=(-Iobj tests/psetunimpl/probe.c tests/psetunimpl/handler.S)
    fi
    ${prefix}gcc $flags $common $vector_args $process_directory -std=gnu90 -Os -Wall -Wextra -Werror \
        -Wdeclaration-after-statement -ffreestanding -fno-builtin -nostdinc \
        -isystem lib/pt-libc/include -isystem "$includes" \
        -nostdlib -static -no-pie $link "$libc/objs/elfcrt0.o" \
        "tests/binfmt/fixtures/$fixture.c" "${extra[@]}" "$libc/libc.a" $libs -o "$build/$fixture.tos"
done
python3 tools/run-binfmt-tests.py "$arch" "$build"
