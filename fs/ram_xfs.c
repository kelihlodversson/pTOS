/* Volatile regular files and directories for the volume directory.
 * Copyright (C) 2026 The pTOS development team. GPL-2.0-or-later. */
#include "emutos.h"
#include "bdosstub.h"
#include "ram_xfs.h"
#include "fpipe.h"
#include "fs.h"
#include "gemerror.h"
#include "kproc.h"
#include "pathconf.h"
#include "page_reclaim.h"
#include "procmem.h"
#include "string.h"
#include "time.h"
#include "volumefs_internal.h"
#include "vfat_name.h"
#include "vfs_encoding.h"
#include "vfs_path.h"
#include "xfs.h"
#include "xfs_buffer.h"
#if CONF_WITH_MMAP
#include "kaspace.h"
#endif

#define RAM_NAME_MAX 255
#define RAM_BLOCK_BYTES 512UL
#define RAM_PAGE_BYTES USER_PAGE_SIZE
#define RAM_BLOCKS_PER_PAGE (RAM_PAGE_BYTES / RAM_BLOCK_BYTES)

typedef struct ram_page {
    struct ram_page *next;
    BUFFER_SHARED_PAGE shared;
#if CONF_WITH_MMAP
    struct ram_page *dirty_next, **dirty_link;
    struct ram_node *owner;
#endif
    ULONG index;
} RAM_PAGE;

typedef struct ram_node {
    struct ram_node *parent, *children, *next;
    FILEPTR *opens;
    RAM_PAGE *pages, *page_hint;
    struct ram_node *older, *newer;
    UQUAD generation;
    ULONG id, refs, length, resident, shared_maps;
    UWORD mode, uid, gid, attr, time, date;
    BOOL linked, cache, writing;
#if CONF_WITH_CDIS_SURFACES
    const void *fixed_type;
    ULONG content_revision;
    BOOL changed;
#endif
    char name[RAM_NAME_MAX + 1];
} RAM_NODE;

static FILESYS ram_filesys;
static struct ptos_xfs_mount ram_mount;
static VOLUMEFS_REGISTRATION ram_volume;
static RAM_NODE ram_root_node;
static PTOS_FS_DEFAULTS ram_defaults;
static ULONG next_id;
static RAM_NODE *oldest_cache, *newest_cache;
static ULONG reclaim_pass;
static RAM_NODE *next_cache_candidate;
#if CONF_WITH_MMAP
static RAM_PAGE *mapped_pages, *next_mapped_candidate;
static BOOL reclaim_zero_page(BOOL revoke_mapped);
#endif

/* XFS enters these resident callbacks cooperatively. Changes to the tree,
 * open list and file bytes complete without a scheduler or disk callback. */
static RAM_NODE *ram_node(const fcookie *cookie)
{
    return (RAM_NODE *)(uintptr_t)cookie->index;
}

static BOOL is_directory(const RAM_NODE *node)
{
    return (node->mode & XFS_IFMT) == XFS_IFDIR;
}

static long retain_cookie(RAM_NODE *node, fcookie *cookie)
{
    if (node->refs == UINT32_MAX) return ENSMEM;
    node->refs++;
    *cookie = (fcookie){ &ram_filesys, VOLUMEFS_DRIVE, 0, (long)(uintptr_t)node };
    return E_OK;
}

static void free_pages(RAM_PAGE *page)
{
    while (page) {
        RAM_PAGE *next = page->next;

#if CONF_WITH_MMAP
        if (page->dirty_link) {
            if (next_mapped_candidate == page) next_mapped_candidate = page->dirty_next;
            *page->dirty_link = page->dirty_next;
            if (page->dirty_next) page->dirty_next->dirty_link = page->dirty_link;
            buffer_shared_unregister(&page->shared);
        }
#endif
        buffer_page_free(page->shared.physical);
        xfs_buffer_free(page);
        page = next;
    }
}

static void cache_detach(RAM_NODE *node)
{
    if (!node->cache) return;
    if (next_cache_candidate == node) next_cache_candidate = node->newer;
    if (node->older) node->older->newer = node->newer;
    else oldest_cache = node->newer;
    if (node->newer) node->newer->older = node->older;
    else newest_cache = node->older;
    node->newer = node->older = NULL;
    node->cache = FALSE;
}

static void cache_touch(RAM_NODE *node)
{
    cache_detach(node);
    node->older = newest_cache;
    if (newest_cache) newest_cache->newer = node;
    else oldest_cache = node;
    newest_cache = node;
    node->cache = TRUE;
}

static void release_node(RAM_NODE *node)
{
    while (!--node->refs) {
        RAM_NODE *parent = node->parent;

        cache_detach(node);
        free_pages(node->pages);
        xfs_buffer_free(node);
        node = parent;
    }
}

static long _cdecl ram_release(fcookie *cookie)
{
    release_node(ram_node(cookie));
    return E_OK;
}

