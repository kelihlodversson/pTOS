#!/bin/sh
# Check the actual linker inputs, including builds that use LTO.
set -eu

grep -qx 'LOAD obj/bios.o' emutos.map || {
    echo 'Cannot identify native kernel inputs in emutos.map' >&2
    exit 1
}
objects='gemstart|geminit|deskstart|deskmain|cmdmain'
# The x32 embedded-CLI compatibility profile embeds a ring-3 ELF image.
if ! grep -qx 'CONF_WITH_CLI=y' .config || grep -qx 'CONF_EXTERNAL_CLI=y' .config; then
    objects="$objects|emucon_image"
fi
if grep -E "^LOAD obj/($objects)\.o$" emutos.map; then
    echo 'Found an unexpected built-in user interface in the kernel' >&2
    exit 1
fi
