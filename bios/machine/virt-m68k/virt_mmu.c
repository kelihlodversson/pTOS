/*
 * virt_mmu.c - the higher-half kernel of QEMU's m68k 'virt' machine: the
 * translation of addresses (the tables are built by virt_mmu_early.S)
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

#include "config.h"
#include "m68k_lowmem.h"
#include "portab.h"
#include "kprint.h"
#include "virt_mmu.h"


ULONG virt_to_phys(const void *va)
{
    ULONG a = (ULONG)(uintptr_t)va;

    if (a >= VIRT_WINDOW_VBASE && a - VIRT_WINDOW_VBASE < VIRT_MAX_RAM_SIZE)
        return a - VIRT_WINDOW_VBASE;
    if (a < M68K_LOW_KERNEL_LIMIT)                   /* the low memory, where it is (the disk buffer) */
        return a;

    KDEBUG(("virt_to_phys(%p): not RAM\n", va));
    return 0;
}

UBYTE *virt_pool_start(UBYTE *kernel_end)
{
    return kernel_end;                  /* the memory of the kernel is all in the window */
}

extern ULONG boot_root;                 /* startup.S */

/*
 * A reset comes back to startup.S, which goes to the physical alias of the
 * code: the tree the MMU was first switched on with maps it, and the trees of
 * the processes do not.  Load it again (and flush) before the jump.
 */
void machine_reset_prepare(void)
{
    __asm__ volatile ("move.l %0,%%d0\n\t.long 0x4e7b0806\n\t.long 0x4e7b0807\n\t.word 0xf518"
                      : : "g" (boot_root) : "d0", "memory");        /* movec d0,urp/srp, pflusha */
}