static long _cdecl ram_duplicate(fcookie *out, fcookie *source)
{
    return retain_cookie(ram_node(source),out);
}

static long _cdecl ram_root(int drive, fcookie *out)
{
    return drive == VOLUMEFS_DRIVE ? retain_cookie(&ram_root_node,out) : EDRIVE;
}

static RAM_NODE **find_child(RAM_NODE *dir, const char *name)
{
    RAM_NODE **link = &dir->children;

    while (*link && !vfat_equal((*link)->name,name)) link = &(*link)->next;
    return link;
}

static long _cdecl ram_lookup(fcookie *cookie, const char *name, fcookie *out)
{
    RAM_NODE *dir = ram_node(cookie), *node;

    if (!is_directory(dir)) return EPTHNF;
    if (!strcmp(name,".")) return retain_cookie(dir,out);
    if (!strcmp(name,"..")) return retain_cookie(dir->parent ? dir->parent : dir,out);
    node = *find_child(dir,name);
    return node ? retain_cookie(node,out) : EFILNF;
}

static long valid_name(const char *name)
{
    size_t size = strlen(name), i;

    if (size > RAM_NAME_MAX) return ERANGE;
    if (!size || !strcmp(name,".") || !strcmp(name,"..") || !vfs_valid_utf8((const UBYTE *)name,size))
        return EINVAL;
    for (i = 0; i < size; i++)
        if ((UBYTE)name[i] < ' ' || strchr("\"*/:<>?\\|",name[i])) return EINVAL;
    return E_OK;
}

static void ram_timestamp(RAM_NODE *node)
{
    node->time = (UWORD)xgettime();
    node->date = (UWORD)xgetdate();
}

static long create_node(fcookie *cookie, const char *name, UWORD mode, UWORD attr, fcookie *out)
{
    RAM_NODE *dir = ram_node(cookie), *node;
    long result = valid_name(name);
    KPROC_CREDENTIALS credentials = {0};

    if (result) return result;
    if (!dir->linked || !is_directory(dir)) return EPTHNF;
    if (dir->attr & FA_RO) return EACCDN;
    if (*find_child(dir,name)) return EEXIST;
    if (next_id > INT32_MAX) return ENOSPC;
    if (dir->refs == UINT32_MAX) return ENSMEM;
    node = xfs_buffer_alloc(sizeof(*node));
    if (!node) return ENSMEM;
    (void)kproc_credentials(run, &credentials);
    if ((dir->mode & 02000) && (mode & XFS_IFMT) == XFS_IFDIR)
        mode |= 02000;
    *node = (RAM_NODE){ .parent = dir, .next = dir->children, .id = next_id++,
                        .refs = 1, .mode = mode, .attr = attr, .linked = TRUE,
                        .uid = credentials.user.effective,
                        .gid = (dir->mode & 02000) ? dir->gid : credentials.group.effective };
    strcpy(node->name,name);
    ram_timestamp(node);
    dir->refs++;
    dir->children = node;
    return out ? retain_cookie(node,out) : E_OK;
}

static long _cdecl ram_create(fcookie *dir, const char *name, unsigned mode, int attr, fcookie *out)
{
    return create_node(dir,name,mode,attr & FA_NORM,out);
}

static long _cdecl ram_mkdir(fcookie *dir, const char *name, unsigned mode)
{
    return create_node(dir,name,XFS_IFDIR | (mode & 03777),FA_SUBDIR,NULL);
}

static void unlink_node(RAM_NODE **slot)
{
    RAM_NODE *node = *slot;

    *slot = node->next;
    node->linked = FALSE;
    release_node(node);
}

static BOOL cache_reclaimable(const RAM_NODE *node)
{
    /* The namespace owns exactly one reference. Descriptions (including
     * those retained by VM) and lookups hold separate cookies. */
    return node->linked && node->refs == 1;
}

static BOOL ram_reclaim(ULONG pass, BOOL revoke_mapped)
{
    RAM_NODE *node;

    if (reclaim_pass != pass) {
        reclaim_pass = pass;
        next_cache_candidate = oldest_cache;
#if CONF_WITH_MMAP
        next_mapped_candidate = mapped_pages;
#endif
    }
#if CONF_WITH_MMAP
    if (reclaim_zero_page(revoke_mapped)) return TRUE;
#else
    (void)revoke_mapped;
#endif
    while ((node = next_cache_candidate) != NULL) {
        RAM_NODE **slot;

        next_cache_candidate = node->newer;
        if (!cache_reclaimable(node)) continue;
        for (slot = &node->parent->children; *slot != node; slot = &(*slot)->next)
            ;
        unlink_node(slot);
        return TRUE;
    }
    return FALSE;
}

static PAGE_RECLAIM_SOURCE ram_reclaim_source;

