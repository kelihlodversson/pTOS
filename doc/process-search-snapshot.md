# PROCESS directory snapshots and GEMDOS compatibility

The PROCESS file transaction owns directory handles. A private fork stages
each provider iterator and pending entry before publication. The parent and
child can continue and close independently. Providers that cannot duplicate a
live iterator fail preparation. Rollback and media retirement close each
acquired handle once.

GEMDOS DTA selection, wildcard filters and the association between each DTA
and directory handle live in userspace. A private fork inherits these bytes at
their original logical addresses. OrthoTOS translates raw m68k PRG traps using
the loaded program's explicit basepage and libcmpt.so. Native source bindings
on m68k, ARM and x32 use the same userspace implementation.

## Shared address spaces

Ssystem(-11, address, length) registers an opaque userspace record. A positive
length supplies the default if the image has none. A negative length explicitly
binds a newly entered image. The absolute length is the inheritable prefix in
bytes (1 through 512). Ssystem(-11, 0, 0) queries the current selection. The
return value is zero for the image default or the userspace address of the
PROCESS override. Negative values report GEMDOS errors.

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
