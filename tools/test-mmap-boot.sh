#!/bin/sh
# Exercise anonymous mapping syscalls and failure cleanup through the x32 MMU.
set -eu

top=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
cd "$top"
work=$(mktemp -d "${TMPDIR:-/tmp}/ptos-mmap.XXXXXX")
capture=
trap '[ -z "$capture" ] || kill "$capture" 2>/dev/null || true; rm -rf "$work"' EXIT HUP INT TERM
log=${MMAP_BOOT_LOG:-$work/boot.log}
firmware=${OVMF_DIR:-/usr/share/OVMF}
boot_timeout=${MMAP_BOOT_TIMEOUT:-45}
if [ -n "${MMAP_BOOT_FORM_INPUT:-}" ]; then
    boot_timeout=${MMAP_BOOT_TIMEOUT:-90}
fi
case ${1:-} in
    '') expected=PASS ;;
    --disabled) expected=disabled ;;
    *) echo "Usage: $0 [--disabled]" >&2; exit 1 ;;
esac

mkdir -p "$work/EFI/BOOT"
cp pc-x86_64.efi "$work/EFI/BOOT/BOOTX64.EFI"
cp x32hello.elf "$work/X32HELLO.TOS"
cp obj/x32/x32probe.elf "$work/X32CB.TOS"
cp obj/x32/x32probe.elf "$work/X32VDI.TOS"
if grep -q '^CONF_WITH_CLI *= *y' obj/auto.conf; then
    cp cli/emucon.tos "$work/EMUCON.TOS"
fi
cp x32reloc.elf "$work/X32RELOC.TOS"
cp x32noreloc.elf "$work/X32NOREL.TOS"
cp x32big.elf "$work/X32BIG.TOS"
# Include the VDI import fixtures when built, so the same boot exercises
# their admission and teardown alongside the standard shared-library path.
if [ -f obj/x32/VDIIMP.TOS ]; then
    cp obj/x32/VDI*.TOS "$work/"
