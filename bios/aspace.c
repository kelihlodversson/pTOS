/*
 * aspace.c - tracked process address spaces (32-bit MMU configurations)
 *
 * See include/procmem.h for the contract and include/aspace32.h for what the
 * page-table backend of the architecture (bios/arch/<arch>/aspace_hw.c)
 * provides.  An address space owns its root and every table page the backend
 * asks for, recorded in a kheap vector as they are allocated.  Destruction
 * walks that vector, so a mapping that failed half way, a process that exited
 * and a setup that was abandoned all release exactly the same set of pages.
 * Private pages (aspace_map_private()) are found by the OWNED flag of their
 * leaf and freed with the space; borrowed pages (procmem blocks, device
 * pages) are never freed with it.
 *
 * (The x86-64 kernel has its own, bios/machine/pc-x86_64/aspace.c: found
 * first through vpath.)
 *
 * Copyright (C) 2026 The pTOS development team.
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

#include "config.h"

#if CONF_WITH_USER_ASPACE && !defined(__x86_64__)

#include "portab.h"
#include "string.h"
#include "kheap.h"
#include "procmem.h"
#include "page_reclaim.h"
#include "../bdos/kaspace.h"
#include "biosext.h"
#include "pmem32.h"
#include "aspace32.h"
#include "gemerror.h"
#if CONF_WITH_MMAP
#include "../bdos/fileback.h"
#endif

#define ASPACE_MAGIC    0x41535033UL            /* "ASP3" */
#define FIRST_CAPACITY  16
#define PAGE            PMEM32_PAGE

/* pages of a per-process kernel stack (kstack_alloc()) */
#define KSTACK_PAGES    4

/* The kernel keeps this much free when a process asks for more memory (its
 * own page tables, kernel stacks and heap come first), and each table page
 * covers 512 pages of 4 KiB. */

#include "aspace_cow_types.h"
struct aspace {
    ULONG magic;
#if CONF_WITH_X86_64_MEMTEST || CONF_WITH_EXIT_HANDOFF_TEST
    LONG test_borrow_failure;
#endif
#if CONF_WITH_PRIVATE_CLONE
    struct cow_mapping *cow;
    struct cow_index *cow_root;
    BOOL clone_building;
#endif
    PADDR root;
    ULONG root_pages;
    PADDR *pages;               /* kheap vector: the table pages (not the root) */
    ULONG count;
    ULONG capacity;
    struct pin {                /* procmem ranges mapped (and so pinned) */
        VADDR va, bytes;
        BOOL retired;           /* exact pin remains owned until deferred unborrow */
    } *pins;
    ULONG npins, pin_capacity;
    ULONG nowned;               /* private backing pages: ours alone, freed with us */
};

static PADDR kernel_root;       /* the address space of the kernel itself */

/* Grows the vector and records a page; false (and nothing recorded) if the
 * vector could not grow. */
static BOOL record_page(struct aspace *as, PADDR phys)
{
    if (as->count == as->capacity) {
        ULONG cap = as->capacity ? as->capacity * 2 : FIRST_CAPACITY;
        PADDR *grown = kalloc(cap * sizeof(PADDR));

        if (!grown)
            return FALSE;
        if (as->pages) {
            memcpy(grown, as->pages, as->count * sizeof(PADDR));
            kfree(as->pages);
        }
        as->pages = grown;
        as->capacity = cap;
    }
    as->pages[as->count++] = phys;
    return TRUE;
}

/* the backend's table-page allocator: a zeroed page, recorded before it is
 * handed over so it cannot be forgotten */
static PADDR alloc_table_page(void *ctx)
{
    PADDR phys =
#if CONF_WITH_PRIVATE_CLONE
        (((ASPACE *)ctx)->clone_building && clone_injected()) ? PMEM32_NONE :
#endif
        pmem32_alloc(1, 1);

    if (phys == PMEM32_NONE)
        return PMEM32_NONE;
    if (!record_page(ctx, phys)) {
        pmem32_free(phys, 1);
        return PMEM32_NONE;
    }
    memset(pmem32_virt(phys), 0, PAGE);
    return phys;
}

ASPACE *aspace_create(void)
{
    struct aspace *as = kalloc(sizeof(*as));
    ULONG pages = aspace_hw_root_pages();
    PADDR root;

    if (!as)
        return NULL;
    root = pmem32_alloc(pages, aspace_hw_root_align());
    if (root == PMEM32_NONE) {
        kfree(as);
        return NULL;
    }
    memset(pmem32_virt(root), 0, pages * PAGE);
    aspace_hw_init_root(root);
    as->magic = ASPACE_MAGIC;
#if CONF_WITH_X86_64_MEMTEST || CONF_WITH_EXIT_HANDOFF_TEST
    as->test_borrow_failure=-1;
#endif
    as->root = root;
    as->root_pages = pages;
    return as;
}

#if CONF_WITH_MMAP
/*
 * Clean pages of a file mapped privately (doc/mmap.txt).  A record owns one
 * physical page and a reference on its backing object; `references` counts the
 * leaves that map it, in any address space, and the last one gives both up.
 * A leaf is a file page iff its physical page has a record: the hardware
 * backends keep no flag for it.  Such a leaf is never writable -- a write
 * fault copies the page first (aspace_fault_file()).
 */
#include "aspace_file_index.h"
static ULONG file_page_count, file_page_refs, file_cross_shares;

ULONG aspace_file_cross_shares(void) { return file_cross_shares; }
ULONG aspace_file_pages(void) { return file_page_count; }
ULONG aspace_file_references(void) { return file_page_refs; }

static void file_page_put(PADDR physical)
{
    FILE_PAGE *p = file_page_find(physical);

    if (!p || !p->references) panic("missing file page reference");
    file_page_refs--;
    if (--p->references)
        return;
    file_page_unpublish(p);
    file_page_count--;
    pmem32_free(physical, 1);
    fileback_put_page(p->backing);
    kfree(p);
}

BOOL aspace_file_cow(const ASPACE *as, VADDR va)
{
    PADDR phys;
    UWORD pr, fl;

    return aspace_hw_lookup(as->root, va, &phys, &pr, &fl) &&
           (file_page_find(phys) || buffer_is_zero_page(phys));
}
#define IS_FILE_PAGE(phys)  (file_page_find(phys) != NULL)
#else
#define IS_FILE_PAGE(phys)  FALSE
#endif

