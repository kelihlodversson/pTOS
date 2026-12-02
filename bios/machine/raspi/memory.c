/*
 * memory.c - Raspberry Pi memory and MMU initialization
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

/* #define ENABLE_KDEBUG */

#include "config.h"
#ifndef MACHINE_RPI
#error This file must only be compiled for raspberry PI targets
#endif

#include "portab.h"
#include "arch/arm/arm_boot.h"
#include "raspi_io.h"
#include "raspi_int.h"
#include "raspi_mbox.h"
#include "raspi_mmu.h"
#include "raspi_memory.h"
#include "raspi_memmap.h"
#include "tosvars.h"
#include "asm.h"
#include "processor.h"
#include "string.h"
#include "biosext.h"
#include "kprint.h"
#include "bios.h"

#if CONF_WITH_MMU_TEXT_PROTECT
/* page-granularity table covering section 0 (0x0-0xFFFFF), so ranges
 * within the first megabyte can be marked read-only individually.
 * Populated by raspi_mmu_bootstrap(), narrowed later (after boot-time
 * initializers have finished writing their targets) by
 * raspi_mmu_protect_range(). */
#define L2_ENTRIES (ARMV6MMU_LEVEL2_COARSE_PAGE_TABLE_SIZE / sizeof(struct TARMV6MMU_LEVEL2_EXT_SMALL_PAGE_DESCRIPTOR))
/* in the megabyte of the tables, built by raspi_mmu_bootstrap(); the window
 * is the first megabyte of the RAM, and the addresses are those of the kernel */
static struct TARMV6MMU_LEVEL2_EXT_SMALL_PAGE_DESCRIPTOR *text_protect_l2;
#define TEXT_PROTECT_BASE   RASPI_WINDOW_VBASE

/*
 * mark [start, end) read-only at page granularity. Both must fall
 * within section 0 (the first megabyte) - the only section raspi_mmu_bootstrap()
 * has broken out into a page table. Rounds start down / end up to
 * page boundaries, so it may protect a little more than asked.
 */
void raspi_mmu_protect_range(ULONG start, ULONG end)
{
    ULONG protect_start, protect_end;
    unsigned p;

    start -= TEXT_PROTECT_BASE;
    end -= TEXT_PROTECT_BASE;
    protect_start = start & ~(SMALL_PAGE_SIZE - 1);
    protect_end   = (end + SMALL_PAGE_SIZE - 1) & ~(SMALL_PAGE_SIZE - 1);

    /* text_protect_l2[] only has entries for section 0 (the first
     * megabyte); silently protecting just the subset that fits would
     * leave the rest of [start,end) writable while looking enabled -
     * defeating the point of a feature whose whole job is to fail loudly. */
    if (protect_start >= SECTION_SIZE || protect_end > SECTION_SIZE)
        panic("raspi_mmu_protect_range(%p,%p): outside the first megabyte\n",
              (void*)(start + TEXT_PROTECT_BASE), (void*)(end + TEXT_PROTECT_BASE));

    for (p = 0; p < L2_ENTRIES; p++)
    {
        ULONG page_addr = SMALL_PAGE_SIZE * p;
        if (page_addr >= protect_start && page_addr < protect_end)
            text_protect_l2[p].APXBit = APX_RO_ACCESS;
    }

    /* the updated descriptors just went through the D-cache like any other
     * write; without cleaning them out, the MMU's table walk can still see
     * the old (writable) descriptor in RAM and the protection would not
     * reliably take effect. */
    flush_data_cache_all();
    asm volatile ("mcr p15, 0, %0, c8, c7, 0" : : "r" (0));   /* invalidate unified TLB */
    data_sync_barrier();
    flush_prefetch_buffer();

    KDEBUG(("mmu: write-protecting [%p,%p)\n", (void*)(protect_start + TEXT_PROTECT_BASE), (void*)(protect_end + TEXT_PROTECT_BASE)));
}
#endif /* CONF_WITH_MMU_TEXT_PROTECT */

static UBYTE* coherent_buffer;

UBYTE* raspi_get_coherent_buffer(int tag)
{
    return coherent_buffer + (tag * 4096);
}