fi
head -c 2000 x32hello.elf > "$work/X32TRUNC.TOS"
if grep -q '^CONF_WITH_ELF_SHARED=y' .config; then
    mkdir -p "$work/GEMSYS/LIB/X32"
    cp obj/ldso/runtime/GEMSYS/LIB/X32/LIBC.SO obj/ldso/runtime/GEMSYS/LIB/X32/LIBCMPT.SO obj/ldso/test/libuse.so "$work/GEMSYS/LIB/X32/"
    cp obj/ldso/test/client.elf "$work/CLIENT.TOS"
    cp obj/ldso/test/clientpie.elf "$work/CLIENTP.TOS"
    cp obj/ldso/ld.so "$work/GEMSYS/LIB/X32/LD.SO"
    if grep -q '^CONF_WITH_LIBAES *= *y' obj/auto.conf; then
        cp obj/libaes/libaes.so "$work/GEMSYS/LIB/X32/LIBAES.SO"
        cp obj/libvdi/libvdi.so "$work/GEMSYS/LIB/X32/LIBVDI.SO"
        cp obj/libaes/CUIS.TOS "$work/CUIS.TOS"
        cp obj/libaes/CUISCHED.TOS "$work/CUISCHED.TOS"
        cp obj/libaes/ASYNC.TOS "$work/ASYNC.TOS"
        cp obj/libaes/GEM.TOS "$work/GEM.TOS"
        cp obj/libaes/GEMLIFE.PRG "$work/GEMLIFE.PRG"
        cp obj/libaes/GEMMSG.TOS "$work/GEMMSG.TOS"
        cp obj/libaes/GEMMSG.TOS "$work/GEMPEER.TOS"
        cp obj/libaes/GEMFOC.TOS "$work/GEMFOC.TOS"
        cp obj/libaes/GEMINP.TOS "$work/GEMINP.TOS"
        cp obj/libaes/GEMMCTL.TOS "$work/GEMMCTL.TOS"
        cp obj/libaes/GEMDRAW.TOS "$work/GEMDRAW.TOS"
        cp obj/libaes/GEMTEST.RSC "$work/GEMTEST.RSC"
        cp aes/gem.rsc "$work/GEMORIG.RSC"
        python3 tools/make-cuis-resource.py --colour-icons "$work/GEMCOLOR.RSC"
        python3 tools/make-cuis-resource.py --colour-icons-256 "$work/GEM256.RSC"
        mkdir -p "$work/APPS" "$work/RPATH" "$work/WORK" "$work/FROM_ARG"
        cp obj/libaes/GEM.TOS "$work/APPS/GEMSHELL.TOS"
        cp obj/libaes/GEM.TOS "$work/APPS/GEMCHILD.PRG"
        cp obj/libaes/GEM.TOS "$work/APPS/GEMCHILD.APP"
        cp obj/libaes/GEM.TOS "$work/APPS/GEMCHILD.TOS"
        cp obj/libaes/EXPLICIT.PRG "$work/APPS/EXPLICIT.PRG"
        cp obj/libaes/EXPLICIT.PRG "$work/APPS/EXPLICIT.TOS"
        cp obj/libaes/FIXED.PRG "$work/APPS/FIXED.PRG"
        cp obj/libaes/FIXED.PRG "$work/APPS/FIXED.TOS"
        cp obj/libaes/CHAIN.PRG "$work/APPS/CHAIN.PRG"
        cp obj/libaes/CHAIN.PRG "$work/APPS/DELETED.PRG"
        : > "$work/APPS/SHELL.DAT"
        : > "$work/APPS/NEXT.DAT"
        : > "$work/FROM_ARG/SEARCH.DAT"
        : > "$work/WORK/CURRENT.DAT"
        : > "$work/ROOT.DAT"
        : > "$work/RPATH/SEARCH.DAT"
        cp obj/libaes/GEMDRAW.TOS "$work/APPS/GEMPATH.TOS"
        python3 tools/make-cuis-resource.py --application-directory "$work/APPS/GEMTEST.RSC"
        cp "$work/APPS/GEMTEST.RSC" "$work/RPATH/GEMPATH.RSC"
        cp obj/libaes/GEMUPD.TOS "$work/GEMUPD.TOS"
        cp obj/libaes/GEMWIN.TOS "$work/GEMWIN.TOS"
        cp obj/libaes/GEMEVNT.TOS "$work/GEMEVNT.TOS"
        cp obj/libaes/GEMEVNT.TOS "$work/GEMEVPE.TOS"
    fi
    cp obj/ldso/test/librt.so obj/ldso/test/libdyn.so "$work/GEMSYS/LIB/X32/"
    cp obj/ldso/test/BD.SO "$work/GEMSYS/LIB/X32/"
    cp obj/ldso/test/SO*.TOS "$work/"
    cp obj/ldso/test/soapp.elf "$work/SOAPP.TOS"
    cp obj/ldso/test/probe.so "$work/GEMSYS/LIB/X32/PROBE.SO"
    cp obj/ldso/test/STATICPH.TOS "$work/"
    cp obj/ldso/test/dyntest.elf "$work/DYNTEST.TOS"
    cp obj/ldso/test/dynpie.elf "$work/DYNPIE.TOS"
    cp obj/ldso/test/BADPR.SO obj/ldso/test/NESTD.SO "$work/GEMSYS/LIB/X32/"
    cp obj/ldso/test/DYN*.TOS "$work/"
fi
# If available from an enabled build, also prove disabled kernels reject it.
if [ -f obj/ldso/test/dyntest.elf ]; then
    cp obj/ldso/test/dyntest.elf "$work/DYNTEST.TOS"
fi
cp "$firmware/OVMF_VARS_4M.fd" "$work/vars.fd"

# A raw image also works in restricted containers where QEMU fat:rw cannot
# create its temporary files in /var/tmp. Always use private disk/NVRAM copies.
set -- "$work/EFI" "$work/X32CB.TOS" "$work/X32VDI.TOS"
if grep -q '^CONF_WITH_ELF_VECTOR_ENTRY_TEST=y' .config; then
    cp obj/ldso/test/STKVEC.ELF "$work/STKVEC.ELF"
    set -- "$@" "$work/STKVEC.ELF"
fi
if [ -f "$work/EMUCON.TOS" ]; then
    set -- "$@" "$work/EMUCON.TOS"
fi
if [ -f "$work/VDIIMP.TOS" ]; then
    set -- "$@" "$work"/VDI*.TOS
