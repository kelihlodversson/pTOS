# PROCESS directory snapshots and GEMDOS compatibility

The PROCESS file transaction owns directory handles. A private fork stages
each provider iterator and pending entry before publication. The parent and
child can continue and close independently. Providers that cannot duplicate a
live iterator fail preparation. Rollback and media retirement close each
acquired handle once.

GEMDOS wildcard searches store an opaque userspace reference in the DTA's
21 reserved bytes. Copying the DTA with `memcpy` gives the copy the same
next entry. `Fsnext` advances the shared search and writes the result to
the selected buffer. Starting a new search at the original DTA, eviction,
or exhaustion invalidates the old reference in every copy (`ENMFIL`).
The search table owns the underlying directory fd. A private fork inherits these bytes at
their original logical addresses. OrthoTOS translates raw m68k PRG traps using
the loaded program's explicit basepage and libcmpt.so. Native source bindings
on m68k, ARM and x32 use the same userspace implementation.

## Shared address spaces

The pt/OS GEMDOS call `Pinfo(op, buf, size)` (0x197) operates on the
calling PROCESS. m68k passes the function WORD, operation WORD, buffer LONG
and size LONG. ARM and x32 use the same three arguments in native syscall
slots. All three operations take a 12-byte native-endian `struct pinfo_runtime`
from the SDK's `<mint/pinfo.h>`, with three 32-bit fields in this order.

* `PINFO_RUNTIME_GET` (0) ignores the input, clears the first two fields
  and returns the current override in `override_address`.
* `PINFO_RUNTIME_REGISTER` (1) supplies `image_base` and `inherit_bytes`.
  It registers this default on first use and returns the active override in
  the same call. It preserves any existing binding.
* `PINFO_RUNTIME_BIND` (2) explicitly installs the supplied image default
  and returns zero in `override_address`. OrthoTOS uses it at guest entry.

The inheritable prefix is 1 through 512 bytes. A zero override selects the
image default. All successful calls return E_OK. Unknown operations return
EINVFN, incorrect sizes or missing registration fields return EINVAL, and
inaccessible user memory reports a copy error. A failed operation preserves
the previous binding. The kernel treats the record contents as opaque.

Each new shared-VM PROCESS receives its own zero-filled runtime record on a
separate writable page of its factory allocation. Plain CLONE_VM copies the
registered prefix, which includes the selected DTA address. CLONE_COPY_ALL_HANDLES
starts with an empty record. Each child starts with fresh search filters.
SAME_PROCESS threads use the same record as their siblings. A private fork of
a process using an override copies the full record. Exec resets the binding.
The supervisor basepage occupies a separate page. The existing clone allocation
and rollback path owns both pages.

The hosted PROCESS tests exercise independent continuation, media changes,
provider failures, rollback and resource counts. ParaTOS tests/orthotos/boot.sh
runs raw m68k traps and both shared-VM inheritance policies under QEMU.