/* gives back the page of a private leaf: a file page loses a reference */
static void release_backing(PADDR phys)
{
#if CONF_WITH_MMAP
    if (buffer_shared_unmap(phys)) return;
#endif
#if CONF_WITH_PRIVATE_CLONE
    if (cow_release_backing(phys)) return;
#endif
#if CONF_WITH_MMAP
    if (IS_FILE_PAGE(phys)) {
        file_page_put(phys);
        return;
    }
#endif
    pmem32_free(phys, 1);
}

static void free_owned_leaf(VADDR va, PADDR phys, UWORD flags, void *ctx)
{
    struct aspace *as = ctx;

    (void)va;
    if (flags & ASPACE_LEAF_OWNED) {
#if CONF_WITH_PRIVATE_CLONE
        cow_unlink_mapping(as, va);
#endif
        release_backing(phys);
        as->nowned--;
    }
}

ASPACE_ROOT aspace_enter(ASPACE *as)
{
    ASPACE_ROOT previous = aspace_hw_current();

    aspace_hw_switch(as->root);
    return previous;
}

void aspace_leave(ASPACE_ROOT previous)
{
    aspace_hw_switch(previous);
}

void aspace_destroy(ASPACE *as)
{
    ULONG i;

    if (!as || as->magic != ASPACE_MAGIC)
        return;                 /* already destroyed (or never created) */

    /* The tables may not be freed while the CPU still walks them: the
     * Pterm()/error paths run in the dying process's own address space. */
    if (aspace_hw_current() == as->root)
        aspace_hw_switch(kernel_root);

    as->magic = 0;
    for (i = 0; i < as->npins; i++)
        procmem_pin(as->pins[i].va, as->pins[i].bytes, -1);
    kfree(as->pins);
    aspace_hw_walk(as->root, free_owned_leaf, as);
    for (i = 0; i < as->count; i++)
        pmem32_free(as->pages[i], 1);
    kfree(as->pages);
    pmem32_free(as->root, as->root_pages);
    kfree(as);
}

ASPACE_ROOT aspace_root(const ASPACE *as)
{
    return as->root;
}

BOOL aspace_is_current(const ASPACE *as)
{
    return as && as->root == aspace_hw_current();
}

ULONG aspace_table_pages(const ASPACE *as)
{
    return as->count + as->root_pages;
}
#if CONF_WITH_PRIVATE_CLONE_TEST
ULONG aspace_test_pin_count(const ASPACE *as,BOOL retired_only)
{
    ULONG i,count=0;
    for (i=0;i<as->npins;i++) if (!retired_only || as->pins[i].retired) count++;
    return count;
}
#endif

PADDR aspace_kernel_root(void)
{
    return kernel_root;
}

/* flushes the translations if `as` is the address space in use */
static void flush_if_current(const struct aspace *as)
{
    if (aspace_hw_current() == as->root)
        aspace_hw_flush();
}

BOOL aspace_map_page(ASPACE *as, VADDR va, PADDR phys, UWORD prot)
{
#if CONF_WITH_PRIVATE_CLONE
    if (cow_find(as, va)) return FALSE;
#endif
    if (!kaspace_mapping_change(as, va, PAGE)) return FALSE;
    if ((va | phys) & (PAGE - 1))
        return FALSE;
    /* the whole page must lie in the user half */
    if (va >= USER_VA_LIMIT || USER_VA_LIMIT - va < PAGE)
        return FALSE;
    return aspace_hw_map(as->root, va, phys, prot, 0, alloc_table_page, as);
}

/* All descriptors, table allocations and exact pins roll back together. */
#define BORROW_ROOT_PAGES(as) ((as)->root_pages)
#define BORROW_ROOT(as) ((as)->root)
#define BORROW_ALIAS(p) pmem32_virt(p)
#define BORROW_FREE(p) pmem32_free(p,1)
#define BORROW_MAP(as,va,p,prot) aspace_hw_map((as)->root,va,p,prot,0,alloc_table_page,as)
#define BORROW_OWNED(as,va) borrow_owned(as,va)
#define BORROW_FLUSH(as) flush_if_current(as)
#define BORROW_RESTORED(as) do { aspace_hw_code_changed();flush_if_current(as); } while (0)
#if CONF_WITH_PRIVATE_CLONE
static BOOL borrow_owned(ASPACE *as,VADDR va)
{
    PADDR physical;UWORD protection,flags;
    return aspace_hw_lookup(as->root,va,&physical,&protection,&flags) && (flags&ASPACE_LEAF_OWNED);
}
#endif
#define BORROW_HASH_COUNT(as) ((as)->root_pages+(as)->count)
#define BORROW_HASH_PAGE(as,i) ((i)<(as)->root_pages ? (const UBYTE *)pmem32_virt((as)->root)+(i)*USER_PAGE_SIZE : (const UBYTE *)pmem32_virt((as)->pages[(i)-(as)->root_pages]))
#include "aspace_procmem.h"

#if defined(__m68k__) && CONF_WITH_LEGACY_PEXEC
#include "aspace_procmem_text.h"
#endif

void aspace_shrink_procmem(ASPACE *as, VADDR va, VADDR bytes)
{
    VADDR keep_end = va + ((bytes + PAGE - 1) & ~(PAGE - 1));
    ULONG i;

    for (i = 0; i < as->npins; i++) {
        VADDR old_end, page;

        if (as->pins[i].va != va || as->pins[i].bytes <= keep_end - va)
            continue;
        old_end = (va + as->pins[i].bytes + PAGE - 1) & ~(PAGE - 1);
        if (!kaspace_mapping_change(as, keep_end, old_end - keep_end))
            panic("shrink during sealed startup");
        for (page = keep_end; page < old_end; page += PAGE)
            aspace_hw_unmap(as->root, page);
        as->pins[i].bytes = keep_end - va;
    }
    flush_if_current(as);
}

/* ---- walking, validation and private memory ------------------------- */

BOOL aspace_translate(const ASPACE *as, VADDR va, PADDR *phys, UWORD *prot)
{
    PADDR p;
    UWORD pr, fl;

    if (va >= USER_VA_LIMIT)            /* the kernel half is not in the tables of a process */
        return FALSE;
    if (!aspace_hw_lookup(as->root, va, &p, &pr, &fl))
        return FALSE;
    if (phys)
        *phys = p + (va & (PAGE - 1));
    if (prot)
        *prot = pr;
    return TRUE;
}

BOOL aspace_user_range_ok(const ASPACE *as, VADDR va, VADDR bytes, BOOL write)
{
    VADDR page, last;

    if (!bytes || va >= USER_VA_LIMIT || bytes > USER_VA_LIMIT - va)
        return FALSE;
    last = (va + bytes - 1) & ~(PAGE - 1);
    for (page = va & ~(PAGE - 1); ; page += PAGE) {
        UWORD prot;

        if (!aspace_translate(as, page, NULL, &prot) ||
            !(prot & ASPACE_PROT_USER) || (write && !(prot & ASPACE_PROT_WRITE)))
            return FALSE;
        if (page == last)
            break;
    }
    return TRUE;
}