static long remove_node(fcookie *cookie, const char *name, BOOL directory)
{
    RAM_NODE *dir = ram_node(cookie), **slot = find_child(dir,name), *node = *slot;

    if (!node) return directory ? EPTHNF : EFILNF;
    if (((dir->attr | node->attr) & FA_RO) ||
        directory != is_directory(node)) return EACCDN;
    if (node->children) return ENOTEMPTY;
    unlink_node(slot);
    return E_OK;
}

static long _cdecl ram_remove(fcookie *dir, const char *name)
{
    return remove_node(dir,name,FALSE);
}

static long _cdecl ram_rmdir(fcookie *dir, const char *name)
{
    return remove_node(dir,name,TRUE);
}

static long _cdecl ram_rename(fcookie *old, char *old_name, fcookie *new, const char *new_name)
{
    RAM_NODE *source = ram_node(old), *target = ram_node(new);
    RAM_NODE **link = find_child(source,old_name), *node = *link, *existing, *parent;
    long result = valid_name(new_name);

    if (result) return result;
    if (!node) return EFILNF;
    if (!target->linked || !is_directory(target)) return EPTHNF;
    if ((source->attr | target->attr | node->attr) & FA_RO) return EACCDN;
    existing = *find_child(target,new_name);
    if (existing && existing != node) return EEXIST;
    for (parent = target; parent; parent = parent->parent)
        if (parent == node) return EINVAL;
    if (source != target) {
        if (target->refs == UINT32_MAX) return ENSMEM;
        *link = node->next;
        node->next = target->children;
        target->children = node;
        node->parent = target;
        target->refs++;
        release_node(source);
    }
    strcpy(node->name,new_name);
    return E_OK;
}

static long _cdecl ram_stat(fcookie *file, XATTR *attr)
{
    const RAM_NODE *node = ram_node(file);

    memset(attr,0,sizeof(*attr));
    attr->index = node->id;
    attr->mode = node->attr & FA_RO ? node->mode & ~0222 : node->mode;
    attr->uid = node->uid;
    attr->gid = node->gid;
    attr->dev = VOLUMEFS_DRIVE;
    attr->nlink = node->linked ? 1 : 0;
    attr->size = node->length;
    attr->blksize = RAM_BLOCK_BYTES;
    attr->nblocks = node->resident * RAM_BLOCKS_PER_PAGE;
    attr->attr = node->attr;
    attr->mtime = attr->atime = attr->ctime = node->time;
    attr->mdate = attr->adate = attr->cdate = node->date;
    return E_OK;
}

static long _cdecl ram_chattr(fcookie *file, int attr)
{
    RAM_NODE *node = ram_node(file);

    if (node == &ram_root_node) return EACCDN;
    node->attr = (node->attr & FA_SUBDIR) | (attr & FA_NORM);
    return E_OK;
}

static long _cdecl ram_chmode(fcookie *file, unsigned mode)
{
    RAM_NODE *node = ram_node(file);

    node->mode = (node->mode & XFS_IFMT) | (mode & 03777);
    return E_OK;
}

static long _cdecl ram_chown(fcookie *file, int uid, int gid)
{
    RAM_NODE *node = ram_node(file);

    if (node->gid != gid)
        node->mode &= ~02000;
    node->uid = uid;
    node->gid = gid;
    return E_OK;
}

static long _cdecl ram_datime(FILEPTR *file, UWORD *stamp, int write)
{
    RAM_NODE *node = ram_node(&file->fc);

    if (write) {
        if ((file->flags & MODE_FAC) == RO_MODE) return EACCDN;
        node->time = stamp[0];
        node->date = stamp[1];
    } else {
        stamp[0] = node->time;
        stamp[1] = node->date;
    }
    return E_OK;
}

static BOOL all_zero(const void *buffer, ULONG bytes)
{
    const UBYTE *data = buffer;

    while (bytes--)
        if (*data++) return FALSE;
    return TRUE;
}

static RAM_PAGE **page_slot(RAM_NODE *node, ULONG index)
{
    RAM_PAGE *hint = node->page_hint;
    RAM_PAGE **slot = hint && hint->index < index ? &hint->next : &node->pages;

    while (*slot && (*slot)->index < index) {
        node->page_hint = *slot;
        slot = &(*slot)->next;
    }
    return slot;
}

static void drop_page(RAM_NODE *node, RAM_PAGE **slot)
{
    RAM_PAGE *page = *slot;

    if (node->page_hint == page) node->page_hint = NULL;
    *slot = page->next;
    page->next = NULL;
    node->resident--;
    free_pages(page);
}

#if CONF_WITH_MMAP
static BOOL revoke_page(RAM_NODE *node, RAM_PAGE *page)
{
    ULONG offset = page->index * RAM_PAGE_BYTES;

    if (!page->shared.aliases && !page->shared.pins) return TRUE;
    return kaspace_file_revoke(node,offset,offset + RAM_PAGE_BYTES,&page->shared,NULL,0);
}

