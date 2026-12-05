/*
 * kheap.c - growable kernel-private heap (x86-64)
 *
 * See include/kheap.h for the contract.  Small blocks come from per-size-
 * class slabs (one physical page each), larger ones from a dedicated run of
 * pages.  Slab pages whose last block is freed go straight back to the
 * physical page allocator, so a burst of allocations (say, thousands of
 * KPROC records) does not leave the memory pinned afterwards.
 *
 * Copyright (C) 2026 The pTOS development team.
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

#include "config.h"
#ifndef MACHINE_PC_X86_64
#error This file must only be compiled for the pc-x86_64 machine
#endif

#include "portab.h"
#include "string.h"
#include "kheap.h"
#include "kowner.h"
#if CONF_WITH_MULTITHREADING && CONF_WITH_X86_64_MEMTEST
#include "ksched.h"
#include "biosext.h"
#endif
#include "pgtable.h"
#include "pmem.h"

#define PAGE            X86_64_PAGE_SIZE
#define PAGE_MASK       (~(UQUAD)(PAGE - 1))

#define SLAB_MAGIC      0x4B48534C41423031ULL   /* "KHSLAB01" */
#define LARGE_MAGIC     0x4B484C4152473031ULL   /* "KHLARG01" */
#define BLOCK_USED      0x4B48425553454421ULL   /* "KHBUSED!" */
#define BLOCK_FREE      0x4B48424652454521ULL   /* "KHBFREE!" */

/* Header at the start of every heap page; magic says which kind. */
struct slab {
    UQUAD magic;                /* SLAB_MAGIC or LARGE_MAGIC */
    struct slab *next;          /* slab: next slab with a free block */
    struct block *free;         /* slab: free-block list */
    UQUAD a;                    /* slab: class index; large: page count */
    UQUAD used;                 /* slab: blocks in use */
};
#define SLAB_HDR        sizeof(struct slab)     /* 40 */
#define SLAB_HDR_PAD    48                      /* keeps payloads 16-aligned */

struct block {
    UQUAD magic;                /* BLOCK_USED / BLOCK_FREE */
    struct block *next;         /* free: next free block in the slab */
};
#define BLOCK_HDR       sizeof(struct block)    /* 16 */

/* Block sizes including the 16-byte header: payloads of 48 .. 2032 bytes. */
static const UWORD class_size[] = { 64, 128, 256, 512, 1024, 2048 };
#define NUM_CLASSES     (sizeof(class_size) / sizeof(class_size[0]))
#define MAX_SMALL       (2048 - BLOCK_HDR)

/* sanity bound: 4 MiB and a page of header, the image window an x32 program is
 * loaded in as one block (bdos/elfld.c) */
#define MAX_LARGE_PAGES 1088

static struct slab *partial[NUM_CLASSES];
static KHEAP_STATS stats;
#if CONF_WITH_EXEC_HANDOFF_TEST
static EXEC_HANDOFF_HEAP_STATE handoff_heap;
typedef char handoff_slab_classes[(NUM_CLASSES == EXEC_HANDOFF_SLAB_CLASSES) ? 1 : -1];

void kheap_handoff_test_state(EXEC_HANDOFF_HEAP_STATE *state)
{
    *state = handoff_heap;
    state->pages = stats.pages;
}
#endif


static void *phys_to_virt(UQUAD phys)
{
    return (void *)(uintptr_t)(X86_64_PHYS_MAP_BASE + phys);
}

static BOOL in_direct_map(const void *p)
{
    UQUAD a = (UQUAD)(uintptr_t)p;

    return a >= X86_64_PHYS_MAP_BASE &&
           a - X86_64_PHYS_MAP_BASE < x86_64_pmem_highest_addr();
}

static struct slab *new_page(UQUAD pages)
{
    UQUAD phys = x86_64_pmem_try_alloc_pages(pages, 0);

    if (phys == X86_64_PMEM_NONE)
        return NULL;
    stats.pages += (ULONG)pages;
    return (struct slab *)phys_to_virt(phys);
}

static void release_page(struct slab *s, UQUAD pages)
{
    UQUAD phys = (UQUAD)(uintptr_t)s - X86_64_PHYS_MAP_BASE;

    s->magic = 0;               /* a stale pointer must not look live */
    x86_64_pmem_free_pages(phys, pages);
    stats.pages -= (ULONG)pages;
}

static struct slab *new_slab(UWORD cls)
{
    struct slab *s = new_page(1);
    UWORD size = class_size[cls];
    UBYTE *base;
    UQUAD i, n;

