# Shared GEM code

EmuDesk and libaes compile the GEM object, rendering and resource routines
they use into their own user images. The parent directory supplies the
kernel CUIS services and the AES resource inputs.

The object-tree and layout helpers take caller-owned trees and explicit
workstation metrics. Drawing, forms, menus, the file selector and shell
queries use the private context bindings in `lib/aes/`. The resource
compiler generates the alert icons and strings from `aes/gem.rsc`.

`rsload_portable.c` decodes big-endian RSC files into native objects.
`gemrcfix.cpp` handles resources already in native layout. libaes owns
the transaction, metrics, registration and caller-storage lifetime.
`gemcicon.c` selects colour-icon planes for resource preparation and drawing.
