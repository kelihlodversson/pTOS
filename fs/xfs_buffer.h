/* Variable-sized buffers owned by a filesystem or block cache. GPL-2.0-or-later. */
#ifndef XFS_BUFFER_H
#define XFS_BUFFER_H

#include "kheap.h"
#if !CONF_WITH_KHEAP
#include "mem.h"
#endif

static inline void *xfs_buffer_alloc(unsigned long bytes)
{
    if (!bytes || bytes > INT32_MAX)
        return NULL;
#if CONF_WITH_KHEAP
    return kalloc((ULONG)bytes);
#else
    {
        void *buffer = xmxalloc((long)bytes, MX_PREFTTRAM);
        if (buffer)
            set_owner(buffer, NULL);
        return buffer;
    }
#endif
}

static inline void xfs_buffer_free(void *buffer)
{
    if (!buffer)
        return;
#if CONF_WITH_KHEAP
    kfree(buffer);
#else
    xmfree(buffer);
#endif
}
#endif