fi
if [ -d "$work/GEMSYS" ]; then
    set -- "$@" "$work/GEMSYS" "$work"/SO*.TOS "$work"/CLIENT*.TOS "$work/STATICPH.TOS"
fi
if [ -f "$work/CUIS.TOS" ]; then
    set -- "$@" "$work/CUIS.TOS" "$work/CUISCHED.TOS" "$work/ASYNC.TOS" "$work/GEM.TOS" "$work/GEMLIFE.PRG" "$work/GEMMSG.TOS" "$work/GEMPEER.TOS" "$work/GEMEVNT.TOS" "$work/GEMEVPE.TOS" "$work/GEMWIN.TOS" "$work/GEMUPD.TOS" "$work/GEMFOC.TOS" "$work/GEMINP.TOS" "$work/GEMMCTL.TOS" "$work/GEMDRAW.TOS" "$work/GEMTEST.RSC" "$work/GEMORIG.RSC" "$work/GEMCOLOR.RSC" "$work/GEM256.RSC" "$work/APPS" "$work/RPATH" "$work/WORK" "$work/FROM_ARG" "$work/ROOT.DAT"
fi
if [ -f "$work/DYNTEST.TOS" ]; then
    set -- "$@" "$work"/DYN*.TOS
fi
if [ -n "${MMAP_BOOT_FORM_INPUT:-}" ]; then
    : > "$work/FORMTEST.ON"
    set -- "$@" "$work/FORMTEST.ON"
fi
tools/mkhdisk.sh "$work/disk.img" 33554432 "$@" \
    "$work/X32HELLO.TOS" "$work/X32RELOC.TOS" "$work/X32NOREL.TOS" \
    "$work/X32BIG.TOS" "$work/X32TRUNC.TOS" > "$work/disk.log" 2>&1 || {
        cat "$work/disk.log"
        exit 1
    }
set -- qemu-system-x86_64
if [ -n "${QEMU_DATA_DIR:-}" ]; then
    set -- "$@" -L "$QEMU_DATA_DIR"
fi
if [ -n "${MMAP_BOOT_FORM_INPUT:-}" ]; then
    set -- "$@" -qmp "unix:$work/qmp.sock,server=on,wait=off"
    : > "$log"
    python3 tools/exercise-gem-forms.py "$work/qmp.sock" "$log" "${MMAP_BOOT_SCREENSHOT:-}" \
        "$boot_timeout" > "$log.capture" 2>&1 &
    capture=$!
elif [ -n "${MMAP_BOOT_SCREENSHOT:-}" ]; then
    set -- "$@" -qmp "unix:$work/qmp.sock,server=on,wait=off"
    : > "$log"
    python3 tools/capture-gem-screen.py "$work/qmp.sock" "$log" "$MMAP_BOOT_SCREENSHOT" \
        "$boot_timeout" > "$log.capture" 2>&1 &
    capture=$!
fi
set +e
timeout "$boot_timeout" "$@" -machine pc -m 256 \
    -cpu qemu64,+pdpe1gb -nic none \
    -drive if=pflash,format=raw,readonly=on,file="$firmware/OVMF_CODE_4M.fd" \
    -drive if=pflash,format=raw,file="$work/vars.fd" \
    -drive format=raw,file="$work/disk.img" \
    -serial file:"$log" -display none > "$log.qemu" 2>&1
rc=$?
set -e
capture_rc=0
if [ -n "$capture" ]; then
    wait "$capture" || capture_rc=$?
    cat "$log.capture"
    capture=
fi
cat "$log.qemu"
if [ -f "$log" ]; then cat "$log"; fi
[ "$capture_rc" -eq 0 ] || exit "$capture_rc"
[ "$rc" -eq 124 ] || { echo "QEMU exited unexpectedly: $rc"; exit 1; }
[ "$(grep -c 'EFI entry reached' "$log" || true)" -eq 1 ]
if grep -qE 'panic:|memtest: FAIL|mmap syscalls: FAIL' "$log"; then
    echo 'Boot log contains a panic or failed test' >&2
    exit 1
fi
if grep -q '^CONF_WITH_CUIS=y' .config; then
    grep -q 'x86-64 CUIS input history: PASS' "$log"
