/*
 * Retained regular-file backing for image and private mapping reads.
 * Copyright (C) 2026 The pTOS development team.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "emutos.h"
#include "string.h"
#include "fs.h"
#include "gemerror.h"
#include "kheap.h"
#include "fileback.h"
#if CONF_WITH_XFS
#include "xfs.h"
#endif

struct file_backing {
    struct file_backing *next;
    OFD *file;
#if CONF_WITH_XFS
    FS_FILE_REFERENCE pin;
    const void *identity;
    const struct ptos_xfs_extensions *provider;
    UQUAD generation;
#endif
    ULONG references, size;
    BOOL current;
};
static FILE_BACKING *backings;
#if CONF_WITH_X86_64_MEMTEST
static FILE_BACKING *read_failure;
void fileback_test_fail_reads(FILE_BACKING *backing)
{
    read_failure = backing;
}
#endif
#if CONF_WITH_PRIVATE_CLONE_TEST
ULONG fileback_test_count(BOOL references)
{
    const FILE_BACKING *backing;
    ULONG count=0;
    for (backing=backings;backing;backing=backing->next) count+=references?backing->references:1;
    return count;
}
ULONG fileback_test_orphan_ofd_refs(void)
{
    const FILE_BACKING *backing,*earlier;
    ULONG count=0;
    int i;
    for (backing=backings;backing;backing=backing->next) {
        if (!backing->file) continue;
        for (earlier=backings;earlier!=backing;earlier=earlier->next)
            if (earlier->file==backing->file) break;
        if (earlier!=backing) continue;
        for (i=0;i<OPNFILES;i++) if (sft[i].f_use && sft[i].f_ofd==backing->file) break;
        if (i==OPNFILES) count+=backing->file->o_refs;
    }
    return count;
}
#endif

/* A failed final close retains its OFD pin for retry. Allocation must finish
 * this work before scanning a FAT which may already contain a cleared entry.
 * Let disk errors reach the caller's handler so allocation cannot continue. */
LONG fileback_barrier(void)
{
    FILE_BACKING **link = &backings, *b;
    LONG rc;
    while ((b = *link)) {
        if (!b->references) {
#if CONF_WITH_XFS
            if (!b->file) {
                /* Detach before final close: a provider callback may reap again. */
                *link = b->next;
                rc = fs_reference_unpin(&b->pin);
                kfree(b);
                if (rc < 0) return rc;
                link = &backings;
                continue;
            }
#endif
            rc = ofd_put(b->file);
            if (rc < 0) return rc;
            *link = b->next;
            kfree(b);
        } else link = &b->next;
    }
    return E_OK;
}

void fileback_reap(void)
{
    (void)DISK_CALL(fileback_barrier());
}