/* Copies page by page through the window; the range was validated. */
static void copy_user(const ASPACE *as, UBYTE *kernel, VADDR va, ULONG bytes, BOOL to_user)
{
    while (bytes) {
        PADDR phys = 0;
        ULONG chunk = (ULONG)(PAGE - (va & (PAGE - 1)));
        UBYTE *user;

        if (chunk > bytes)
            chunk = bytes;
        aspace_translate(as, va, &phys, NULL);
        user = (UBYTE *)pmem32_virt(phys);
        if (to_user) {
            memcpy(user, kernel, chunk);
#if CONF_WITH_CDIS_SURFACES
            buffer_shared_written(phys);
#endif
        } else
            memcpy(kernel, user, chunk);
        kernel += chunk;
        va += chunk;
        bytes -= chunk;
    }
}

/* The kernel copies through the window, so every page must be RAM the
 * allocator owns: a page that is mapped for the process but is device memory,
 * or not RAM at all, is valid for user mode yet cannot be copied here -- refuse
 * it rather than dereference an alias that may fault. */
static BOOL range_copyable(const ASPACE *as, VADDR va, VADDR bytes, BOOL write)
{
    VADDR page, last;

    if (!aspace_user_range_ok(as, va, bytes, write))
        return FALSE;
    last = (va + bytes - 1) & ~(PAGE - 1);
    for (page = va & ~(PAGE - 1); ; page += PAGE) {
        PADDR phys;

        if (!aspace_translate(as, page, &phys, NULL) || !pmem32_is_allocated(phys))
            return FALSE;
        if (page == last)
            break;
    }
    return TRUE;
}

BOOL aspace_copy_to_user_ok(const ASPACE *as, VADDR va, ULONG bytes)
{
    return range_copyable(as, va, bytes, TRUE);
}

void *aspace_user_write_alias(const ASPACE *as, VADDR va, ULONG bytes)
{
    PADDR physical;
    if (!bytes || bytes > USER_PAGE_SIZE - (va & (USER_PAGE_SIZE - 1)) ||
        !range_copyable(as, va, bytes, TRUE) || !aspace_translate(as, va, &physical, NULL)) return NULL;
#if CONF_WITH_CDIS_SURFACES
    buffer_shared_written(physical);
#endif
    return pmem32_virt(physical);
}

BOOL aspace_copy_from_user(const ASPACE *as, void *dst, VADDR va, ULONG bytes)
{
    if (!range_copyable(as, va, bytes, FALSE))
        return FALSE;
    copy_user(as, dst, va, bytes, FALSE);
    return TRUE;
}

BOOL aspace_copy_to_user(const ASPACE *as, VADDR va, const void *src, ULONG bytes)
{
    if (!range_copyable(as, va, bytes, TRUE))
        return FALSE;
    copy_user(as, (UBYTE *)src, va, bytes, TRUE);
    return TRUE;
}

ULONG aspace_private_pages(const ASPACE *as)
{
    return as->nowned;
}

/*
 * The most aspace_map_private() can map now: the free physical memory less
 * the reserve and the cost it checks for below (a table page per 512 pages,
 * two more), and a few pages for the bookkeeping a caller may grow first.
 */
VADDR aspace_mappable_bytes(void)
{
    ULONG free = pmem32_free_bytes(), keep, pages;

    keep = PMEM32_FAULT_RESERVE + PMEM32_FAULT_COST + 6 * PAGE;
    if (free <= keep)
        return 0;
    pages = (free - keep) / PAGE;
    pages -= pages / 513 + 1;           /* pages + pages / 512 tables fit */
    return pages * PAGE;
}

/* undoes a failed mapping: the table pages recorded since `first_tables` go */
static void drop_new_tables(struct aspace *as, ULONG first_tables)
{
    if (as->count > first_tables) {
        aspace_hw_drop_tables(as->root, &as->pages[first_tables], as->count - first_tables);
        flush_if_current(as);
        while (as->count > first_tables)
            pmem32_free(as->pages[--as->count], 1);
    }
}

BOOL aspace_map_private(ASPACE *as, VADDR va, VADDR bytes, UWORD prot)
{
    VADDR pages, i, mapped = 0;
    PADDR backing;
    ULONG first_tables = as->count;

    if (!kaspace_mapping_change(as, va, bytes)) return FALSE;
    if ((va & (PAGE - 1)) || !bytes || va >= USER_VA_LIMIT ||
        bytes > USER_VA_LIMIT - va)
        return FALSE;
    pages = (bytes + PAGE - 1) / PAGE;
    if (va + pages * PAGE > USER_VA_LIMIT)
        return FALSE;

    /* all-or-nothing: refuse an overlap before touching anything */
    for (i = 0; i < pages; i++)
        if (aspace_translate(as, va + i * PAGE, NULL, NULL))
            return FALSE;

    /* the pages, the tables they need (one per 2 MiB) and the bookkeeping must
     * leave the kernel's reserve alone */
    if (!buffer_make_room(PMEM32_FAULT_RESERVE + PMEM32_FAULT_COST + (pages + pages / 512 + 2) * PAGE))
        return FALSE;

    for (i = 0; i < pages; i++) {
        backing = pmem32_alloc(1, 1);
        if (backing == PMEM32_NONE)
            break;
        memset(pmem32_virt(backing), 0, PAGE);
        if (!aspace_hw_map(as->root, va + i * PAGE, backing, prot, ASPACE_LEAF_OWNED,
                           alloc_table_page, as)) {
            pmem32_free(backing, 1);
            break;
        }
        as->nowned++;
        mapped++;
    }
    if (mapped == pages) {
        flush_if_current(as);
        return TRUE;
    }

    /* Roll back so the failed call leaves nothing: unmap what it mapped and
     * free the backing, then cut off and free the table pages it took. */
    for (i = 0; i < mapped; i++) {
        PADDR phys;
        UWORD pr, fl;

        if (aspace_hw_lookup(as->root, va + i * PAGE, &phys, &pr, &fl)) {
            pmem32_free(phys, 1);
            as->nowned--;
        }
        aspace_hw_unmap(as->root, va + i * PAGE);
    }
    drop_new_tables(as, first_tables);
    flush_if_current(as);
    return FALSE;
}

