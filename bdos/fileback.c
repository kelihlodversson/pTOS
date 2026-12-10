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
#include "xfs.h"

struct file_backing {
    struct file_backing *next;
    OFD *file;
    XFS_FILE *description;
    const void *identity;
    const struct ptos_xfs_extensions *provider;
    UQUAD generation;
    ULONG references, size;
    BOOL current, shared, versioned;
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
            if (!b->file) {
                /* Detach before final close: a provider callback may reap again. */
                *link = b->next;
#if CONF_WITH_MMAP
                if (b->shared) xfs_shared_hold(b->description,FALSE);
#endif
                rc = xfs_close_file(b->description);
                kfree(b);
                if (rc < 0) return rc;
                link = &backings;
                continue;
            }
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

/* Private backings with an identity are shared by cached reference. Keep
 * versioned images in a separate cache generation from ordinary mappings,
 * which can populate file pages without checking for a mutation. */
static LONG fileback_from_description(XFS_FILE *description, BOOL shared,
                                      BOOL write, BOOL versioned, FILE_BACKING **out)
{
    FILE_BACKING *b, *cached;
    LONG rc;

    *out = NULL;
#if CONF_WITH_MMAP
    if (shared && !xfs_shared_supported(description)) return EOPNOTSUPP;
    if (shared && write && !xfs_shared_writable(description)) return EACCDN;
#else
    (void)write;
    if (shared) return EOPNOTSUPP;
#endif
    if (!xfs_hold_file(description)) return EAGAIN;
    b = kalloc(sizeof(*b));
    if (!b) {
        xfs_close_file(description);
        return ENSMEM;
    }
    memset(b, 0, sizeof(*b));
    b->description = description;
    b->versioned = versioned;
    if (versioned)
        xfs_backing_key(description, &b->identity, &b->generation);
    rc = DISK_CALL(xfs_backing_size(description, &b->size));
    if (rc == E_OK && versioned && !fileback_current(b))
        rc = EREADF;
    if (rc < 0) {
        xfs_close_file(description);
        kfree(b);
        return rc;
    }
    b->provider = description->extensions;
    if (!versioned)
        xfs_backing_key(description, &b->identity, &b->generation);
    if (shared && !b->identity) {
        xfs_close_file(description);
        kfree(b);
        return EOPNOTSUPP;
    }
    for (cached = backings; !shared && b->identity && b->generation != ~(UQUAD)0 && cached;
         cached = cached->next) {
        if (cached->file || cached->shared || !cached->references || cached->provider != b->provider ||
            cached->identity != b->identity || cached->generation != b->generation ||
            cached->versioned != versioned || (versioned && cached->size != b->size))
            continue;
        rc = fileback_try_hold(cached) ? E_OK : EAGAIN;
        xfs_close_file(description);
        kfree(b);
        if (rc == E_OK)
            *out = cached;
        return rc;
    }
    b->references = 1;
    b->shared = shared;
#if CONF_WITH_MMAP
    if (shared) xfs_shared_hold(description,TRUE);
#endif
    b->next = backings;
    backings = b;
    *out = b;
    return E_OK;
}

LONG fileback_get_image(XFS_FILE *description, FILE_BACKING **out)
{
    fileback_reap();
    return fileback_from_description(description, FALSE, FALSE, TRUE, out);
}

static LONG fileback_open(LONG handle, BOOL shared, BOOL write, FILE_BACKING **out)
{
    FILE_BACKING *b;
    OFD *fd;
    FS_HANDLE opened;
    *out = NULL;
    fileback_reap();
    if (handle < 0 || handle >= NUMHANDLES) return EIHNDL;
    if (fs_handle_lookup(handle, &opened) != E_OK || opened.bios) return EIHNDL;
    if (opened.slot->f_xfs)
        return fileback_from_description(opened.slot->f_xfs, shared, write, FALSE, out);
    if (shared) return EOPNOTSUPP;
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
    memset(b, 0, sizeof(*b));
    b->file = fd; b->references = 1; b->size = fd->o_dfd->o_fileln; b->current = TRUE;
    b->next = backings; backings = b; *out = b;
    return E_OK;
}
LONG fileback_get(LONG handle, FILE_BACKING **out)
{
    return fileback_open(handle,FALSE,FALSE,out);
}

static LONG fileback_read_limit(const FILE_BACKING *b, ULONG *size)
{
#if CONF_WITH_MMAP
    if (b->description && xfs_shared_supported(b->description))
        return xfs_backing_size(b->description,size);
#endif
    *size = b->size;
    return E_OK;
}

#if CONF_WITH_MMAP
LONG fileback_get_shared(LONG handle, BOOL write, FILE_BACKING **out)
{
    return fileback_open(handle,TRUE,write,out);
}

BOOL fileback_is_shared(const FILE_BACKING *b) { return b && b->shared; }

BOOL fileback_shared_writable(const FILE_BACKING *b)
{
    return b->shared && xfs_shared_writable(b->description);
}

LONG fileback_shared_page(FILE_BACKING *b, ULONG offset, BOOL write, PADDR *physical)
{
    return xfs_shared_page(b->description,offset,write,physical);
}

BOOL fileback_hole(FILE_BACKING *b, ULONG offset, ULONG length)
{
    /* A versioned page must be read with both version checks, even for holes. */
    return !b->versioned && b->description && xfs_backing_hole(b->description,offset,length);
}

const void *fileback_identity(const FILE_BACKING *b) { return b->identity; }

BOOL fileback_matches(const FILE_BACKING *b, const void *identity)
{
    return b && b->identity == identity;
}

BOOL fileback_in_live_range(const FILE_BACKING *b, ULONG offset)
{
    ULONG size;

    return fileback_read_limit(b,&size) == E_OK && offset < size;
}
#endif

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

void fileback_put_page(FILE_BACKING *b)
{
    /* A mapping still owns the file during page revocation. Avoid running
     * unrelated deferred disk closes inside the revocation transaction. */
    if (b->references > 1) b->references--;
    else fileback_put(b);
}
ULONG fileback_size(const FILE_BACKING *b) { return b->size; }

BOOL fileback_current(const FILE_BACKING *b)
{
    const void *identity;
    UQUAD generation;

    if (b->file)
        return b->current;
    if (!b->description)
        return TRUE;
    xfs_backing_key(b->description, &identity, &generation);
    if (!identity || generation == ~(UQUAD)0)
        return FALSE;
    return identity == b->identity && generation == b->generation;
}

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

static LONG fileback_transfer(FILE_BACKING *b, ULONG offset, void *buffer, LONG size)
{
#if CONF_WITH_X86_64_MEMTEST
    if (b == read_failure)
        return EREADF;
#endif
    if (!b->file)
        return xfs_read_at(b->description, offset, buffer, size);
    return fat_read_at(b->file, offset, buffer, size);
}

LONG fileback_read_image(FILE_BACKING *b, ULONG offset, void *buffer, ULONG size)
{
    LONG rc;

    if (!b->versioned || offset > b->size || size > b->size - offset ||
        size > INT32_MAX || !fileback_current(b))
        return EREADF;
    rc = DISK_CALL(fileback_transfer(b, offset, buffer, (LONG)size));
    if (rc < 0)
        return rc;
    return rc == (LONG)size && fileback_current(b) ? E_OK : EREADF;
}

LONG fileback_read(FILE_BACKING *b, ULONG offset, void *buffer, ULONG size)
{
    ULONG limit, count;
    LONG rc;

    if (b->versioned)
        return fileback_read_image(b, offset, buffer, size);
    if (size > INT32_MAX || fileback_read_limit(b,&limit) < 0 || offset >= limit)
        return EREADF;
    count = limit - offset < size ? limit - offset : size;
    rc = DISK_CALL(fileback_transfer(b, offset, buffer, (LONG)count));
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