fi
grep -q 'x86-64 unlinked file backing: PASS' "$log"
if grep -q '^CONF_WITH_CUIS_RECEIPT_TEST=y' .config &&
   grep -q '^CONF_WITH_MULTITHREADING=y' .config &&
   grep -q '^CONF_WITH_MMAP=y' .config; then
    grep -q 'x86-64 receipt publisher fault/recovery: PASS' "$log"
fi
grep -q "x86-64 mmap syscalls: $expected" "$log"
if [ "$expected" = PASS ]; then grep -q 'x86-64 file mappings/COW: PASS' "$log"; fi
if [ "$expected" = PASS ] && grep -q '^CONF_WITH_MULTITHREADING=y' .config; then
    grep -q 'x86-64 executable clone: PASS' "$log"
    grep -q 'x86-64 active-group clone: PASS' "$log"
    if grep -q '^CONF_WITH_MULTITHREADING=y' .config; then
        grep -q 'x86-64 public Pclone: PASS' "$log"
        grep -q 'x86-64 SAME_PROCESS threads: PASS' "$log"
    fi
fi
if grep -q '^CONF_WITH_ELF_SHARED=y' .config; then
    if [ -f "$work/STKVEC.ELF" ]; then
        grep -q 'native static ELF vector startup: PASS' "$log"
        grep -q 'native Pexecve syscall: PASS' "$log"
    fi
    grep -q 'x86-64 ldso relocations: PASS' "$log"
    [ "$(grep -c 'x32 dynamic CRT lifecycle: PASS' "$log")" -eq 8 ]
    grep -q 'x86-64 LD.SO runtime: PASS' "$log"
    grep -q 'x86-64 PT_INTERP startup: PASS' "$log"
fi
if [ -f "$work/VDIIMP.TOS" ]; then
    grep -q 'x86-64 VDI imports: PASS' "$log"
