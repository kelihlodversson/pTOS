/* Synchronous physical-page reclaim providers. GPL-2.0-or-later. */
#ifndef PTOS_PAGE_RECLAIM_H
#define PTOS_PAGE_RECLAIM_H

#include "config.h"
#include "portab.h"

typedef struct page_reclaim_source {
    struct page_reclaim_source *next;
    BOOL (*release)(ULONG pass, BOOL revoke_mapped);
} PAGE_RECLAIM_SOURCE;

/* Register once for the lifetime of the kernel. A release must free memory
 * without sleeping or allocating. Return TRUE only when memory was freed.
 * The pass identifies retries of the same allocation. Shared translations
 * may only be removed when revoke_mapped is TRUE. */
void page_reclaim_register(PAGE_RECLAIM_SOURCE *source);
#if CONF_WITH_USER_ASPACE
#include <aspace_types.h>
#define BUFFER_PAGE_NONE ((PADDR)~(PADDR)0)
/* Start each allocation with a pass of zero. Reuse it for each retry. */
BOOL page_reclaim(ULONG *pass);
/* Only checked file-data writes allow reclaim to revoke mapped aliases. */
PADDR buffer_page_alloc(BOOL revoke_mapped);
void buffer_page_free(PADDR physical);
UBYTE *buffer_page_data(PADDR physical);
UQUAD buffer_free_bytes(void);
UQUAD buffer_managed_bytes(void);
BOOL buffer_make_room(UQUAD bytes);

/* VM leaves keep file-owned pages visible until they have been revoked.
 * Registered pages stay owned by their provider, even with no translations. */
typedef struct buffer_shared_page {
    struct buffer_shared_page *next;
    PADDR physical;
    ULONG aliases, pins;
#if CONF_WITH_CDIS_SURFACES
    BOOL *changed;              /* optional owner invalidation, separate from file writeback */
#endif
} BUFFER_SHARED_PAGE;

void buffer_shared_register(BUFFER_SHARED_PAGE *page, PADDR physical);
void buffer_shared_unregister(BUFFER_SHARED_PAGE *page);
BUFFER_SHARED_PAGE *buffer_shared_find(PADDR physical);
BOOL buffer_shared_unmap(PADDR physical);
#if CONF_WITH_CDIS_SURFACES
void buffer_shared_written(PADDR physical);
#endif
PADDR buffer_zero_page(void);
/* NULL before the immutable zero page has been allocated. */
BUFFER_SHARED_PAGE *buffer_zero_record(void);
BOOL buffer_is_zero_page(PADDR physical);
#else
static inline BOOL page_reclaim(ULONG *pass) { (void)pass; return FALSE; }
#endif

#endif