static BOOL reclaim_zero_page(BOOL revoke_mapped)
{
    RAM_PAGE *page;

    while ((page = next_mapped_candidate) != NULL) {
        RAM_NODE *node = page->owner;
        ULONG bytes = node->length - page->index * RAM_PAGE_BYTES;

        next_mapped_candidate = page->dirty_next;
        if (node->writing) continue;
        if (!revoke_mapped && (page->shared.aliases || page->shared.pins)) continue;
        if (bytes > RAM_PAGE_BYTES) bytes = RAM_PAGE_BYTES;
        if (!all_zero(buffer_page_data(page->shared.physical),bytes) || !revoke_page(node,page))
            continue;
        drop_page(node,page_slot(node,page->index));
        return TRUE;
    }
    return FALSE;
}
#endif

static RAM_PAGE *new_page(ULONG index, BOOL revoke_mapped)
{
    RAM_PAGE *page = xfs_buffer_alloc(sizeof(*page));
    PADDR physical;

    if (!page) return NULL;
    physical = buffer_page_alloc(revoke_mapped);
    if (physical == BUFFER_PAGE_NONE) {
        xfs_buffer_free(page);
        return NULL;
    }
    memset(page,0,sizeof(*page));
    page->index = index;
    page->shared.physical = physical;
    memset(buffer_page_data(physical),0,RAM_PAGE_BYTES);
    return page;
}

static void clear_eof_tail(RAM_NODE *node)
{
    ULONG index = node->length / RAM_PAGE_BYTES, tail = node->length % RAM_PAGE_BYTES;
    RAM_PAGE **slot;

    if (!tail) return;
    slot = page_slot(node,index);
    if (*slot && (*slot)->index == index)
        memset(buffer_page_data((*slot)->shared.physical) + tail,0,RAM_PAGE_BYTES - tail);
}

static LONG resize_file(RAM_NODE *node, ULONG length)
{
    if (length < node->length) {
        ULONG index = length / RAM_PAGE_BYTES, tail = length % RAM_PAGE_BYTES;
        RAM_PAGE **slot = page_slot(node,index);

#if CONF_WITH_MMAP
        if (!kaspace_file_revoke(node,length,node->length,NULL,NULL,0)) return EAGAIN;
#endif
        if (tail && *slot && (*slot)->index == index) {
            UBYTE *data = buffer_page_data((*slot)->shared.physical);

            memset(data + tail,0,RAM_PAGE_BYTES - tail);
            if (all_zero(data,tail)) drop_page(node,slot);
            else slot = &(*slot)->next;
        }
        while (*slot) drop_page(node,slot);
    } else if (length > node->length) {
        clear_eof_tail(node);
    }
    if (node->length != length) node->generation++;
    node->length = length;
    return E_OK;
}

static BOOL share_conflict(UWORD share, UWORD access)
{
    if (access == 3) access = RO_MODE; /* MiNT O_EXEC has read access. */
    return share == 0x10 || (share == 0x20 && access != RO_MODE) ||
           (share == 0x30 && access != WO_MODE);
}

static BOOL deny_share(const FILEPTR *opens, const FILEPTR *file)
{
    for (; opens; opens = opens->next)
        if (share_conflict(opens->flags & MODE_FSM,file->flags & 3) ||
            share_conflict(file->flags & MODE_FSM,opens->flags & 3)) return TRUE;
    return FALSE;
}

static long _cdecl ram_open(FILEPTR *file)
{
    RAM_NODE *node = ram_node(&file->fc);
    UWORD access = file->flags & MODE_FAC;

    if (deny_share(node->opens,file)) return EACCDN;
    if (file->flags & XFS_TRUNC) {
        LONG rc;

        if (access != WO_MODE && access != RW_MODE) return EACCDN;
        rc = resize_file(node,0);
        if (rc) return rc;
        ram_timestamp(node);
    }
    file->next = node->opens;
    node->opens = file;
    if (node->cache) cache_touch(node);
    return E_OK;
}

static long _cdecl ram_close(FILEPTR *file, int pid)
{
    FILEPTR **link = &ram_node(&file->fc)->opens;

    (void)pid;
    while (*link != file) link = &(*link)->next;
    *link = file->next;
    return E_OK;
}

static long _cdecl ram_read_at(const FILEPTR *file, ULONG offset, void *buffer, LONG bytes)
{
    RAM_NODE *node = ram_node(&file->fc);
    UBYTE *out = buffer;
    RAM_PAGE **slot;
    ULONG remaining;

    if (bytes < 0) return EINVAL;
    if (offset >= node->length || !bytes) return 0;
    remaining = node->length - offset;
    if ((ULONG)bytes > remaining) bytes = remaining;
    remaining = bytes;
    slot = page_slot(node,offset / RAM_PAGE_BYTES);
    while (remaining) {
        ULONG index = offset / RAM_PAGE_BYTES, start = offset % RAM_PAGE_BYTES;
        ULONG count = RAM_PAGE_BYTES - start;

        if (count > remaining) count = remaining;
        if (*slot && (*slot)->index == index) {
            memcpy(out,buffer_page_data((*slot)->shared.physical) + start,count);
            node->page_hint = *slot;
            slot = &(*slot)->next;
        } else memset(out,0,count);
        offset += count;
        out += count;
        remaining -= count;
    }
    return bytes;
}

