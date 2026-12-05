/* Synchronous physical-page reclaim providers. GPL-2.0-or-later. */
#include "emutos.h"
#include "biosext.h"
#include "page_reclaim.h"
#include "kowner.h"
#include "procmem.h"
#include "string.h"

static PAGE_RECLAIM_SOURCE *sources;
static BOOL reclaiming;
static ULONG last_pass;

void page_reclaim_register(PAGE_RECLAIM_SOURCE *source)
{
    source->next = sources;
    sources = source;
}

BOOL page_reclaim(ULONG *pass)
{
    PAGE_RECLAIM_SOURCE *source;
    BOOL released = FALSE;

    if (reclaiming || kowner_locked())
        return FALSE;
    if (!*pass) {
        if (!++last_pass) ++last_pass;
        *pass = last_pass;
    }
    reclaiming = TRUE;
    for (source = sources; source && !released; source = source->next)
        released = source->release(*pass);
    reclaiming = FALSE;
    return released;
}

#if ARCH_X86_64
#include "arch/x86_64/pgtable.h"
#include "machine/pc-x86_64/pmem.h"
#include "machine/pc-x86_64/pc_x86_64_memory.h"

PADDR buffer_page_alloc(void)
{
    if (!buffer_make_room(ASPACE_FAULT_RESERVE + ASPACE_FAULT_COST + USER_PAGE_SIZE))
        return BUFFER_PAGE_NONE;
    return x86_64_pmem_try_alloc_pages(1, 0);
}
void buffer_page_free(PADDR phys) { x86_64_pmem_free_pages(phys, 1); }
UBYTE *buffer_page_data(PADDR phys) { return (UBYTE *)(uintptr_t)(X86_64_PHYS_MAP_BASE + phys); }
UQUAD buffer_free_bytes(void) { return pmem_free_bytes(); }
UQUAD buffer_managed_bytes(void) { return pmem_managed_bytes(); }
#else
#include "pmem32.h"

PADDR buffer_page_alloc(void)
{
    if (!buffer_make_room(PMEM32_FAULT_RESERVE + PMEM32_FAULT_COST + USER_PAGE_SIZE))
        return BUFFER_PAGE_NONE;
    return pmem32_alloc(1, 1);
}
void buffer_page_free(PADDR phys) { pmem32_free(phys, 1); }
UBYTE *buffer_page_data(PADDR phys) { return pmem32_virt(phys); }
UQUAD buffer_free_bytes(void) { return pmem32_free_bytes(); }
UQUAD buffer_managed_bytes(void) { return pmem32_managed_bytes(); }
#endif

BOOL buffer_make_room(UQUAD bytes)
{
    ULONG pass = 0;

    while (buffer_free_bytes() < bytes)
        if (!page_reclaim(&pass)) return FALSE;
    return TRUE;
}

#define SHARED_BUCKETS 256
static BUFFER_SHARED_PAGE *shared_pages[SHARED_BUCKETS];
static BUFFER_SHARED_PAGE zero_page;
static BOOL zero_page_live;

static unsigned shared_bucket(PADDR physical)
{
    return (physical / USER_PAGE_SIZE) % SHARED_BUCKETS;
}

void buffer_shared_register(BUFFER_SHARED_PAGE *page, PADDR physical)
{
    BUFFER_SHARED_PAGE **bucket = &shared_pages[shared_bucket(physical)];

    *page = (BUFFER_SHARED_PAGE){ .next = *bucket, .physical = physical };
    *bucket = page;
}

void buffer_shared_unregister(BUFFER_SHARED_PAGE *page)
{
    BUFFER_SHARED_PAGE **link = &shared_pages[shared_bucket(page->physical)];

    if (page->aliases || page->pins) panic("shared buffer still in use");
    while (*link != page) link = &(*link)->next;
    *link = page->next;
}

BUFFER_SHARED_PAGE *buffer_shared_find(PADDR physical)
{
    BUFFER_SHARED_PAGE *page;

    for (page = shared_pages[shared_bucket(physical)]; page; page = page->next)
        if (page->physical == physical)
            return page;
    return NULL;
}

PADDR buffer_zero_page(void)
{
    PADDR physical;

    if (zero_page_live)
        return zero_page.physical;
    physical = buffer_page_alloc();
    if (physical != BUFFER_PAGE_NONE) {
        memset(buffer_page_data(physical),0,USER_PAGE_SIZE);
        buffer_shared_register(&zero_page,physical);
        zero_page_live = TRUE;
    }
    return physical;
}

BOOL buffer_is_zero_page(PADDR physical)
{
    return zero_page_live && physical == zero_page.physical;
}

BOOL buffer_shared_unmap(PADDR physical)
{
    BUFFER_SHARED_PAGE *page = buffer_shared_find(physical);

    if (!page) return FALSE;
    if (!page->aliases) panic("missing shared file page reference");
    page->aliases--;
    return TRUE;
}

BUFFER_SHARED_PAGE *buffer_zero_record(void)
{
    return zero_page_live ? &zero_page : NULL;
}