LONG fileback_get(LONG handle, FILE_BACKING **out)
{
    FILE_BACKING *b;
    OFD *fd;
    FS_HANDLE opened;
    *out = NULL;
    fileback_reap();
    if (handle < 0 || handle >= NUMHANDLES) return EIHNDL;
    if (fs_handle_lookup(handle, &opened) != E_OK || opened.bios) return EIHNDL;
#if CONF_WITH_XFS
    if (opened.slot->f_xfs) {
        FS_HANDLE retained;
        FILE_BACKING *cached;
        LONG rc;
        b = kalloc(sizeof(*b));
        if (!b) return ENSMEM;
        memset(b, 0, sizeof(*b));
        rc = fs_reference_pin(&opened, &b->pin);
        if (!rc) rc = fs_reference_lookup(&b->pin, &retained);
        if (!rc) rc = DISK_CALL(xfs_backing_size(retained.slot->f_xfs, &b->size));
        if (!rc) rc = fs_reference_lookup(&b->pin, &retained);
        if (rc) {
            if (b->pin.owned) fs_reference_unpin(&b->pin);
            kfree(b);
            return rc;
        }
        b->provider = retained.slot->f_xfs->extensions;
        xfs_backing_key(retained.slot->f_xfs, &b->identity, &b->generation);
        for (cached = backings; b->identity && cached; cached = cached->next) {
            if (cached->file || !cached->references || cached->provider != b->provider ||
                cached->identity != b->identity || cached->generation != b->generation)
                continue;
            rc = fileback_try_hold(cached) ? E_OK : EAGAIN;
            fs_reference_unpin(&b->pin);
            kfree(b);
            if (rc == E_OK)
                *out = cached;
            return rc;
        }
        b->references = 1;
        b->next = backings;
        backings = b;
        *out = b;
        return E_OK;
    }
#endif
    fd = opened.slot->f_ofd;
    if ((fd->o_mod & MODE_FAC) == WO_MODE || (fd->o_dfd->o_flag & (O_MEDIA_LOST | O_CLOSING))) return EACCDN;
    if (fd->o_dfd->o_fileln < 0) return EOPNOTSUPP;
    for (b = backings; b; b = b->next)
        if (b->references && b->current && b->file && b->file->o_dfd == fd->o_dfd) {
            if (!fileback_try_hold(b)) return EAGAIN;
            *out = b; return E_OK;
        }
    b = kalloc(sizeof(*b));
    if (!b) return ENSMEM;
    if (!ofd_hold(fd)) { kfree(b); return EACCDN; }
    b->file = fd; b->references = 1; b->size = fd->o_dfd->o_fileln; b->current = TRUE;
    b->next = backings; backings = b; *out = b;
    return E_OK;
}
void fileback_hold(FILE_BACKING *b) { if (b) b->references++; }
BOOL fileback_try_hold(FILE_BACKING *b)
{
    if (!b || b->references == ~(ULONG)0) return FALSE;
    b->references++;
    return TRUE;
}
void fileback_put(FILE_BACKING *b)
{
    if (!b) return;
    if (!--b->references) b->current = FALSE;
    fileback_reap();
}
ULONG fileback_size(const FILE_BACKING *b) { return b->size; }

/* A mutation starts a new cache generation. Existing MAP_PRIVATE views need
 * not reflect subsequent writes; they never write modifications to the file. */
void fileback_changed(void *dfd)
{
    FILE_BACKING *b;
    for (b = backings; b; b = b->next)
        if (b->file && b->file->o_dfd == dfd) b->current = FALSE;
}
/* FAT seeks update an OFD cursor. Use a private cursor on its retained
 * DFD, including on disk-error unwinds. */
static LONG fat_read_at(OFD *file, ULONG offset, void *buffer, LONG count)
{
    OFD cursor = *file;
    LONG rc;

    if (cursor.o_dfd->o_flag & (O_MEDIA_LOST | O_CLOSING))
        return EREADF;
    rc = ixlseek(&cursor, (LONG)offset);
    return rc < 0 ? rc : ixread(&cursor, count, buffer);
}

LONG fileback_read_at(FILE_BACKING *b, ULONG offset, void *buffer, LONG size)
{
#if CONF_WITH_X86_64_MEMTEST
    if (b == read_failure)
        return EREADF;
#endif
    if (size < 0 || offset > b->size)
        return ERANGE;
    if ((ULONG)size > b->size - offset)
        size = (LONG)(b->size - offset);
#if CONF_WITH_XFS
    if (!b->file) {
        FS_HANDLE handle;
        LONG rc = fs_reference_lookup(&b->pin, &handle);
        if (rc < 0) return rc;
        return xfs_read_at(handle.slot->f_xfs, offset, buffer, size);
    }
#endif
    return fat_read_at(b->file, offset, buffer, size);
}

LONG fileback_read(FILE_BACKING *b, ULONG offset, void *buffer, ULONG size)
{
    ULONG count;
    LONG rc;

    if (offset >= b->size || size > INT32_MAX) return EREADF;
    count = b->size - offset < size ? b->size - offset : size;
    rc = DISK_CALL(fileback_read_at(b, offset, buffer, (LONG)count));
    if (rc != (LONG)count) return EREADF;
    memset((UBYTE *)buffer + count, 0, size - count);
    return E_OK;
}

#if CONF_WITH_SHARED_VM_PEXEC && CONF_WITH_PRIVATE_CLONE_TEST
#include "shared_pexec_test.h"
void fileback_shared_snapshot(SHARED_PEXEC_SNAPSHOT *out)
{
    const FILE_BACKING *b;
    for(b=backings;b;b=b->next) {
        out->count[SP_FILE_BACKINGS]++;out->count[SP_BACKING_REFS]+=b->references;
        if(!b->references) out->count[SP_BACKING_PENDING]++;
    }
}
#endif