static long _cdecl ram_read(FILEPTR *file, char *data, long bytes)
{
    ULONG start = (ULONG)file->pos;

#if CONF_WITH_MMAP
    RAM_NODE *node = ram_node(&file->fc);

    if (node->shared_maps && bytes > 0 && start < node->length) {
        ULONG count = node->length - start;

        if ((ULONG)bytes < count) count = bytes;
        if (kproc_file_buffer_overlaps(node, start, start + count, data, count)) {
            void *snapshot = xfs_buffer_alloc(count);
            long result;

            if (!snapshot) return ENSMEM;
            result = ram_read_at(file, start, snapshot, count);
            if (result > 0) memcpy(data, snapshot, result);
            xfs_buffer_free(snapshot);
            return result;
        }
    }
#endif
    return ram_read_at(file,start,data,(LONG)bytes);
}

static long _cdecl ram_backing_size(const FILEPTR *file, ULONG *size)
{
    *size = ram_node(&file->fc)->length;
    return E_OK;
}

static void _cdecl ram_backing_key(const FILEPTR *file, const void **identity, UQUAD *generation)
{
    const RAM_NODE *node = ram_node(&file->fc);

    *identity = node;
    *generation = node->shared_maps ? ~(UQUAD)0 : node->generation;
}

#if CONF_WITH_MMAP
static BOOL _cdecl ram_backing_hole(const FILEPTR *file, ULONG offset, ULONG length)
{
    RAM_NODE *node = ram_node(&file->fc);
    RAM_PAGE *page = *page_slot(node,offset / RAM_PAGE_BYTES);
    ULONG end = offset + length;

    if (end > node->length) end = node->length;
    return offset < end && (!page || page->index * RAM_PAGE_BYTES >= end);
}

static void _cdecl ram_shared_hold(const FILEPTR *file, BOOL hold)
{
    RAM_NODE *node = ram_node(&file->fc);

    if (hold) node->shared_maps++;
    else node->shared_maps--;
    node->generation++;
}

static long _cdecl ram_shared_page(const FILEPTR *file, ULONG offset, BOOL write, PADDR *physical)
{
    RAM_NODE *node = ram_node(&file->fc);
    ULONG index = offset / RAM_PAGE_BYTES;
    RAM_PAGE **slot, *page;

    if (offset >= node->length || offset % RAM_PAGE_BYTES) return EREADF;
    slot = page_slot(node,index);
    page = *slot;
    if (!page || page->index != index) {
        if (!write) {
            *physical = BUFFER_PAGE_NONE;
            return E_OK;
        }
        node->writing = TRUE;
        page = new_page(index,FALSE);
        node->writing = FALSE;
        if (!page) return ENSMEM;
        page->next = *slot;
        *slot = page;
        node->resident++;
    }
    if (!page->dirty_link) {
        buffer_shared_register(&page->shared,page->shared.physical);
#if CONF_WITH_CDIS_SURFACES
        if (node->fixed_type) page->shared.changed = &node->changed;
#endif
        page->owner = node;
        page->dirty_next = mapped_pages;
        page->dirty_link = &mapped_pages;
        if (mapped_pages) mapped_pages->dirty_link = &page->dirty_next;
        mapped_pages = page;
    }
    *physical = page->shared.physical;
    return E_OK;
}
#endif