BOOL aspace_unmap_private(ASPACE *as, VADDR va, VADDR bytes)
{
    VADDR pages, i;

    if (!kaspace_mapping_change(as, va, bytes)) return FALSE;
    if ((va & (PAGE - 1)) || !bytes || va >= USER_VA_LIMIT ||
        bytes > USER_VA_LIMIT - va)
        return FALSE;
    pages = (bytes + PAGE - 1) / PAGE;

    /* all-or-nothing: every page must be one of ours before any is touched */
    for (i = 0; i < pages; i++) {
        PADDR phys;
        UWORD pr, fl;

        if (!aspace_hw_lookup(as->root, va + i * PAGE, &phys, &pr, &fl) ||
            !(fl & ASPACE_LEAF_OWNED))
            return FALSE;
    }
    for (i = 0; i < pages; i++) {
        PADDR phys;
        UWORD pr, fl;

        aspace_hw_lookup(as->root, va + i * PAGE, &phys, &pr, &fl);
        aspace_hw_unmap(as->root, va + i * PAGE);
#if CONF_WITH_PRIVATE_CLONE
        cow_unlink_mapping(as, va + i * PAGE);
#endif
        release_backing(phys);
        as->nowned--;
    }
    flush_if_current(as);
    return TRUE;
}

#if ARCH_HAS_DEMAND_PAGING
BOOL aspace_fault_in(ASPACE *as, VADDR va, UWORD prot)
{
    VADDR page = va & ~(VADDR)(PAGE - 1);
    PADDR backing;

    if (va >= USER_VA_LIMIT)
        return FALSE;
    if (aspace_translate(as, page, NULL, NULL))
        return TRUE;                    /* (a racing mapping: nothing to do) */
    if (!kaspace_materialization_change(as, page, PAGE, prot)) return FALSE;
    /* the page, the tables it may need and the bookkeeping must leave the
     * reserve alone */
    if (!buffer_make_room(PMEM32_FAULT_RESERVE + PMEM32_FAULT_COST))
        return FALSE;
    backing = pmem32_alloc(1, 1);
    if (backing == PMEM32_NONE)
        return FALSE;
    memset(pmem32_virt(backing), 0, PAGE);
    if (!aspace_hw_map(as->root, page, backing, prot, ASPACE_LEAF_OWNED,
                       alloc_table_page, as)) {
        pmem32_free(backing, 1);
        return FALSE;
    }
    as->nowned++;
    if (prot & ASPACE_PROT_EXEC)
        aspace_hw_code_changed();       /* the zeros went in through the data side: a page */
    flush_if_current(as);               /* that held code before must not run it again */
    return TRUE;
}

static BOOL release_lazy_allowed(const ASPACE *as, VADDR va, VADDR bytes, BOOL retired)
{
    VADDR pages, i;

    if (!retired && !kaspace_mapping_can_change(as, va, bytes)) return FALSE;
    if ((va & (PAGE - 1)) || !bytes || va >= USER_VA_LIMIT ||
        bytes > USER_VA_LIMIT - va)
        return FALSE;
    pages = (bytes + PAGE - 1) / PAGE;

    /* all-or-nothing: a page that is there must be one of ours */
    for (i = 0; i < pages; i++) {
        PADDR phys;
        UWORD pr, fl;

        if (aspace_hw_lookup(as->root, va + i * PAGE, &phys, &pr, &fl) &&
            !(fl & ASPACE_LEAF_OWNED))
            return FALSE;
    }
    return TRUE;
}

BOOL aspace_release_lazy_allowed(const ASPACE *as,VADDR va,VADDR bytes)
{ return release_lazy_allowed(as,va,bytes,FALSE); }
BOOL aspace_release_lazy_retired_allowed(const ASPACE *as,VADDR va,VADDR bytes)
{ return release_lazy_allowed(as,va,bytes,TRUE); }

static BOOL release_lazy_pages(ASPACE *as, VADDR va, VADDR bytes, BOOL retired)
{
    VADDR pages, i;
    if (!release_lazy_allowed(as,va,bytes,retired)) return FALSE;
    if (retired ? !kaspace_retirement_change(as,va,bytes,TRUE) :
                  !kaspace_mapping_change(as,va,bytes)) return FALSE;
    pages = (bytes+PAGE-1)/PAGE;
    for (i = 0; i < pages; i++) {
        PADDR phys;
        UWORD pr, fl;

        if (aspace_hw_lookup(as->root, va + i * PAGE, &phys, &pr, &fl)) {
            aspace_hw_unmap(as->root, va + i * PAGE);
#if CONF_WITH_PRIVATE_CLONE
            cow_unlink_mapping(as, va + i * PAGE);
#endif
            release_backing(phys);
            as->nowned--;
        }
    }
    flush_if_current(as);
    return TRUE;
}
BOOL aspace_release_lazy(ASPACE *as,VADDR va,VADDR bytes)
{ return release_lazy_pages(as,va,bytes,FALSE); }
BOOL aspace_release_lazy_retired(ASPACE *as,VADDR va,VADDR bytes)
{ return release_lazy_pages(as,va,bytes,TRUE); }

#endif

#if CONF_WITH_MMAP
/* 1: mapped/private copy ready, 2: allocation failure, 3: backing I/O error.
 * Logical permissions are checked by the reservation owner before this call. */