    if (!s)
        return NULL;
    memset(s, 0, PAGE);
#if CONF_WITH_EXEC_HANDOFF_TEST
    handoff_heap.slab[cls].pages++;
#endif
    s->magic = SLAB_MAGIC;
    s->a = cls;
    n = (PAGE - SLAB_HDR_PAD) / size;
    base = (UBYTE *)s + SLAB_HDR_PAD;
    for (i = n; i > 0; i--) {
        struct block *b = (struct block *)(base + (i - 1) * size);

        b->magic = BLOCK_FREE;
        b->next = s->free;
        s->free = b;
    }
    return s;
}

void *kalloc(ULONG size)
{
    UWORD cls;
    struct slab *s;
    struct block *b;
    UQUAD pages;

#if CONF_WITH_MULTITHREADING && CONF_WITH_X86_64_MEMTEST
    kowner_assert_unlocked();
    if (ksched_test_clone_masked()) panic("allocation in clone publication exclusion");
#endif
    if (!size)
        return NULL;

    if (size > MAX_SMALL) {
        if (size > (UQUAD)MAX_LARGE_PAGES * PAGE - SLAB_HDR_PAD)
            return NULL;
        pages = (size + SLAB_HDR_PAD + PAGE - 1) / PAGE;
        s = new_page(pages);
        if (!s)
            return NULL;
        memset(s, 0, pages * PAGE);
        s->magic = LARGE_MAGIC;
        s->a = pages;
        stats.live_blocks++;
        return (UBYTE *)s + SLAB_HDR_PAD;
    }

    for (cls = 0; class_size[cls] < size + BLOCK_HDR; cls++)
        ;
    s = partial[cls];
    if (!s) {
        s = new_slab(cls);
        if (s) {
            s->next = partial[cls];
            partial[cls] = s;
        } else {
            /* Reclaim can free a block without releasing its slab page. */
            s = partial[cls];
            if (!s)
                return NULL;
        }
    }

    b = s->free;
    s->free = b->next;
    s->used++;
    if (!s->free)
        partial[cls] = s->next;     /* full: off the list until a free */
    b->magic = BLOCK_USED;
    b->next = NULL;
    memset(b + 1, 0, class_size[cls] - BLOCK_HDR);
    stats.live_blocks++;
#if CONF_WITH_EXEC_HANDOFF_TEST
    handoff_heap.slab[cls].blocks++;
#endif
    return b + 1;
}

void kfree(void *p)
{
    UQUAD addr = (UQUAD)(uintptr_t)p;
    struct slab *s;
    struct block *b;
    UWORD cls;

#if CONF_WITH_MULTITHREADING && CONF_WITH_X86_64_MEMTEST
    kowner_assert_unlocked();
    if (ksched_test_clone_masked()) panic("free in clone publication exclusion");
#endif
    if (!p)
        return;

    if (!in_direct_map(p) || (addr & 15)) {
        stats.bad_frees++;
        return;
    }

    s = (struct slab *)(uintptr_t)(addr & PAGE_MASK);

    if (s->magic == LARGE_MAGIC && addr == (UQUAD)(uintptr_t)s + SLAB_HDR_PAD) {
        release_page(s, s->a);
        stats.live_blocks--;
        return;
    }

    if (s->magic != SLAB_MAGIC || addr - (UQUAD)(uintptr_t)s < SLAB_HDR_PAD + BLOCK_HDR) {
        stats.bad_frees++;
        return;
    }
    cls = (UWORD)s->a;
    b = (struct block *)p - 1;
    if (cls >= NUM_CLASSES || b->magic != BLOCK_USED ||
        (addr - BLOCK_HDR - (UQUAD)(uintptr_t)s - SLAB_HDR_PAD) % class_size[cls]) {
        stats.bad_frees++;          /* double free, or not a block start */
        return;
    }

    b->magic = BLOCK_FREE;
    b->next = s->free;
    if (!s->free) {                 /* was full: back on the list */
        s->next = partial[cls];
        partial[cls] = s;
    }
    s->free = b;
    stats.live_blocks--;
#if CONF_WITH_EXEC_HANDOFF_TEST
    handoff_heap.slab[cls].blocks--;
#endif

    if (--s->used == 0) {           /* empty: hand the page back */
        struct slab **link;

        for (link = &partial[cls]; *link; link = &(*link)->next)
            if (*link == s) {
                *link = s->next;
                break;
            }
#if CONF_WITH_EXEC_HANDOFF_TEST
        handoff_heap.slab[cls].pages--;
#endif
        release_page(s, 1);
    }
}

void kheap_stats(KHEAP_STATS *out)
{
    *out = stats;
}