fi
if grep -q '^CONF_WITH_LIBAES *= *y' obj/auto.conf; then
    if grep -q '^CONF_WITH_X32_VDI *= *y' obj/auto.conf; then
        grep -q 'x32 CUIS VDI enforcement: PASS' "$log"
        if grep -q '^CONF_WITH_USER_CALLBACKS *= *y' obj/auto.conf; then
            grep -q 'x32 async foreign callback: PASS' "$log"
        fi
    fi
    grep -q 'x32 async launch/wait: PASS' "$log"
    grep -q 'x32 GEM lifecycle/timers: PASS' "$log"
    grep -q 'x32 AES explicit contexts and shared CUIS boundary: PASS' "$log"
    grep -q 'x32 GEM shell queries: PASS' "$log"
    grep -q 'x32 GEM shell vectors: PASS' "$log"
    grep -q 'x32 GEM accessory registration: PASS' "$log"
    grep -q 'native x32 CUIS descriptor ARM/poll/COMMIT/retirement: PASS' "$log"
    if grep -q '^CONF_WITH_CUIS_WAIT_TEST *= *y' obj/auto.conf; then
        grep -q 'native x32 CUIS admitted poll rejects replaced descriptor: PASS' "$log"
    fi
    grep -q 'x32 GEM discovery/control/shutdown: PASS' "$log"
    grep -q 'x32 GEM shared shell buffer: PASS' "$log"
    grep -q 'x32 GEM desktop/clipboard metadata: PASS' "$log"
    grep -q 'x32 GEM parallel shell launch: PASS' "$log"
    grep -q 'x32 GEM shell launch directories: PASS' "$log"
    grep -q 'x32 GEM explicit immediate/parallel launches: PASS' "$log"
    grep -q 'x32 GEM child exit: PASS' "$log"
    grep -q 'x32 GEM chain handoff: PASS' "$log"
    grep -q 'x32 GEM discovery/messages: PASS' "$log"
    grep -q 'x32 GEM window messages/focus: PASS' "$log"
    grep -q 'x32 GEM window lookup: PASS' "$log"
    grep -q 'x32 GEM window/desktop APIs: PASS' "$log"
    grep -q 'x32 GEM file-backed AES defaults: PASS' "$log"
    grep -q 'x32 GEM input events: PASS' "$log"
    grep -q 'x32 GEM mouse control: PASS' "$log"
    if grep -q '^CONF_WITH_X32_VDI *= *y' obj/auto.conf; then
        grep -q 'x32 GEM object drawing: PASS' "$log"
        grep -q 'x32 GEM colour icons: PASS' "$log"
        grep -q 'x32 GEM menu items: PASS' "$log"
        if [ -n "${MMAP_BOOT_FORM_INPUT:-}" ]; then
            grep -q 'x32 GEM file selectors: PASS' "$log"
            grep -q 'x32 GEM box animations: PASS' "$log"
            grep -q 'x32 GEM graphics tracking: PASS' "$log"
            grep -q 'x32 GEM idle click: PASS' "$log"
            grep -q 'x32 GEM graphics setup/cursors: PASS' "$log"
            grep -q 'x32 GEM sliders: PASS' "$log"
            grep -q 'x32 GEM menu bar: PASS' "$log"
            grep -q 'x32 GEM menu handoff: PASS' "$log"
        fi
        grep -q 'x32 GEM 3D objects: PASS' "$log"
        grep -q 'x32 GEM resource loading: PASS' "$log"
    else
        grep -q 'x32 GEM object drawing: unavailable' "$log"
    fi
    grep -q 'x32 GEM update/regions: PASS' "$log"
    grep -q 'x32 GEM window lifecycle: PASS' "$log"
    grep -q 'x32 GEM combined events: PASS' "$log"
    grep -q 'x32 GEM reverse completion order and independent reaping: PASS' "$log"
    test "$(grep -c 'x32 async orphan: PASS' "$log")" -ge 4
    grep -q 'x86-64 async process calls: PASS' "$log"
    grep -q 'x86-64 CUIS scheduler: PASS' "$log"
    grep -q 'x32 CUIS messages: PASS' "$log"
    grep -q 'x32 CUIS pointer/events: PASS' "$log"
    grep -q 'x32 CUIS keyboard: PASS' "$log"
    grep -q 'x32 CUIS focus: PASS' "$log"
    grep -q 'x32 CUIS clipping: PASS' "$log"
    grep -q 'x32 CUIS visibility: PASS' "$log"
    grep -q 'x32 libaes objects: PASS' "$log"
    grep -q 'x32 libaes/CUIS sessions: PASS' "$log"
    grep -q 'x86-64 CUIS sessions: PASS' "$log"
fi
# Runnable Pclone provides the managed/asynchronous continuations.
if grep -q '^CONF_WITH_MULTITHREADING *= *y' obj/auto.conf; then
    grep -q 'native owner generation wake with false predicate: PASS' "$log"
    grep -q 'native IRQ wake/idle admission and blocked-owner resume: PASS' "$log"
    grep -q 'native scheduler durable controller/completion abandonment: PASS' "$log"
    grep -q 'native managed TID admission wait/resume: PASS' "$log"
    grep -q 'native quiescent waiter retirement: PASS' "$log"
    grep -q 'native allocation/reservation ownership and orphan reclamation: PASS' "$log"
fi
grep -q 'x86-64 memtest: PASS' "$log"
if grep -q '^CONF_WITH_XFS *= *y' obj/auto.conf; then
    grep -q 'native XFS non-root basepage CWD inheritance and retirement: PASS' "$log"
fi
grep -q 'Welcome to EmuCON2' "$log"
if sed -n '/x86-64 memtest: PASS/,$p' "$log" | grep -q 'process fault:'; then
    echo 'Process fault after memory tests completed' >&2
    exit 1
fi
# The register-pattern IRQ probe executes in the public managed Pclone worker.
if [ "$expected" = PASS ] && grep -q '^#define CONF_WITH_MULTITHREADING 1' obj/autoconf.h; then
    grep -aq 'native x32 interrupted-user GPR/FXSAVE/iret capture: PASS' "$log" || {
        echo "Missing actual ring-3 interrupted-user capture evidence" >&2; exit 1;
    }
    grep -aq "native x32 fresh owned IRQ image round trip: PASS" "$log" || {
        echo "Missing native fresh owned IRQ image round-trip evidence" >&2; exit 1;
    }
fi
echo "Private Mmap/Munmap/Mprot boot tests passed ($expected)."