int aspace_fault_file(ASPACE *as, VADDR va, FILE_BACKING *backing, ULONG offset,
                      UWORD prot, BOOL write)
{
    FILE_PAGE *p;
    PADDR physical, old = PMEM32_NONE, current;
    UWORD pr, fl;
    BOOL copy = write && (prot & ASPACE_PROT_WRITE);
    BOOL zero = FALSE;

    va &= ~(VADDR)(PAGE - 1);
    if (va >= USER_VA_LIMIT)
        return 3;
    if (aspace_hw_lookup(as->root, va, &current, &pr, &fl)) {
        zero = buffer_is_zero_page(current);
        if (!copy || (!IS_FILE_PAGE(current) && !zero))
            return 3;
        old = current;
    }
    if (!kaspace_materialization_change(as, va, PAGE, prot)) return 2;
    if (old != PMEM32_NONE) p = file_page_find(old);
    else for (p = file_pages; p; p = p->next)
        if (p->backing == backing && p->offset == offset) break;
    /* A shared-page hit may still need new page tables and bookkeeping. */
    if (!buffer_make_room(PMEM32_FAULT_RESERVE + PMEM32_FAULT_COST))
        return 2;
    if (!copy && !p && fileback_hole(backing,offset,USER_PAGE_SIZE)) {
        physical = buffer_zero_page();
        return physical == BUFFER_PAGE_NONE ? 2 : aspace_fault_shared(as,va,physical,prot);
    }
    if (!copy && p) {
        if (!aspace_hw_map(as->root, va, p->physical, prot & ~ASPACE_PROT_WRITE,
                           ASPACE_LEAF_OWNED, alloc_table_page, as))
            return 2;
        if (p->first_root != as->root)
            file_cross_shares++;
        p->references++;
        file_page_refs++;
        as->nowned++;
        if (prot & ASPACE_PROT_EXEC)
            aspace_hw_code_changed();   /* (it may have been filled through a mapping that cannot execute) */
        flush_if_current(as);
        return 1;
    }
    physical = pmem32_alloc(1, 1);
    if (physical == PMEM32_NONE)
        return 2;
    if (zero)
        memset(pmem32_virt(physical),0,PAGE);
    else if (p)
        memcpy(pmem32_virt(physical), pmem32_virt(p->physical), PAGE);
    else if (fileback_read(backing, offset, pmem32_virt(physical), PAGE) != E_OK) {
        pmem32_free(physical, 1);
        return 3;
    }
    if (!copy) {
        p = kalloc(sizeof(*p));
        if (!p) {
            pmem32_free(physical, 1);
            return 2;
        }
        p->backing = backing;
        p->offset = offset;
        p->physical = physical;
        p->first_root = as->root;
        p->references = 1;
    }
    /* Replacing an existing leaf uses the present page tables; the old one is
     * not dropped until the complete replacement is ready. */
    if (!aspace_hw_map(as->root, va, physical, copy ? prot : prot & ~ASPACE_PROT_WRITE,
                       ASPACE_LEAF_OWNED, alloc_table_page, as)) {
        if (!copy)
            kfree(p);
        pmem32_free(physical, 1);
        return 2;
    }
    if (!copy) {
        file_page_publish(p);
        fileback_hold(backing);
        file_page_count++;
        file_page_refs++;
    }
    if (zero)
        buffer_shared_unmap(old);
    else if (old != PMEM32_NONE)
        file_page_put(old);
    else
        as->nowned++;
    if (prot & ASPACE_PROT_EXEC)
        aspace_hw_code_changed();       /* the page was written through the data side */
    flush_if_current(as);
    return 1;
}

#if CONF_WITH_CDIS_SURFACES
static BOOL collect_shared_leaf(ASPACE *as, VADDR va, UWORD rights, UWORD flags)
{
#if ARCH_ARM
    if (!(rights & ASPACE_PROT_WRITE)) return FALSE;
    aspace_hw_update(as->root, va, rights & ~ASPACE_PROT_WRITE, flags);
#else
    UNUSED(rights); UNUSED(flags);
    if (!aspace_hw_collect_modified(as->root, va)) return FALSE;
#endif
    flush_if_current(as);
    return TRUE;
}

BOOL aspace_collect_shared(ASPACE *as, VADDR va, PADDR physical)
{
    PADDR mapped;
    UWORD rights, flags;
    if (!aspace_hw_lookup(as->root, va, &mapped, &rights, &flags) || mapped != physical)
        return FALSE;
    return collect_shared_leaf(as, va, rights, flags);
}

#if CONF_WITH_CUIS
VADDR aspace_sample_shared_page(ASPACE *as, VADDR va)
{
    PADDR mapped;
    UWORD rights, flags;
    if (aspace_hw_lookup(as->root, va, &mapped, &rights, &flags)) {
        BUFFER_SHARED_PAGE *page = buffer_shared_find(mapped);
        if (page && page->changed && collect_shared_leaf(as, va, rights, flags))
            *page->changed = TRUE;
    }
    return va + PAGE;
}
#endif

#if ARCH_ARM
/* The region owner already validated logical write permission and MAP_SHARED.
 * Only promote an existing leaf belonging to a tracked object. */
int aspace_handle_watched_write(ASPACE *as, VADDR va, UWORD access)
{
    PADDR mapped;
    UWORD rights, flags;
    BUFFER_SHARED_PAGE *shared;
    if (!(access & ASPACE_PROT_WRITE) ||
        !aspace_hw_lookup(as->root, va, &mapped, &rights, &flags)) return -1;
    shared = buffer_shared_find(mapped);
    if (!shared || !shared->changed || !(rights & ASPACE_PROT_USER)) return -1;
    *shared->changed = TRUE;
    if (!(rights & ASPACE_PROT_WRITE)) {
        aspace_hw_update(as->root, va, rights | ASPACE_PROT_WRITE, flags);
        flush_if_current(as);
    }
    return 1;
}
#endif
#endif

int aspace_fault_shared(ASPACE *as, VADDR va, PADDR physical, UWORD prot)
{
    BUFFER_SHARED_PAGE *shared = buffer_shared_find(physical);
    PADDR old;
    BOOL present, mapped;
    UWORD leaf = buffer_is_zero_page(physical) ? prot & ~ASPACE_PROT_WRITE : prot;

    va &= ~(VADDR)(USER_PAGE_SIZE - 1);
    present = aspace_translate(as,va,&old,NULL);
    if (present && !buffer_is_zero_page(old)) return 3;
    if (!shared || shared->aliases == UINT32_MAX) return 2;
#if CONF_WITH_CDIS_SURFACES && ARCH_ARM
    if (shared->changed && !*shared->changed) leaf &= ~ASPACE_PROT_WRITE;
#endif
    shared->pins++;
    mapped = (present || buffer_make_room(PMEM32_FAULT_RESERVE + PMEM32_FAULT_COST)) &&
             kaspace_materialization_change(as,va,PAGE,prot) &&
             aspace_hw_map(as->root,va,physical,leaf,ASPACE_LEAF_OWNED,alloc_table_page,as);
    shared->pins--;
    if (!mapped) return 2;
    shared->aliases++;
    if (present) buffer_shared_unmap(old);
    else as->nowned++;
    if (leaf & ASPACE_PROT_EXEC) aspace_hw_code_changed();
    flush_if_current(as);
    return 1;
}

#endif

/* TRUE iff every page of [va, va + pages) is one of the private pages of `as` */
static BOOL range_is_private(const struct aspace *as, VADDR va, VADDR pages)
{
    VADDR i;

    for (i = 0; i < pages; i++) {
        PADDR phys;
        UWORD pr, fl;

        if (!aspace_hw_lookup(as->root, va + i * PAGE, &phys, &pr, &fl) ||
            !(fl & ASPACE_LEAF_OWNED) || IS_FILE_PAGE(phys))
            return FALSE;
#if CONF_WITH_MMAP
        if (buffer_shared_find(phys)) return FALSE;
#endif
    }
    return TRUE;
}

