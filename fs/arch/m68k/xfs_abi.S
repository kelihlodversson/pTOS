/* XFS pointer-return callbacks on m68k fastcall kernels.
 * GPL version 2 or later. See doc/license.txt. */

#include "asmdefs.h"

        .text

/* XFS takes stack arguments and returns pointers in D0. The kernel
 * passes the first two pointers in A0/A1 and returns pointers in A0. */
        .globl  C_SYM(ptos_xfs_call_init)
C_SYM(ptos_xfs_call_init):
        move.l  a1,-(sp)                // services
        jsr     (a0)
        addq.l  #4,sp
        move.l  d0,a0
        rts

        .globl  C_SYM(ptos_xfs_call_getdev)
C_SYM(ptos_xfs_call_getdev):
        move.l  4(sp),-(sp)             // special, spilled by the caller
        move.l  a1,-(sp)                // cookie
        jsr     (a0)
        addq.l  #8,sp
        move.l  d0,a0
        rts

/* Preserve the stack ABI's D2 and mirror D0 to A0 for XFS providers
 * built by the SDK with fastcall enabled. */
        .globl  C_SYM(ptos_xfs_cdecl_kmalloc)
C_SYM(ptos_xfs_cdecl_kmalloc):
        move.l  4(sp),d0
        move.l  d2,-(sp)
        jsr     C_SYM(ptos_xfs_kmalloc)
        move.l  (sp)+,d2
        move.l  a0,d0
        rts

        .globl  C_SYM(ptos_xfs_cdecl_kfree)
C_SYM(ptos_xfs_cdecl_kfree):
        move.l  4(sp),a0
        move.l  d2,-(sp)
        jsr     C_SYM(ptos_xfs_kfree)
        move.l  (sp)+,d2
        rts

#if CONF_WITH_XFS_BIO
/* The SDK uses the kernel clobber set for calls to stack ABI functions in
 * fastcall builds. Preserve the driver's D2, then mirror D0 in A0 for
 * pointer-returning callbacks built with either convention. All of these
 * non-variadic arguments occupy one 32-bit stack slot. */
        .macro  bio_entry name,nargs
        .globl  C_SYM(ptos_bio_stack_\name)
C_SYM(ptos_bio_stack_\name):
        move.l  d2,-(sp)
        .rept   \nargs
        move.l  (4 * (\nargs + 1))(sp),-(sp)
        .endr
        jsr     ptos_bio_impl_\name
        lea     (4 * \nargs)(sp),sp
        move.l  (sp)+,d2
        move.l  d0,a0
        rts
        .endm
        bio_entry invalidate,1
        bio_entry disk_change,1
        bio_entry disk_transfer,5
        bio_entry sync_drive,1
        bio_entry mark_dirty,1
        bio_entry write_unit,1
        bio_entry lookup,3
        bio_entry read_unit,3
        bio_entry get_unit,3
        bio_entry resident,3
        bio_entry release_resident,1
        bio_entry lock_unit,1
        bio_entry unlock_unit,1
        bio_entry linear_read,5
        bio_entry linear_write,5
        bio_entry set_logical,2
        bio_entry set_physical,2
        bio_entry validate,2
        bio_entry release_device,1
        bio_entry get_device,1
        bio_entry reserve_device,1
        bio_entry config,3
#endif
