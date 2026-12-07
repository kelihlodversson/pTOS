#!/bin/sh
# Check the actual linker inputs, including builds that use LTO.
set -eu

grep -qx 'LOAD obj/bios.o' emutos.map || {
    echo 'Cannot identify native kernel inputs in emutos.map' >&2
    exit 1
}
objects='gemstart|geminit|gemsuper|deskstart|deskmain|cmdmain|emucon_image'
if grep -E "^LOAD obj/($objects)\.o$" emutos.map; then
    echo 'Found an unexpected built-in user interface in the kernel' >&2
    exit 1
fi
if grep -E '^LOAD .*[/](vdi_(gdos|sfont|ftsystem|speedo)\.o|libfreetype\.a)$|[[:space:]]FT_Init_FreeType$' emutos.map; then
    echo 'Found scalable font code in the kernel' >&2
    exit 1
fi