BOOL aspace_private_range_ok(const ASPACE *as, VADDR va, VADDR bytes)
{
    VADDR first;
    if (!as || !bytes || va >= USER_VA_LIMIT || bytes > USER_VA_LIMIT - va) return FALSE;
    first = va & ~(VADDR)(PAGE - 1);
    return range_is_private(as, first, (va + bytes - first + PAGE - 1) / PAGE);
}
#if CONF_WITH_PREEMPTION
BOOL aspace_irq_range_owned(const ASPACE *as,VADDR va,VADDR bytes)
{
    VADDR page,last;
    if (!as || !bytes || va>=USER_VA_LIMIT || bytes>USER_VA_LIMIT-va) return FALSE;
    last=(va+bytes-1)&~(VADDR)(PAGE-1);
    /* An OWNED file leaf holds its own cache-page/backing reference. Keeping
     * that mapping in the existing lease ledger also keeps that reference. */
    for(page=va&~(VADDR)(PAGE-1);;page+=PAGE) {
        PADDR physical;UWORD protection,flags;
        if (!aspace_hw_lookup(as->root,page,&physical,&protection,&flags) ||
            (!(flags&ASPACE_LEAF_OWNED) && !irq_procmem_pin_owned(as,page,physical))) return FALSE;
        if (page==last) return TRUE;
    }
}
#endif

BOOL aspace_move_private(ASPACE *from, ASPACE *to, VADDR va, VADDR bytes, UWORD prot)
{
    VADDR pages, i, mapped = 0;
    ULONG first_tables = to->count;

    if (from == to || (va & (PAGE - 1)) || !bytes || va >= USER_VA_LIMIT ||
        bytes > USER_VA_LIMIT - va)
        return FALSE;
    if (!kaspace_mapping_can_change(from,va,bytes) ||
        !kaspace_mapping_can_change(to,va,bytes)) return FALSE;
    if (!kaspace_mapping_change(from, va, bytes) ||
        !kaspace_mapping_change(to, va, bytes)) return FALSE;
    pages = (bytes + PAGE - 1) / PAGE;
    if (!range_is_private(from, va, pages))
        return FALSE;
#if CONF_WITH_PRIVATE_CLONE
    for (i = 0; i < pages; i++) if (cow_find(from, va + i * PAGE)) return FALSE;
#endif
    for (i = 0; i < pages; i++)
        if (aspace_translate(to, va + i * PAGE, NULL, NULL))
            return FALSE;

    for (i = 0; i < pages; i++) {
        PADDR phys;
        UWORD pr, fl;

        aspace_hw_lookup(from->root, va + i * PAGE, &phys, &pr, &fl);
        if (!aspace_hw_map(to->root, va + i * PAGE, phys, prot, ASPACE_LEAF_OWNED,
                           alloc_table_page, to))
            break;
        mapped++;
    }
    if (mapped != pages) {
        /* give back what `to` took: its mappings and the table pages it needed;
         * the pages themselves are still `from`'s */
        for (i = 0; i < mapped; i++)
            aspace_hw_unmap(to->root, va + i * PAGE);
        drop_new_tables(to, first_tables);
        flush_if_current(to);
        return FALSE;
    }
    for (i = 0; i < pages; i++) {
        aspace_hw_unmap(from->root, va + i * PAGE);
        from->nowned--;
        to->nowned++;
    }
    flush_if_current(from);
    flush_if_current(to);
    return TRUE;
}

/* A file page is never writable: it is shared until a write fault copies it.
 * Pages that are absent are legal only for a lazy reservation, which the
 * caller has validated and records the permissions of. */
static BOOL protect_private(ASPACE *as, VADDR va, VADDR bytes, UWORD prot, BOOL lazy)
{
    VADDR pages, i;

    if (!kaspace_mapping_change(as, va, bytes)) return FALSE;
    if ((va & (PAGE - 1)) || !bytes || va >= USER_VA_LIMIT ||
        bytes > USER_VA_LIMIT - va)
        return FALSE;
    pages = (bytes + PAGE - 1) / PAGE;
    for (i = 0; i < pages; i++) {
        PADDR phys;
        UWORD pr, fl;

        if (!aspace_hw_lookup(as->root, va + i * PAGE, &phys, &pr, &fl)) {
            if (!lazy)
                return FALSE;
        } else if (!(fl & ASPACE_LEAF_OWNED))
            return FALSE;
    }
    for (i = 0; i < pages; i++) {
        PADDR phys;
        UWORD pr, fl;

        if (!aspace_hw_lookup(as->root, va + i * PAGE, &phys, &pr, &fl))
            continue;
#if CONF_WITH_PRIVATE_CLONE
        {
            struct cow_mapping *mapping = cow_find(as, va + i * PAGE);
            if (mapping) mapping->protection = prot;
            if (mapping) pr = prot & ~ASPACE_PROT_WRITE;
            else
#endif
            pr = IS_FILE_PAGE(phys)
#if CONF_WITH_MMAP
                 || buffer_is_zero_page(phys)
#endif
                 ? (UWORD)(prot & ~ASPACE_PROT_WRITE) : prot;
#if CONF_WITH_CDIS_SURFACES && ARCH_ARM
            {
                BUFFER_SHARED_PAGE *shared = buffer_shared_find(phys);
                if (shared && shared->changed && !*shared->changed) pr &= ~ASPACE_PROT_WRITE;
            }
#endif
            (void)aspace_hw_update(as->root, va + i * PAGE, pr, fl);
#if CONF_WITH_PRIVATE_CLONE
        }
#endif
    }
    if (prot & ASPACE_PROT_EXEC)
        aspace_hw_code_changed();       /* (code relocated through the data side) */
    flush_if_current(as);
    return TRUE;
}

BOOL aspace_protect_private(ASPACE *as, VADDR va, VADDR bytes, UWORD prot)
{
    return protect_private(as, va, bytes, prot, FALSE);
}

BOOL aspace_protect_lazy(ASPACE *as, VADDR va, VADDR bytes, UWORD prot)
{
    return protect_private(as, va, bytes, prot, TRUE);
}

/*
 * Private segment of a program image: fresh zeroed pages with the segment's
 * own permissions, then the file bytes copied in through the window -- which,
 * unlike aspace_copy_to_user(), does not need the page to be user-writable,
 * so a read-only or executable segment can be filled.  The map_private()
 * contract (all-or-nothing, no leftovers) carries over: the copy cannot fail
 * once the pages are mapped.
 */