static long _cdecl ram_write(FILEPTR *file, const char *data, long bytes)
{
    RAM_NODE *node = ram_node(&file->fc);
    ULONG start = (ULONG)file->pos, offset, end;
    RAM_PAGE *staged = NULL, **tail = &staged, **slot;
#if CONF_WITH_MMAP
    void *snapshot = NULL;
#endif
    const char *in;
    LONG result = ENSMEM;

    if (!bytes) return 0;
    if (start > INT32_MAX || bytes < 0 || bytes > INT32_MAX - start) return EFBIG;
    end = start + (ULONG)bytes;
#if CONF_WITH_CDIS_SURFACES
    if (node->fixed_type && end > node->length) return ERANGE;
#endif

    /* Reclaim during staging may only touch pages in other files. */
    node->writing = TRUE;
#if CONF_WITH_MMAP
    if (node->shared_maps) {
        ULONG first = start, last = end;

        /* Extending a partial final page can also clear bytes in its tail. */
        if (end > node->length) {
            ULONG tail_end = (node->length + RAM_PAGE_BYTES - 1) & ~(RAM_PAGE_BYTES - 1);

            if (first > node->length) first = node->length;
            if (last < tail_end) last = tail_end;
        }
        if (kproc_file_buffer_overlaps(node, first, last, data, bytes)) {
            snapshot = xfs_buffer_alloc(bytes);
            if (!snapshot) goto done;
            memcpy(snapshot, data, bytes);
            data = snapshot;
        }
    }
#endif
    in = data;
    slot = page_slot(node,start / RAM_PAGE_BYTES);
    for (offset = start; offset < end;) {
        ULONG index = offset / RAM_PAGE_BYTES;
        ULONG count = RAM_PAGE_BYTES - offset % RAM_PAGE_BYTES;

        if (count > end - offset) count = end - offset;
        if (*slot && (*slot)->index == index) {
            slot = &(*slot)->next;
        } else if (!all_zero(in,count)) {
            *tail = new_page(index,TRUE);
            if (!*tail) goto done;
            tail = &(*tail)->next;
        }
        offset += count;
        in += count;
    }

#if CONF_WITH_MMAP
    if (node->shared_maps) {
        BUFFER_SHARED_PAGE *zero = buffer_zero_record();
        RAM_PAGE *page;

        for (page = staged; zero && page; page = page->next) {
            ULONG at = page->index * RAM_PAGE_BYTES;

            if (!kaspace_file_revoke(node,at,at + RAM_PAGE_BYTES,zero,NULL,0)) {
                result = EAGAIN;
                goto done;
            }
        }
    }
#endif
    if (end > node->length) clear_eof_tail(node);
    slot = page_slot(node,start / RAM_PAGE_BYTES);
    for (offset = start; offset < end;) {
        ULONG index = offset / RAM_PAGE_BYTES, within = offset % RAM_PAGE_BYTES;
        ULONG count = RAM_PAGE_BYTES - within;

        if (count > end - offset) count = end - offset;
        if (staged && staged->index == index) {
            RAM_PAGE *page = staged;

            staged = page->next;
            page->next = *slot;
            *slot = page;
            node->resident++;
        }
        if (*slot && (*slot)->index == index) {
            UBYTE *out = buffer_page_data((*slot)->shared.physical);

            memcpy(out + within,data,count);
            if (all_zero(out,RAM_PAGE_BYTES)
#if CONF_WITH_MMAP
                && revoke_page(node,*slot)
#endif
               ) drop_page(node,slot);
            else {
                node->page_hint = *slot;
                slot = &(*slot)->next;
            }
        }
        offset += count;
        data += count;
    }
    if (end > node->length) node->length = end;
    node->generation++;
    ram_timestamp(node);
#if CONF_WITH_CDIS_SURFACES
    if (node->fixed_type) node->changed = TRUE;
#endif
    result = bytes;
done:
    free_pages(staged);
#if CONF_WITH_MMAP
    xfs_buffer_free(snapshot);
#endif
    node->writing = FALSE;
    return result;
}

static long _cdecl ram_seek(FILEPTR *file, long offset, int mode)
{
    QUAD position = offset;

    if (mode == 1) position += file->pos;
    if (mode == 2) position += ram_node(&file->fc)->length;
    return position >= 0 && position <= INT32_MAX ? (long)position : E_SEEK;
}

static long _cdecl ram_ioctl_spec(const FILEPTR *file, UWORD command, XFS_IOCTL_SPEC *spec)
{
    (void)file;
    spec->size = sizeof(LONG);
    switch (command) {
    case GEMDOS_FIONREAD:
    case GEMDOS_FIONWRITE:
    case GEMDOS_FRAMFS_GETCACHE: spec->kind = XFS_IOCTL_OUT; return E_OK;
    case GEMDOS_FTRUNCATE:
    case GEMDOS_FRAMFS_SETCACHE: spec->kind = XFS_IOCTL_IN; return E_OK;
    default: return EINVFN;
    }
}

static long _cdecl ram_ioctl(FILEPTR *file, UWORD command, void *buffer, ULONG bytes)
{
    RAM_NODE *node = ram_node(&file->fc);
    LONG *value = buffer;
    UWORD access = file->flags & MODE_FAC;

    if (bytes != sizeof(*value)) return EINVAL;
    if (command == GEMDOS_FTRUNCATE || command == GEMDOS_FRAMFS_SETCACHE) {
#if CONF_WITH_CDIS_SURFACES
        if (node->fixed_type) return EACCDN;
#endif
        if (access != WO_MODE && access != RW_MODE) return EACCDN;
        if (command == GEMDOS_FTRUNCATE) {
            LONG rc;

            if (*value < 0) return EINVAL;
            rc = resize_file(node,(ULONG)*value);
            if (rc) return rc;
            ram_timestamp(node);
        } else {
            if (*value != 0 && *value != GEMDOS_RAMFS_CACHE) return EINVAL;
            if (*value) cache_touch(node);
            else cache_detach(node);
        }
        return E_OK;
    }
    if (command == GEMDOS_FRAMFS_GETCACHE) {
        *value = node->cache ? GEMDOS_RAMFS_CACHE : 0;
        return E_OK;
    }
    if (command == GEMDOS_FIONREAD) {
        *value = file->pos < (long)node->length ? node->length - file->pos : 0;
        return E_OK;
    }
    if (command == GEMDOS_FIONWRITE) { *value = 1; return E_OK; }
    return EINVFN;
}