/*
 * The MMU is on, and the kernel runs in the window, when this is called: the
 * start (startup.S, raspi_mmu_boot.c) switched it on, cleared the BSS, and
 * found phystop, which is the top of the pool: the RAM below the megabyte
 * of the tables.  What is left is to find that megabyte, through the window.
 */
void raspi_vcmem_init(void)
{
    UBYTE *tables = phystop;            /* (in the window already) */

    /*
     * Describe the board before anything reads a peripheral register: the
     * mailbox calls need the peripheral and GPU bases.
     */
    raspi_board_init();

    coherent_buffer = tables + RASPI_COHERENT_OFFSET;
#if CONF_WITH_MMU_TEXT_PROTECT
    text_protect_l2 = (struct TARMV6MMU_LEVEL2_EXT_SMALL_PAGE_DESCRIPTOR *)
                      (tables + RASPI_L2_OFFSET);

    /* [_text, _etext) contains the kernel code and read-only data. */
    raspi_mmu_protect_range((ULONG)_text,
        (ULONG)_etext & ~(SMALL_PAGE_SIZE - 1));
#endif
}

/* Translate kernel RAM for a bus master such as raspi_dma_bus(). */
ULONG virt_to_phys(const void *va)
{
    ULONG a = (ULONG)(uintptr_t)va;

    if (a >= RASPI_WINDOW_VBASE && a - RASPI_WINDOW_VBASE < RASPI_WINDOW_SIZE)
        return a - RASPI_WINDOW_VBASE;
    KDEBUG(("virt_to_phys(%p): not RAM\n", va));
    return 0;
}

/* The kernel memory pool follows the image in the upper window. */
UBYTE *virt_pool_start(UBYTE *kernel_end)
{
    return kernel_end;          /* the memory of the kernel is all in the window */
}

extern ULONG boot_ttbr0;        /* startup.S */

/* how the table walk reads the table (raspi_mmu_boot.c) */
#ifdef TARGET_RPI1
#define RASPI_TTBR_MODE ( ARM_TTBR_INNER_CACHEABLE | ARM_TTBR_OUTER_NON_CACHEABLE)
#else
#define RASPI_TTBR_MODE ( ARM_TTBR_INNER_WRITE_BACK | ARM_TTBR_OUTER_WRITE_BACK)
#endif

/*
 * A reset comes back to startup.S with the MMU on, and goes to the physical
 * alias of the code, which only the table the MMU was first switched on with
 * has: load it before the jump (the tables of the processes have no identity
 * mapping).
 */
void machine_reset_prepare(void)
{
    ULONG zero = 0;

    __asm__ volatile ("mcr p15, 0, %0, c2, c0, 0" : : "r" (boot_ttbr0 | RASPI_TTBR_MODE) : "memory");
    __asm__ volatile ("mcr p15, 0, %0, c7, c5, 4" : : "r" (zero) : "memory");   /* flush the prefetch buffer */
    __asm__ volatile ("mcr p15, 0, %0, c8, c7, 0" : : "r" (zero) : "memory");   /* the whole TLB */
    __asm__ volatile ("mcr p15, 0, %0, c7, c10, 4" : : "r" (zero) : "memory");  /* data synchronization barrier */
    __asm__ volatile ("mcr p15, 0, %0, c7, c5, 4" : : "r" (zero) : "memory");
}


#ifdef TARGET_RPI1
//
// Cache maintenance operations for ARMv6
//
// NOTE: The following functions should hold all variables in CPU registers. Currently this will be
//   ensured using maximum optimization (see bios/processor.h).
//
//   The following numbers can be determined (dynamically) using CTR.
//   As long we use the ARM1176JZF-S implementation in the BCM2835 these static values will work:
//

#define DATA_CACHE_LINE_LENGTH      32

void invalidate_data_cache (void *start, long length)
{
    length += DATA_CACHE_LINE_LENGTH;

    while (1)
    {
        asm volatile ("mcr p15, 0, %0, c7, c14,  1" : : "r" ((ULONG)start) : "memory");

        if (length < DATA_CACHE_LINE_LENGTH)
        {
            break;
        }

        start += DATA_CACHE_LINE_LENGTH;
        length  -= DATA_CACHE_LINE_LENGTH;
    }

    data_sync_barrier ();
}
#else
// The RPI 2+ implementation is in cache_armv7.S
#endif