BOOL aspace_load_private(ASPACE *as, VADDR va, VADDR memsz,
                         UWORD prot, const void *src, ULONG filesz)
{
    const UBYTE *from = src;
    VADDR base = va & ~(PAGE - 1);
    VADDR at = va;

    if (filesz > memsz || !memsz || memsz > USER_VA_LIMIT)
        return FALSE;
    if (!aspace_map_private(as, base, memsz + (va - base), prot))
        return FALSE;
    while (filesz) {
        PADDR phys = 0;
        ULONG chunk = (ULONG)(PAGE - (at & (PAGE - 1)));

        if (chunk > filesz)
            chunk = filesz;
        aspace_translate(as, at, &phys, NULL);
        memcpy(pmem32_virt(phys), from, chunk);
        from += chunk;
        at += chunk;
        filesz -= chunk;
    }
    aspace_hw_code_changed();
    return TRUE;
}

/*
 * Kernel stacks.  A page run from the physical allocator, reached through
 * the window (so the same address in every address space); the stack pointer
 * starts at the top.
 */
#if CONF_WITH_X86_64_MEMTEST || CONF_WITH_EXIT_HANDOFF_TEST || CONF_WITH_PRIVATE_CLONE_TEST
static ULONG live_kstacks;
ULONG kstack_test_live(void) { return live_kstacks; }
#endif
PADDR kstack_alloc(uintptr_t *top)
{
    PADDR phys = pmem32_alloc(KSTACK_PAGES, 1);

    if (phys == PMEM32_NONE)
        return 0;
#if CONF_WITH_X86_64_MEMTEST || CONF_WITH_EXIT_HANDOFF_TEST || CONF_WITH_PRIVATE_CLONE_TEST
    live_kstacks++;
#endif
    *top = (uintptr_t)pmem32_virt(phys) + KSTACK_PAGES * PAGE;
    return phys;
}

void kstack_free(PADDR phys)
{
#if CONF_WITH_X86_64_MEMTEST || CONF_WITH_EXIT_HANDOFF_TEST || CONF_WITH_PRIVATE_CLONE_TEST
    if (phys) live_kstacks--;
#endif
    if (phys)
        pmem32_free(phys, KSTACK_PAGES);
}
#if CONF_WITH_SAVED_RETURN || CONF_WITH_EXEC_REPLACE
BOOL kstack_contains(PADDR phys, uintptr_t address)
{
    uintptr_t base = (uintptr_t)pmem32_virt(phys);
    return phys && address >= base && address - base < KSTACK_PAGES * PAGE;
}
#endif

/*
 * Supervisor-only access to someone else's process blocks, for exactly as long
 * as the kernel needs it.  Pexec() from a process builds the child's
 * basepage, environment and program under the launcher's page tables, in
 * blocks allocated after that address space exists; each is borrowed into it
 * (writable, no user bit, pinned so it cannot be freed from under the
 * mapping) when it is allocated and returned when it is freed.  Nothing else
 * in the window is reachable.
 */
BOOL aspace_borrow(ASPACE *as,VADDR va,VADDR bytes)
{
    /* A failed transaction owns its own rollback. Blind unborrow by address
     * could consume a pre-existing matching pin if preparation failed. */
    return aspace_map_procmem(as,va,bytes,ASPACE_PROT_WRITE);
}

static void drop_borrow_pin(ASPACE *as, VADDR va, VADDR bytes, BOOL retired)
{
    VADDR page, end;
    ULONG i,j;
    BOOL pinned=FALSE;
    for (i = as->npins; i-- > 0; )
        if (as->pins[i].va == va && as->pins[i].bytes == bytes && as->pins[i].retired == retired) {
            as->pins[i] = as->pins[--as->npins];
            pinned = TRUE;
            break;
        }
#if CONF_WITH_PRIVATE_CLONE
    if (!pinned) return; /* never unmap a copied/private former borrow */
#endif
    page = va & ~(PAGE - 1);
    end = (va + bytes + PAGE - 1) & ~(PAGE - 1);
    for (; page < end; page += PAGE) {
        /* Another exact borrow pin may still own this same leaf. */
        for (j=0;j<as->npins;j++)
            if (page<as->pins[j].va+as->pins[j].bytes && as->pins[j].va<page+PAGE) break;
        if (j==as->npins) aspace_hw_unmap(as->root, page);
    }
    flush_if_current(as);
    if (pinned) procmem_pin(va, bytes, -1);
}

BOOL aspace_defer_unborrow(ASPACE *as,VADDR va,VADDR bytes)
{
    ULONG i;
    for (i=as->npins;i-- >0;)
        if (as->pins[i].va==va && as->pins[i].bytes==bytes && !as->pins[i].retired) {
            as->pins[i].retired=TRUE;return TRUE;
        }
    /* A PRIVATE_VM snapshot can have copied a former borrow into owned RAM. */
#if CONF_WITH_PRIVATE_CLONE
    return TRUE;
#else
    return FALSE;
#endif
}

void aspace_unborrow(ASPACE *as,VADDR va,VADDR bytes)
{
    if (!kaspace_mapping_change(as,va,bytes)) panic("unborrow without mutable ownership");
    drop_borrow_pin(as,va,bytes,FALSE);
}
void aspace_unborrow_retired(ASPACE *as,VADDR va,VADDR bytes)
{
    ULONG i;
    if (!kaspace_retirement_change(as,va,bytes,FALSE)) panic("unborrow without retirement ownership");
    /* The fence is a page union; each existing pin keeps its exact dimensions.
     * Detach each pin once, before procmem notification can reenter teardown. */
    for (;;) {
        VADDR address=0,length=0;
        for (i=0;i<as->npins;i++)
            if (as->pins[i].retired && as->pins[i].va>=va &&
                as->pins[i].va-va<bytes && as->pins[i].bytes<=bytes-(as->pins[i].va-va)) {
                address=as->pins[i].va;length=as->pins[i].bytes;break;
            }
        if (!length) break;
        drop_borrow_pin(as,address,length,TRUE);
    }
}

/*
 * Gives the caller access to a block it borrowed: the same pages, now with
 * the user bit and the given permissions (ASPACE_PROT_*), e.g. the basepage and
 * TPA of a child that Pexec(PE_BASEPAGE) is about to hand to a user caller.
 * The block stays pinned and recorded as a borrow, so it goes back exactly as
 * before (aspace_unborrow()).
 */