static const DEVDRV ram_device = {
    .open = ram_open, .close = ram_close, .read = ram_read, .write = ram_write,
    .lseek = ram_seek, .datime = ram_datime
};

static DEVDRV * _cdecl ram_getdev(fcookie *file, long *error)
{
    if (!is_directory(ram_node(file))) return (DEVDRV *)&ram_device;
    *error = EACCDN;
    return NULL;
}

/* A stable entry number avoids holding list pointers across rename/unlink. */
static long _cdecl ram_readdir(DIR *dir, char *name, int size, fcookie *out)
{
    const RAM_NODE *parent = ram_node(&dir->fc);
    RAM_NODE *node, *next = NULL;
    ULONG cursor;
    int prefix = dir->flags & TOS_SEARCH ? 0 : sizeof(ULONG);
    long result;

    memcpy(&cursor,dir->fsstuff,sizeof(cursor));
    for (node = parent->children; node; node = node->next)
        if (node->id > cursor && (!next || node->id < next->id) &&
            (prefix || strlen(node->name) < 13)) next = node;
    if (!next) return ENMFIL;
    if (size < prefix || strlen(next->name) >= (size_t)(size - prefix)) return ERANGE;
    result = retain_cookie(next,out);
    if (result) return result;
    if (prefix) memcpy(name,&next->id,sizeof(next->id));
    strcpy(name + prefix,next->name);
    memcpy(dir->fsstuff,&next->id,sizeof(next->id));
    return E_OK;
}

static long _cdecl ram_rewind(DIR *dir)
{
    memset(dir->fsstuff,0,sizeof(ULONG));
    return E_OK;
}

static long _cdecl ram_opendir(DIR *dir, int flags)
{
    (void)flags;
    return ram_rewind(dir);
}

static long _cdecl ram_closedir(DIR *dir)
{
    (void)dir;
    return E_OK;
}

static long _cdecl ram_clone_dir(DIR *out, const DIR *source)
{
    memcpy(out->fsstuff,source->fsstuff,sizeof(ULONG));
    return E_OK;
}

static long _cdecl ram_dfree(fcookie *dir, long *result)
{
    const RAM_NODE *node;
    UQUAD free = buffer_free_bytes() / RAM_BLOCK_BYTES;
    UQUAD total = buffer_managed_bytes() / RAM_BLOCK_BYTES;

    (void)dir;
    for (node = oldest_cache; node; node = node->newer)
        if (cache_reclaimable(node)) free += node->resident * RAM_BLOCKS_PER_PAGE;
    result[0] = free > INT32_MAX ? INT32_MAX : (long)free;
    result[1] = total > INT32_MAX ? INT32_MAX : (long)total;
    result[2] = RAM_BLOCK_BYTES;
    result[3] = 1;
    return E_OK;
}

static long _cdecl ram_pathconf(fcookie *dir, int which)
{
    (void)dir;
    switch (which) {
    case DP_INQUIRE: return DP_CASE;
    case DP_IOPEN: return DP_UNLIMITED;
    case DP_MAXLINKS: return 1;
    case DP_PATHMAX: return VFS_PATH_MAX - 1;
    case DP_NAMEMAX: return RAM_NAME_MAX;
    case DP_ATOMIC: return INT32_MAX;
    case DP_TRUNC: return DP_NOTRUNC;
    case DP_CASE: return DP_CASEINSENS;
    default: return EINVFN;
    }
}

static long _cdecl ram_fscntl(fcookie *cookie, const char *name, int command, long argument)
{
    GEMDOS_FS_INFORMATION *info = (GEMDOS_FS_INFORMATION *)(uintptr_t)argument;

    (void)cookie;
    (void)name;
    if (command != GEMDOS_FS_INFO) return EINVFN;
    *info = (GEMDOS_FS_INFORMATION){ "ram-xfs", 0x00010000UL, GEMDOS_FS_RAMFS, "ramdisk" };
    return E_OK;
}

static long _cdecl ram_readlabel(fcookie *cookie, char *name, int size)
{
    (void)cookie;
    return strlcpy(name,"ram",size) < (size_t)size ? E_OK : ERANGE;
}

