#!/bin/bash
#
# ci-x86_64.sh - build and test one pc-x86_64 configuration the way CI does
#
# Usage: tools/ci-x86_64.sh CONFIG       (products/CONFIG/ gets the image)
#
# Builds with the packaged pTOS cross compiler, checks the x32 VDI
# parameter contract and, for the configurations that boot or run something,
# boots it under QEMU/OVMF (tools/ci-x86_64-boot.sh) or runs the external
# desktop tests.  QEMU and OVMF have to be installed.
#

set -e -o pipefail
config=$1

make distclean >/dev/null 2>&1
make "${config}_defconfig" 2>&1 | tee build.log
make 2>&1 | tee -a build.log
tools/check-build-warnings.sh build.log
tools/check-kernel-apps.sh

nm emutos.efi > obj/kernel.symbols
if grep -Eq ' (GSX_ENTRY|vditrap|phys_work|vdi_service[^ ]*|vdi_v_[^ ]*|vdimouse_[^ ]*|normal_blit|bit_blt|FT_[[:alnum:]_]+)$' obj/kernel.symbols; then
    echo 'The kernel links a retired VDI or FreeType symbol' >&2
    exit 1
fi

make vdi-contract-test

# The PE32+ EFI application, plus the map file with its symbols.
mkdir -p "products/$config"
for product in *.efi emutos.map cli/emucon.tos emudesk.prg; do
    if [ -e "$product" ]; then
        cp "$product" "products/$config/"
    fi
done

if grep -qx 'CONF_WITH_PT_LOGIN=y' .config; then
    cp pt/login.app "products/$config/LOGIN.APP"
fi

# Shared desktop and console executables need the loader and libraries on
# their boot drive.  Keep the GEMSYS layout relative to the artifact root.
if grep -q '^CONF_WITH_ELF_SHARED=y$' .config; then
    runtime=obj/ldso/runtime/GEMSYS
    test -d "$runtime"
    rm -rf "products/$config/GEMSYS"
    cp -R "$runtime" "products/$config/"
fi

# A build that links is not a build that boots: without this, a regression in
# the boot path, the trap-dispatch/machine-hook layer, or the exception/panic
# path would still be a green job, since nothing above actually runs the
# image.  Only pc-x86_64 and pc-x86_64-eager boot this way (EFI/OVMF); a future non-EFI x86-64
# config would need its own check instead of this one.
case $config in
    pc-x86_64|pc-x86_64-callbacks|pc-x86_64-eager)
        tools/ci-x86_64-boot.sh
        ;;
esac

case $config in
    pc-x86_64-desktop)
        make test-cdis-scene
        ;;
    pc-x86_64-desktop-tests*)
        grep -qx 'CONF_WITH_CDIS_SURFACES=y' .config
        make -j2 x32-desktop-test

        # The shared desktop links against the loader and the libraries, and
        # the kernel has no AES of its own (the external libaes desktop).
        readelf -l emudesk.prg | grep '/GEMSYS/LIB/X32/LD.SO'
        readelf -d emudesk.prg | grep -E '\(NEEDED\).*\[libc\.so\]$'
        readelf -d emudesk.prg | grep -E '\(NEEDED\).*\[libaes\.so\]$'
        readelf -d emudesk.prg | grep -E '\(NEEDED\).*\[libvdi\.so\]$'
        readelf -d obj/libaes/libaes.so | grep -E '\(NEEDED\).*\[libvdi\.so\]$'
        grep -q ' T cuis_service$' obj/kernel.symbols
        if grep -Eq ' [Tt] (ui_start|aes_service|aes_tree_validate)$' obj/kernel.symbols; then
            echo 'External libaes desktop must not link kernel AES services' >&2
            exit 1
        fi

        readelf -l cli/emucon.tos | grep '/GEMSYS/LIB/X32/LD.SO'
        readelf -d cli/emucon.tos | grep '\[libc\.so\]'
        rc=0
        rm -rf obj/x32-desktop-runtime obj/x32-desktop-shutdown
        python3 tests/x32_desktop/run.py --output obj/x32-desktop-runtime || rc=$?
        # the shutdown request of the desktop (CONF_WITH_SHUTDOWN)
        if grep -q '^CONF_WITH_SHUTDOWN=y$' .config; then
            python3 tests/x32_desktop/run.py --mode shutdown --output obj/x32-desktop-shutdown \
                || rc=$?
        fi
        # what they left, for the artifact, whether they passed or not
        if [ -d obj/x32-desktop-runtime ]; then
            cp -r obj/x32-desktop-runtime "products/$config/desktop-runtime"
        fi
        if [ -d obj/x32-desktop-shutdown ]; then
            cp -r obj/x32-desktop-shutdown "products/$config/desktop-shutdown"
        fi
        exit $rc
        ;;
esac