BOOL aspace_regrant(ASPACE *as, VADDR va, VADDR bytes, UWORD prot)
{
    VADDR page = va & ~(PAGE - 1);
    VADDR end = (va + bytes + PAGE - 1) & ~(PAGE - 1);
    BOOL ok = TRUE;

    if (!kaspace_mapping_change(as, va, bytes)) return FALSE;
    for (; page < end; page += PAGE) {
        PADDR phys;
        UWORD pr, fl;

        if (!aspace_hw_lookup(as->root, page, &phys, &pr, &fl) ||
            !aspace_hw_update(as->root, page, prot, 0))
            ok = FALSE;
    }
    flush_if_current(as);
    return ok;
}

/*
 * The address space of the kernel itself, which is what is loaded while no
 * process runs (the boot code, a launcher that is the kernel): the process
 * window, supervisor-only.  The kernel reaches the pages of a process through
 * the physical-memory window whatever address space is loaded.
 */
BOOL aspace_kernel_init(void)
{
    ASPACE *as;
    PADDR window;
    VADDR va;

    if (!aspace_hw_init() || !procmem_window_init(&window))
        return FALSE;
    as = aspace_create();
    if (!as)
        return FALSE;
    for (va = 0; va < PROCMEM_WINDOW_BYTES; va += PAGE)
        if (!aspace_hw_map(as->root, PROCMEM_WINDOW_BASE + va, window + va,
                           ASPACE_PROT_WRITE, 0, alloc_table_page, as))
            return FALSE;
    kernel_root = as->root;
    aspace_hw_switch(kernel_root);
    return TRUE;
}

#if CONF_WITH_PRIVATE_CLONE
#define COW_FREE(p) pmem32_free((p), 1)
#define COW_ALLOC() (!buffer_make_room(PMEM32_FAULT_RESERVE + PMEM32_FAULT_COST) ? PMEM32_NONE : pmem32_alloc(1, 1))
#define COW_ALIAS(p) pmem32_virt(p)
#define COW_RAM(p) pmem32_is_allocated(p)
#define COW_NONE PMEM32_NONE
#define COW_CODE_CHANGED() aspace_hw_code_changed()
static void cow_flush(const ASPACE *as) { flush_if_current(as); }
static BOOL cow_replace(ASPACE *as, VADDR va, PADDR physical, UWORD prot)
{
    PADDR old; UWORD before, flags;
    if (!aspace_hw_lookup(as->root, va, &old, &before, &flags) || !(flags & ASPACE_LEAF_OWNED)) return FALSE;
    if (old == physical) return aspace_hw_update(as->root, va, prot, flags);
    return aspace_hw_map(as->root, va, physical, prot, flags, alloc_table_page, as);
}
static BOOL cow_map(ASPACE *as, VADDR va, PADDR physical, UWORD prot, BOOL owned)
{
    if (!aspace_hw_map(as->root, va, physical, prot,
            owned ? ASPACE_LEAF_OWNED : 0, alloc_table_page, as)) return FALSE;
    if (owned) as->nowned++;
    return TRUE;
}
static LONG cow_file_leaf(ASPACE *child, VADDR va, PADDR physical, UWORD protection)
{
#if CONF_WITH_MMAP
    BUFFER_SHARED_PAGE *shared = buffer_shared_find(physical);
    FILE_PAGE *page = file_page_find(physical);
    if (shared) {
        BOOL mapped;

        if (shared->aliases == UINT32_MAX) return EAGAIN;
        shared->pins++;
        mapped = cow_map(child,va,physical,protection,TRUE);
        shared->pins--;
        if (!mapped) return ENSMEM;
        shared->aliases++;
        return E_OK;
    }
    if (page) {
        if (page->references == ~(ULONG)0 || file_page_refs == ~(ULONG)0) return EAGAIN;
        if (!cow_map(child, va, physical, protection & ~ASPACE_PROT_WRITE, TRUE)) return ENSMEM;
        page->references++; file_page_refs++;
        return E_OK;
    }
#else
    UNUSED(child); UNUSED(va); UNUSED(physical); UNUSED(protection);
#endif
    return 1;
}
#include "aspace_cow.h"
struct clone_walk { ASPACE *source, *child; LONG error; };
static void clone_leaf(VADDR va, PADDR physical, UWORD flags, void *argument)
{
    struct clone_walk *walk = argument;
    UWORD protection, ignored;
    PADDR page;
    if (walk->error) return;
    if (!aspace_hw_lookup(walk->source->root, va, &page, &protection, &ignored)) {
        walk->error = EIMBA; return;
    }
    walk->error = cow_clone_leaf(walk->source, walk->child, va, physical, protection,
                                (flags & ASPACE_LEAF_OWNED) != 0, TRUE);
}
LONG aspace_clone(ASPACE *source, ASPACE **out)
{
    struct clone_walk walk;
    if (!source || !out || *out) return EINVAL;
    if (!kaspace_cow_change(source, 0, USER_VA_LIMIT)) return EACCDN;
    if (clone_injected()) return ENSMEM;
    walk.child = aspace_create();
    if (!walk.child) return ENSMEM;
    walk.child->clone_building = TRUE;
    walk.source = source; walk.error = E_OK;
    aspace_hw_walk(source->root, clone_leaf, &walk);
    if (walk.error) {
        aspace_destroy(walk.child); cow_finish_source(source, FALSE);
        return walk.error;
    }
    cow_finish_source(source, TRUE);
    aspace_hw_code_changed();
    walk.child->clone_building = FALSE;
    *out = walk.child;
    return E_OK;
}
#endif

#endif /* CONF_WITH_USER_ASPACE */

#if CONF_WITH_SHARED_VM_PEXEC && CONF_WITH_PRIVATE_CLONE_TEST
#include "shared_pexec_test.h"
void aspace_shared_snapshot(const ASPACE *as,SHARED_PEXEC_SNAPSHOT *out)
{
    ULONG i;
    out->count[SP_TABLE_PAGES]+=aspace_table_pages(as);
    out->count[SP_PRIVATE_PAGES]+=aspace_private_pages(as);
    out->count[SP_MAP_PINS]+=as->npins;
    for(i=0;i<as->npins;i++) {
        out->count[SP_MAP_PIN_BYTES]+=as->pins[i].bytes;
        if(as->pins[i].retired) out->count[SP_RETIRED_PINS]++;
    }
    if(as->pages) out->count[SP_VECTOR_BLOCKS]++;
    if(as->pins) out->count[SP_VECTOR_BLOCKS]++;
    out->count[SP_VECTOR_BYTES]+=(uint64_t)as->capacity*sizeof(*as->pages)+
                                (uint64_t)as->pin_capacity*sizeof(*as->pins);
}
#endif