static const FILESYS ram_filesys_template = {
    .root = ram_root, .lookup = ram_lookup, .creat = ram_create, .getdev = ram_getdev,
    .getxattr = ram_stat, .chattr = ram_chattr, .chmode = ram_chmode, .chown = ram_chown,
    .mkdir = ram_mkdir, .rmdir = ram_rmdir,
    .remove = ram_remove, .rename = ram_rename, .opendir = ram_opendir, .readdir = ram_readdir,
    .rewinddir = ram_rewind, .closedir = ram_closedir, .pathconf = ram_pathconf,
    .dfree = ram_dfree, .readlabel = ram_readlabel, .fscntl = ram_fscntl,
    .release = ram_release, .dupcookie = ram_duplicate
};

static UWORD _cdecl ram_creation_mode(BOOL directory)
{
    if (directory)
        return (ram_defaults.present & FS_DEFAULT_DIR_MODE) ? ram_defaults.dir_mode : 0777;
    return (ram_defaults.present & FS_DEFAULT_FILE_MODE) ? ram_defaults.file_mode : 0666;
}

static const struct ptos_xfs_extensions ram_extensions = {
    .version = PTOS_XFS_EXT_VERSION, .size = sizeof(ram_extensions),
    .flags = PTOS_XFS_NATIVE_OPEN | PTOS_XFS_DIR_INDEX | PTOS_XFS_MODE_PERMISSIONS,
    .clone_dir = ram_clone_dir, .ioctl_spec = ram_ioctl_spec, .ioctl = ram_ioctl,
    .backing_size = ram_backing_size, .read_at = ram_read_at, .backing_key = ram_backing_key,
    .creation_mode = ram_creation_mode,
#if CONF_WITH_MMAP
    .shared_hold = ram_shared_hold, .shared_page = ram_shared_page, .backing_hole = ram_backing_hole
#endif
};

void ram_xfs_configure(const PTOS_FS_DEFAULTS *defaults)
{
    ram_defaults = *defaults;
    ram_root_node.uid = defaults->uid;
    ram_root_node.gid = defaults->gid;
    ram_root_node.mode = XFS_IFDIR | ((defaults->present & FS_DEFAULT_ROOT_MODE) ?
                                    defaults->root_mode : ram_creation_mode(TRUE));
}

void ram_xfs_init(void)
{
    if (ram_mount.driver) return;
    ram_filesys = ram_filesys_template;
    ram_root_node = (RAM_NODE){
        .id = 1, .refs = 1, .mode = XFS_IFDIR | 0777,
        .attr = FA_SUBDIR, .linked = TRUE
    };
    next_id = 2;
    ram_timestamp(&ram_root_node);
    if (ptos_xfs_prepare_mount(&ram_mount,&ram_filesys,&ram_extensions) == E_OK &&
        volumefs_register_mount(&ram_volume,&ram_mount,VOLUMEFS_DRIVE) == E_OK) {
        ram_reclaim_source.release = ram_reclaim;
        page_reclaim_register(&ram_reclaim_source);
    }
}

#if CONF_WITH_CDIS_SURFACES
LONG ram_xfs_init_fixed(XFS_FILE *file, ULONG length, const void *type)
{
    RAM_NODE *node;

    if (!ram_volume.mount || !length || !type) return EUNDEV;
    if (next_id > INT32_MAX || ram_root_node.refs == UINT32_MAX) return ENOSPC;
    node = xfs_buffer_alloc(sizeof(*node));
    if (!node) return ENSMEM;
    *node = (RAM_NODE){ .parent = &ram_root_node, .mode = XFS_IFREG | 0600,
                        .length = length, .fixed_type = type, .content_revision = 1, .id = next_id++ };
    ram_root_node.refs++;
    file->fp = (FILEPTR){ .links = 1, .flags = RW_MODE | XFS_DENY_NONE,
                          .dev = (DEVDRV *)&ram_device };
    file->extensions = &ram_extensions;
    retain_cookie(node, &file->fp.fc);
    node->opens = &file->fp;
    return (LONG)node->id;
}

ULONG ram_xfs_collect_changes(XFS_FILE *file)
{
    RAM_NODE *node = ram_node(&file->fp.fc);
    RAM_PAGE *page;
    for (page = node->pages; page; page = page->next) {
        if (page->shared.aliases && kaspace_collect_shared_page(node, page->index * RAM_PAGE_BYTES,
                                                                page->shared.physical))
            node->changed = TRUE;
    }
    return ram_xfs_content_revision(file);
}

ULONG ram_xfs_content_revision(XFS_FILE *file)
{
    RAM_NODE *node = ram_node(&file->fp.fc);
    if (node->changed) {
        node->content_revision++;
        node->changed = FALSE;
    }
    return node->content_revision;
}

BOOL ram_xfs_fixed_type(const XFS_FILE *file, const void *type)
{
    return file && type && file->extensions == &ram_extensions &&
           ram_node(&file->fp.fc)->fixed_type == type;
}
#endif
