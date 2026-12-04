/*
 * xfs_namespace.c - GEMDOS drive and path dispatch through XFS
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 *
 * Owns: the per-drive driver table, GEMDOS path-based call dispatch,
 * current-directory tracking, and Fsfirst/Fsnext search state.  See
 * fs/xfs.h and doc/xfs-source-compatibility.txt for the driver contract.
 */

#include "config.h"
#include "portab.h"
#include "xfs.h"
#include "fpipe.h"
#include "fs.h"
#include "mint_fat.h"
#include "gemerror.h"
#include "biosbind.h"
#include "string.h"
#include "kprint.h"
#include "kproc.h"
#include "mem.h"
#include "vfs_path.h"
#include "vfs_encoding.h"
#include "xfs_buffer.h"
#include "pathconf.h"
#if CONF_WITH_USER_ASPACE
#include "kheap.h"
#endif
#if CONF_WITH_PROCESS_FILES
#include "../bdos/process_files.h"
#include "biosext.h"
#endif
#include "tosvars.h"    /* for drvbits, same convention as
                                 * bdos/proc.c and bdos/umem.c */
#include "../bdos/bdosstub.h"   /* for run, same convention as fs/fatfs.c */

#if CONF_WITH_MULTITHREADING
#include "ksched_cleanup.h"
#define XFS_CLEANUP_BEGIN(scope) \
    KSCHED_CLEANUP_SCOPE scope = {0}; \
    ksched_cleanup_begin(&scope)
#define XFS_CLEANUP_END(scope) ksched_cleanup_end(&scope)
#else
#define XFS_CLEANUP_BEGIN(scope) (void)0
#define XFS_CLEANUP_END(scope) (void)0
#endif

#include "xfs_disk.h"
#include "dent_record.h"

static LONG xfs_try_directory(LONG (*op)(XFS_DIRREF *, const char *),
                              XFS_DIRREF *dir, const char *name, XFS_DISK_FAILURE *failure)
{ return XFS_TRY(op(dir, name), failure); }
static LONG xfs_try_open(XFS_DIRREF *dir, const char *name, XFS_DIRREF *leaf, WORD mode,
                         UWORD attr, BOOL create, XFS_FILE **out, XFS_DISK_FAILURE *failure)
{ return XFS_TRY(xfs_open(dir, name, leaf, mode, attr, create, out), failure); }
static LONG xfs_try_chattr(XFS_DIRREF *dir, const char *name, const XFS_DIRREF *leaf,
                           BOOL set, UWORD *attr, XFS_DISK_FAILURE *failure)
{ return XFS_TRY(xfs_chattr(dir, name, leaf, set, attr), failure); }
static LONG xfs_try_rename(XFS_DIRREF *dir1, char *name1,
                           XFS_DIRREF *dir2, const char *name2, XFS_DISK_FAILURE *failure)
{ return XFS_TRY(xfs_rename(dir1, name1, dir2, name2), failure); }
/* ------------------------------------------------------------------ */
/* drive table                                                        */
/* ------------------------------------------------------------------ */

typedef struct {
    const struct ptos_xfs_mount *mount;
    WORD device;
    ULONG generation;
    BOOL bios_visible;
} XFS_ALIAS;

static XFS_ALIAS xfs_aliases[BLKDEVNUM];

static BOOL valid_alias(WORD alias)
{
    return alias >= 0 && alias < BLKDEVNUM;
}

static XFS_ALIAS xfs_alias(WORD alias)
{
    XFS_ALIAS binding = xfs_aliases[alias];

    if (!binding.mount && (drvbits & (1UL << alias))) {
        binding.mount = mint_fat_mount();
        binding.device = alias;
    }
    return binding;
}

/* Drivers are resident. FILESYS.next is the kernel-owned FreeMiNT driver
 * chain. Removing a drive letter only removes a namespace binding; open
 * descriptions may still write and leave metadata pending after close. */
static FILESYS *sync_drivers;

static void register_sync_driver(FILESYS *driver)
{
    FILESYS *entry;

    if (!(driver->fsflags & FS_DO_SYNC))
        return;
    for (entry = sync_drivers; entry; entry = entry->next)
        if (entry == driver)
            return;
    driver->next = sync_drivers;
    sync_drivers = driver;
}

LONG xfs_sync_providers(void)
{
    FILESYS *driver;
    LONG first = E_OK;

    /* BIOS drives can use FAT without an explicit alias registration. */
    register_sync_driver(mint_fat_mount()->driver);
    for (driver = sync_drivers; driver; driver = driver->next) {
        LONG rc = xfs_sync_driver(driver);
        if (first == E_OK && rc < 0)
            first = rc;
    }
    return first;
}

static void xfs_retire_alias_cwds(WORD alias, ULONG generation);

/* Each alias is bound to a provider and physical device. The binding
 * owns no driver cookie, so removing it cannot revoke an open file. */
LONG xfs_rebind_drive(WORD alias, const struct ptos_xfs_mount *mount, WORD device)
{
    XFS_ALIAS old;
    XFS_DIRREF root;
    WORD i;
    LONG rc;

    if (!valid_alias(alias) || !valid_alias(device))
        return EDRIVE;
    if (!mount || !mount->driver)
        return EINVFN;

    old = xfs_aliases[alias];
    if (old.mount == mount && old.device == device)
        return E_OK;
    if (old.generation == UINT32_MAX)
        return ERANGE;

    for (i = 0; i < BLKDEVNUM; i++) {
        const XFS_ALIAS *binding = &xfs_aliases[i];

        if (i != alias && binding->mount && binding->mount != mount &&
            binding->mount->driver == mount->driver && binding->device == device)
            return EACCDN;
    }

    rc = xfs_root(mount, device, &root);
    if (rc < 0)
        return rc;
    xfs_release_directory(&root);
    if (xfs_aliases[alias].generation != old.generation)
        return E_CHNG;

    register_sync_driver(mount->driver);
    xfs_aliases[alias] = (XFS_ALIAS) {
        mount, device, old.generation + 1,
        old.mount ? old.bios_visible : (drvbits & (1UL << alias)) != 0
    };
    drvbits |= 1UL << alias;
    xfs_retire_alias_cwds(alias, old.generation);
    return E_OK;
}

LONG xfs_register_drive(WORD drive, const struct ptos_xfs_mount *mount)
{
    if (!valid_alias(drive))
        return EDRIVE;
    if (xfs_aliases[drive].mount)
        return EACCDN;
    return xfs_rebind_drive(drive, mount, drive);
}

LONG xfs_alias_drive(WORD alias, WORD source)
{
    XFS_ALIAS binding;

    if (!valid_alias(source))
        return EDRIVE;
    binding = xfs_alias(source);
    if (!binding.mount)
        return EDRIVE;
    return xfs_rebind_drive(alias, binding.mount, binding.device);
}

LONG xfs_unbind_drive(WORD alias)
{
    XFS_ALIAS old;

    if (!valid_alias(alias))
        return EDRIVE;
    old = xfs_aliases[alias];
    if (!old.mount)
        return EDRIVE;
    if (old.generation == UINT32_MAX)
        return ERANGE;

    /* Expose the original BIOS drive, if present, with a fresh root CWD. */
    xfs_aliases[alias] = (XFS_ALIAS) { .generation = old.generation + 1 };
    if (!old.bios_visible)
        drvbits &= ~(1UL << alias);
    xfs_retire_alias_cwds(alias, old.generation);
    return E_OK;
}

static const struct ptos_xfs_mount *xfs_node_mount(const XFS_DIRREF *parent,
                                                   const XFS_DIRREF *node)
{
    const fcookie *source = ptos_xfs_dir_cookie(parent);
    const fcookie *target = ptos_xfs_dir_cookie(node);
    WORD alias;
    const struct ptos_xfs_mount *fat;

    if (target->fs == source->fs && target->dev == source->dev)
        return parent->mount;
    fat = mint_fat_mount();
    if (target->fs == fat->driver && target->dev < BLKDEVNUM)
        return fat;
    for (alias = 0; alias < BLKDEVNUM; alias++) {
        const XFS_ALIAS *binding = &xfs_aliases[alias];

        if (binding->mount && binding->mount->driver == target->fs &&
            binding->device == target->dev)
            return binding->mount;
    }
    return NULL;
}

/* ------------------------------------------------------------------ */
/* current-directory tracking                                         */
/* ------------------------------------------------------------------ */

/* PD_CURDIR indexes only this table in a XFS build. FAT DND cache holds
 * belong to driver cookies, not to PROCESS-visible legacy dirtbl indices.
 * Zero means the drive root. Referenced invalidated slots are tombstones,
 * so media change cannot redirect an old owner to a reused slot. */
#define XFS_MAX_CWD (CONF_XFS_MAX_CWD + 1)

/* Components are immutable and may be shared by inherited CWDs. Each
 * link owns its parent, so walking up never needs to scan a directory. */
typedef struct cwd_component {
    struct cwd_component *parent;
    UWORD refs, depth, long_len, short_len;
    char names[1];
} CWD_COMPONENT;

static void cwd_put(CWD_COMPONENT *entry)
{
    while (entry && !--entry->refs) {
        CWD_COMPONENT *parent = entry->parent;
        xfs_buffer_free(entry);
        entry = parent;
    }
}

static LONG cwd_hold(CWD_COMPONENT *entry)
{
    if (entry && entry->refs == UINT16_MAX)
        return ENSMEM;
    if (entry)
        entry->refs++;
    return E_OK;
}

typedef struct {
    WORD drive;
    WORD use;
    ULONG generation;
    XFS_DIRREF cwd;
    CWD_COMPONENT *path;
} XFS_DIRTBL_ENTRY;

static XFS_DIRTBL_ENTRY xfs_dirtbl[XFS_MAX_CWD];

#if CONF_WITH_X86_64_MEMTEST
ULONG xfs_cwd_reference_count(PD *process)
{
    ULONG count = 0;
    WORD drive;

    for (drive = 0; drive < NUMCURDIR; drive++) {
        UBYTE slot = PD_CURDIR(process)[drive];
        if (slot && slot < XFS_MAX_CWD && xfs_dirtbl[slot].drive == drive)
            count += xfs_dirtbl[slot].use;
    }
    return count;
}
#endif

LONG xfs_cwd_inherit(PD *child, PD *parent)
{
    UBYTE slots[NUMCURDIR];
    WORD drive, n;
#if CONF_WITH_USER_ASPACE
    if (!kproc_file_references_allowed(child)) return EACCDN;
#endif
    /* Validate before any reference increment or child publication. */
    for (drive = 0; drive < NUMCURDIR; drive++)
    {
        n = PD_CURDIR(parent)[drive];
        if (PD_CURDIR(child)[drive]) return EACCDN;
        if (!n) { slots[drive] = 0; continue; }
        if (n >= XFS_MAX_CWD || !xfs_dirtbl[n].use ||
            xfs_dirtbl[n].drive != drive) return EIMBA;
        slots[drive] = xfs_dirtbl[n].cwd.mount &&
                       xfs_dirtbl[n].generation == xfs_aliases[drive].generation ? n : 0;
        if (slots[drive] && xfs_dirtbl[n].use == 0x7fff) return ENSMEM;
    }
    for (drive = 0; drive < NUMCURDIR; drive++)
        if (slots[drive]) xfs_dirtbl[slots[drive]].use++;
    memcpy(PD_CURDIR(child), slots, sizeof(slots));
    PD_CURDRV(child) = PD_CURDRV(parent);
    return E_OK;
}

/* Drop this process's reference to xfs_dirtbl[n] (n==0, the root
 * sentinel, is a no-op); releases the driver's cookie once nothing
 * references the slot any more.  Shared by xfs_cwd_set() (replacing a
 * process's own cached directory) and xfs_proc_exit() (process
 * termination).
 */
static void xfs_dirtbl_release(WORD n)
{
    if ((n > 0) && (n < XFS_MAX_CWD) && xfs_dirtbl[n].use)
    {
        if (!--xfs_dirtbl[n].use)
        {
            XFS_DIRREF cookie = xfs_dirtbl[n].cwd;
            const struct ptos_xfs_mount *fs = xfs_dirtbl[n].cwd.mount;
            /* Detach before invoking a consuming/reentrant destructor. */
            memset(&xfs_dirtbl[n].cwd, 0, sizeof(cookie));
            cwd_put(xfs_dirtbl[n].path);
            xfs_dirtbl[n].path = NULL;
            if (fs) xfs_release_directory(&cookie);
        }
    }
}

static void xfs_invalidate_cwd(XFS_DIRTBL_ENTRY *entry)
{
    XFS_DIRREF cookie = entry->cwd;

    entry->cwd = (XFS_DIRREF){0};
    cwd_put(entry->path);
    entry->path = NULL;
    xfs_release_directory(&cookie);
}

static void xfs_retire_alias_cwds(WORD alias, ULONG generation)
{
    WORD i;

    for (i = 1; i < XFS_MAX_CWD; i++) {
        XFS_DIRTBL_ENTRY *entry = &xfs_dirtbl[i];

        if (entry->cwd.mount && entry->drive == alias && entry->generation == generation)
            xfs_invalidate_cwd(entry);
    }
}

static const XFS_DIRTBL_ENTRY *xfs_cwd_entry(PD *process, WORD drive)
{
    unsigned slot = PD_CURDIR(process)[drive];

    if (slot && slot < XFS_MAX_CWD && xfs_dirtbl[slot].drive == drive &&
        xfs_dirtbl[slot].generation == xfs_aliases[drive].generation &&
        xfs_dirtbl[slot].cwd.mount)
        return &xfs_dirtbl[slot];
    return NULL;
}

/* Probe removable media before using even a cached CWD with an empty
 * tail. The disk-error boundary retires all CWDs on the physical drive. */
static LONG xfs_check_cwd(const XFS_DIRREF *directory)
{
    return directory->mount == mint_fat_mount() ?
           mint_fat_check(ptos_xfs_dir_cookie(directory)) : E_OK;
}

/* Transfer an owned cookie only after acquiring replacement storage. Failure
 * leaves both the caller's cookie and the PROCESS's previous CWD untouched. */
static LONG xfs_cwd_set(PD *process, WORD drive, ULONG generation,
                        XFS_DIRREF *cwd, CWD_COMPONENT **path, BOOL select_drive)
{
    WORD old = PD_CURDIR(process)[drive];
    WORD i;
    XFS_DIRREF replaced = {0};
#if CONF_WITH_USER_ASPACE
    if (!kproc_file_references_allowed(process)) return EACCDN;
#endif
    /* A stale/empty index owns nothing; never release a newly allocated slot
     * merely because it happens to reuse the same small number. */
    if (old <= 0 || old >= XFS_MAX_CWD || !xfs_dirtbl[old].use) old = 0;
    else if (xfs_dirtbl[old].drive != drive) return EIMBA;

    if (!*path)
    {
        PD_CURDIR(process)[drive] = 0;
        if (select_drive)
            PD_CURDRV(process) = drive;
        xfs_dirtbl_release(old);
        xfs_release_directory(cwd);
        return E_OK;
    }

    for (i = 1; i < XFS_MAX_CWD; i++)
        if (!xfs_dirtbl[i].use)
            break;
    /* A uniquely owned old slot can be replaced even when the table is full.
     * The new cookie is independent, so releasing the old one cannot free it. */
    if (i == XFS_MAX_CWD)
    {
        if (old <= 0 || old >= XFS_MAX_CWD || xfs_dirtbl[old].use != 1)
            return ENSMEM;
        i = old;
        replaced = xfs_dirtbl[old].cwd;
        cwd_put(xfs_dirtbl[old].path);
        old = 0;
    }

    xfs_dirtbl[i].drive = drive;
    xfs_dirtbl[i].use = 1;
    xfs_dirtbl[i].generation = generation;
    xfs_dirtbl[i].cwd = *cwd;
    *cwd = (XFS_DIRREF){0};
    xfs_dirtbl[i].path = *path;
    *path = NULL;
    PD_CURDIR(process)[drive] = i;
    if (select_drive)
        PD_CURDRV(process) = drive;
    xfs_dirtbl_release(old);
    if (replaced.directory) xfs_release_directory(&replaced);
    return E_OK;
}

/* ------------------------------------------------------------------ */
/* Fsfirst/Fsnext search state                                        */
/* ------------------------------------------------------------------ */

BOOL xfs_iterator_valid(const XFS_ITERATOR *iterator)
{
    return iterator && iterator->owned && xfs_directory_opened(&iterator->directory);
}

LONG xfs_iterator_clone(const XFS_ITERATOR *source, XFS_ITERATOR *empty)
{
    LONG rc;

    if (!empty || empty->owned)
        return EINVAL;
    if (!xfs_iterator_valid(source))
        return EINVFN;
    rc = xfs_clone_directory(&source->directory, &empty->directory);
    if (rc >= 0)
        empty->owned = TRUE;
    return rc;
}

LONG xfs_iterator_close(XFS_ITERATOR *iterator)
{
    XFS_ITERATOR owned;

    if (!iterator || !iterator->owned)
        return E_OK;
    owned = *iterator;
    *iterator = (XFS_ITERATOR)XFS_ITERATOR_INIT;
    return xfs_close_directory(&owned.directory);
}

/* Store the pending entry with the directory handle, off the supervisor stack. */
#define XFS_RECORD_MAX (sizeof(ULONG) + VFS_NAME_MAX)
typedef struct {
    fcookie entry;
    WORD length;
    char name[XFS_RECORD_MAX];
    UBYTE wire[PTOS_DENT_MAX];
    char canonical[VFS_NAME_MAX];
} XFS_RECORD;

static void *xfs_path_alloc(ULONG size);
static void xfs_path_free(void *memory);

typedef struct {
    ULONG slot;
    LONG handle;
    XFS_RECORD *pending;
    PD *proc;
    XFS_ITERATOR iterator;

#if CONF_WITH_PROCESS_FILES
    KPROC *process; /* canonical borrowed identity, owned by PROCESS/operation */
    UQUAD stage; /* existing PROCESS snapshot ticket, zero when published */
#endif
    UWORD busy;
    BOOL retiring, media_lost;
} XFS_SEARCH;

/* Provider callbacks may open or close other directories. Only the index of
 * pointers moves when it grows. Each admitted search keeps a stable address. */
static XFS_SEARCH **xfs_searches;
static ULONG search_capacity, search_count;

static LONG xfs_search_alloc(XFS_SEARCH **out)
{
    ULONG i;
    const ULONG limit = CONF_XFS_MAX_SEARCHES ? CONF_XFS_MAX_SEARCHES :
                        INT32_MAX / sizeof(*xfs_searches);
    XFS_SEARCH *search;

    if (search_count >= limit)
        return ENHNDL;
    search = xfs_buffer_alloc(sizeof(*search));
    if (!search)
        return ENSMEM;
    if (search_count == search_capacity) {
        ULONG capacity = search_capacity ? 2 * search_capacity : 8;
        XFS_SEARCH **slots;

        if (capacity > limit)
            capacity = limit;
        slots = xfs_buffer_alloc(capacity * sizeof(*slots));
        if (!slots) {
            xfs_buffer_free(search);
            return ENSMEM;
        }
        if (search_capacity)
            memcpy(slots, xfs_searches, search_capacity * sizeof(*slots));
        memset(slots + search_capacity, 0, (capacity - search_capacity) * sizeof(*slots));
        xfs_buffer_free(xfs_searches);
        xfs_searches = slots;
        i = search_capacity;
        search_capacity = capacity;
    } else {
        for (i = 0; xfs_searches[i]; i++)
            ;
    }
    memset(search, 0, sizeof(*search));
    search->slot = i;
    xfs_searches[i] = search;
    search_count++;
    *out = search;
    return E_OK;
}

/* Detach both owned objects before a provider release can re-enter GEMDOS. */
static LONG xfs_search_release(XFS_SEARCH *s, BOOL remove)
{
    XFS_RECORD *record = s->pending;
    XFS_ITERATOR owned = s->iterator;

    s->pending = NULL;
    s->iterator = (XFS_ITERATOR)XFS_ITERATOR_INIT;
    if (remove) {
        xfs_searches[s->slot] = NULL;
        if (!--search_count) {
            xfs_buffer_free(xfs_searches);
            xfs_searches = NULL;
            search_capacity = 0;
        }
        xfs_buffer_free(s);
    }
    if (record) {
        xfs_drop_entry(&record->entry);
        xfs_buffer_free(record);
    }
    return xfs_iterator_close(&owned);
}

static LONG xfs_search_free(XFS_SEARCH *s)
{
    if (s->busy) {
        s->retiring = TRUE;
        return E_OK;
    }
    return xfs_search_release(s, TRUE);
}

#if CONF_WITH_PROCESS_FILES
static BOOL search_process_live(PROCESS_FILES *table,PD *pd)
{
    /* Shutdown closes cleanup admission before retiring individual tables. */
    return !table || (!table->retiring && kproc_live_pd(table->owner)==pd &&
                      kproc_file_references_allowed(pd));
}
static LONG xfs_try_clone(const XFS_ITERATOR *source,XFS_ITERATOR *out,XFS_DISK_FAILURE *failure)
{ return XFS_TRY(xfs_iterator_clone(source,out),failure); }
static LONG xfs_try_dup_entry(fcookie *entry, fcookie *copy, XFS_DISK_FAILURE *failure)
{
    return XFS_TRY(xfs_dup_entry(entry, copy), failure);
}

/* A held entry may be one record ahead of the caller after a short buffer.
 * Recreate its cookie so either owner can deliver or discard it first. */
static LONG clone_pending(XFS_RECORD *source, XFS_RECORD **out, XFS_DISK_FAILURE *failure)
{
    XFS_RECORD *copy;
    LONG rc;
    if (!source || !source->length) return E_OK;
    copy = xfs_buffer_alloc(sizeof(*copy));
    if (!copy) return ENSMEM;
    memset(copy, 0, sizeof(*copy));
    rc = xfs_try_dup_entry(&source->entry, &copy->entry, failure);
    if (rc < 0) {
        xfs_buffer_free(copy);
        return rc;
    }
    copy->length = source->length;
    memcpy(copy->name, source->name, copy->length);
    *out = copy;
    return E_OK;
}

void xfs_search_close(KPROC *process)
{
    ULONG i;
    for(i=0;i<search_capacity;i++)
        if(xfs_searches[i] && xfs_searches[i]->process==process && !xfs_searches[i]->stage) xfs_search_free(xfs_searches[i]);
}
LONG xfs_search_snapshot_prepare(KPROC *source,KPROC *target,UQUAD ticket,
                                WORD *prepared)
{
    ULONG i;
    PD *source_pd=kproc_live_pd(source),*target_pd=kproc_live_pd(target);
    if(!prepared || *prepared || !source_pd || !target_pd || !ticket) return EACCDN;
    /* Raw PD routing cannot authenticate a cookie from an older incarnation,
     * an untracked boot owner, or another unpublished preparation. */
    for(i=0;i<search_capacity;i++) {
        XFS_SEARCH *search=xfs_searches[i];
        if (!search) continue;
        if(search->proc==target_pd) return EACCDN;
        if(search->proc==source_pd && (search->process!=source || search->stage ||
            search->busy || search->retiring || !search->handle)) return EACCDN;
    }
    for(i=0;i<search_capacity;i++) {
        XFS_SEARCH *original=xfs_searches[i],*copy;
        XFS_DISK_FAILURE failure;
        LONG error;
        if(!original || original->process!=source || original->stage || !original->handle) continue;
        if(original->busy || original->retiring) return EACCDN;
        if (*prepared == INT16_MAX)
            return ENHNDL;
        error = xfs_search_alloc(&copy);
        if (error < 0)
            return error;
        copy->proc=target_pd;copy->process=target;copy->stage=ticket;
        copy->handle=original->handle;
        copy->media_lost=original->media_lost;
        original->busy++;copy->busy++;
        failure.raised=FALSE;
        error=original->iterator.owned ? xfs_try_clone(&original->iterator,&copy->iterator,&failure) : E_OK;
        if (!error)
            error = clone_pending(original->pending, &copy->pending, &failure);
        original->busy--;
        if (original->retiring || original->process!=source)
            error=EACCDN;
        if (original->retiring)
            xfs_search_free(original);
        else if (original->media_lost && original->iterator.owned) {
            /* The source medium was invalidated inside clone/dupcookie. */
            error=EACCDN;
            xfs_search_release(original,FALSE);
        }
        copy->busy--;
        if(copy->retiring || !kproc_live_pd(source) || !kproc_live_pd(target))
            error=EACCDN;
        if(failure.raised) {
            xfs_search_free(copy);
            errcode=failure.code;rwerr=failure.rw;errdrv=failure.drive;longjmp(errbuf,1);
        }
        if(error) {xfs_search_free(copy);return error;}
        (*prepared)++;
    }
    return E_OK;
}
BOOL xfs_search_snapshot_valid(KPROC *target,UQUAD ticket,WORD count)
{
    ULONG i,found=0;
    if(!kproc_live_pd(target)) return FALSE;
    for(i=0;i<search_capacity;i++) if(xfs_searches[i] && xfs_searches[i]->process==target && xfs_searches[i]->stage==ticket) {
        XFS_SEARCH *search=xfs_searches[i];
        if (!search->handle || search->busy || search->retiring ||
            (search->iterator.owned && !xfs_iterator_valid(&search->iterator))) return FALSE;
        found++;
    }
    return found==(ULONG)count;
}
void xfs_search_snapshot_commit(KPROC *target,UQUAD ticket,WORD count)
{
    ULONG i;
    if(!xfs_search_snapshot_valid(target,ticket,count)) panic("unprepared search publication");
    for(i=0;i<search_capacity;i++)
        if(xfs_searches[i] && xfs_searches[i]->process==target && xfs_searches[i]->stage==ticket) xfs_searches[i]->stage=0;
}
void xfs_search_snapshot_abort(KPROC *target,UQUAD ticket)
{
    ULONG i;
    for(i=0;i<search_capacity;i++)
        if(xfs_searches[i] && xfs_searches[i]->process==target && xfs_searches[i]->stage==ticket) xfs_search_free(xfs_searches[i]);
}
#endif
/* ------------------------------------------------------------------ */
/* dir-cookie resolution for a path-based call                        */
/* ------------------------------------------------------------------ */

/* A path operation retains its starting directory until the next cookie is
 * acquired. The outer disk guard owns both references during a FAT unwind. */
typedef enum {
    XFS_PARENT_PATH, XFS_DIRECTORY_PATH, XFS_OPEN_PATH, XFS_ATTR_PATH, XFS_RMDIR_PATH, XFS_VOLUME_PATH
} XFS_PATH_KIND;

typedef struct {
    XFS_DIRREF directory;
    XFS_DIRREF next;
    XFS_ALIAS binding;
    WORD drive;
    BOOL cached;
    const char *name;
    char short_name[LEN_ZFNAME];
    char *long_name;
    CWD_COMPONENT *spelling;
    char *canonical;
    char *expanded;
    char *decoded;
} XFS_RESOLVED;

/* Classic supervisor stacks are small. Ordinary 8.3 walks use inline
 * storage, and link expansion or a longer component gets transient RAM. */
static void *xfs_path_alloc(ULONG size)
{
#if CONF_WITH_KHEAP
    return ptos_xfs_alloc(size);
#else
    return xmxalloc(size, MX_PREFTTRAM);
#endif
}

static void xfs_path_free(void *memory)
{
#if CONF_WITH_KHEAP
    ptos_xfs_free(memory);
#else
    if (memory)
        xmfree(memory);
#endif
}

static char *xfs_copy_component(XFS_RESOLVED *result, const char *path, size_t length)
{
    char *copy = result->short_name;

    if (length >= sizeof(result->short_name)) {
        if (!result->long_name)
            result->long_name = xfs_path_alloc(VFS_NAME_MAX);
        if (!result->long_name)
            return NULL;
        copy = result->long_name;
    }
    memmove(copy, path, length);
    copy[length] = 0;
    return copy;
}

static BOOL xfs_short_component(const char *name)
{
    const char *dot = strchr(name, '.');
    size_t base = dot ? (size_t)(dot - name) : strlen(name);
    if (!base || base > 8 || (dot && (!dot[1] || strlen(dot + 1) > 3 || strchr(dot + 1, '.'))))
        return FALSE;
    for (; *name; name++)
        if ((UBYTE)*name <= ' ' || (UBYTE)*name >= 127 || strchr("\"*+,/:;<=>?[\\]|", *name))
            return FALSE;
    return TRUE;
}

static LONG xfs_display_component(XFS_RESOLVED *result, BOOL parent)
{
    CWD_COMPONENT *old = result->spelling, *entry;
    const struct ptos_xfs_extensions *ext = result->directory.mount->extensions;
    const char *canonical = result->name;
    char alias[13] = "";
    size_t len, short_len;
    LONG rc;

    if (parent) {
        if (!old)
            return E_OK;
        rc = cwd_hold(old->parent);
        if (rc < 0)
            return rc;
        result->spelling = old->parent;
        cwd_put(old);
        return E_OK;
    }
    if (ext && ext->size >= offsetof(struct ptos_xfs_extensions, component_names) +
                            sizeof(ext->component_names) && ext->component_names) {
        if (!result->canonical)
            result->canonical = xfs_buffer_alloc(VFS_NAME_MAX);
        if (!result->canonical)
            return ENSMEM;
        rc = ext->component_names(ptos_xfs_dir_cookie(&result->directory),
                                  ptos_xfs_dir_cookie(&result->next), result->name,
                                  result->canonical, alias);
        if (rc < 0)
            return rc;
        canonical = result->canonical;
    } else if (xfs_short_component(canonical)) {
        strcpy(alias, canonical);
    }
    if (!*canonical || !memchr(canonical, 0, VFS_NAME_MAX) || !memchr(alias, 0, sizeof(alias)))
        return ERANGE;
    len = strlen(canonical);
    short_len = strlen(alias);
    entry = xfs_buffer_alloc(offsetof(CWD_COMPONENT, names) + len + short_len + 2);
    if (!entry)
        return ENSMEM;
    entry->parent = old;
    entry->depth = old ? old->depth + 1 : 1;
    entry->refs = 1;
    entry->long_len = len;
    entry->short_len = short_len;
    memcpy(entry->names, canonical, len + 1);
    memcpy(entry->names + len + 1, alias, short_len + 1);
    result->spelling = entry;
    return E_OK;
}

static LONG cwd_render(const CWD_COMPONENT *path, BOOL short_names, char *buf, size_t capacity)
{
    const CWD_COMPONENT *entry;
    size_t used = 0;
    for (entry = path; entry; entry = entry->parent) {
        size_t len = short_names ? entry->short_len : entry->long_len;
        if (!len)
            return EACCDN;
        used += len + 1;
        if (used >= capacity)
            return ERANGE;
    }
    if (!buf)
        return E_OK;
    buf[used] = 0;
    for (entry = path; entry; entry = entry->parent) {
        size_t len = short_names ? entry->short_len : entry->long_len;
        const char *name = entry->names + (short_names ? entry->long_len + 1 : 0);
        used -= len;
        memcpy(buf + used, name, len);
        buf[--used] = SLASH;
    }
    return E_OK;
}

static LONG xfs_start_path(PD *process, BOOL absolute, XFS_RESOLVED *result,
                           BOOL display, unsigned *depth)
{
    const XFS_DIRTBL_ENTRY *entry = absolute ? NULL : xfs_cwd_entry(process, result->drive);
    LONG rc;

    if (!entry)
        return xfs_root(result->binding.mount, result->binding.device, &result->directory);
    if (display) {
        rc = cwd_hold(entry->path);
        if (rc < 0)
            return rc;
        result->spelling = entry->path;
    }
    *depth = entry->path->depth;
    rc = xfs_retain_directory(&entry->cwd, &result->directory);
    if (rc < 0)
        return rc;
    result->cached = TRUE;
    return xfs_check_cwd(&result->directory);
}

/* Retain the suffix while replacing the link name. The provider writes its
 * target into the available prefix, so neither expansion nor traversal recurses. */
static LONG xfs_expand_link(XFS_RESOLVED *result, const char *suffix)
{
    size_t tail = strlen(suffix) + 1;
    /* The target and suffix each need a terminator before they are joined. */
    size_t space = VFS_PATH_MAX + 1 - tail;
    char *path;
    LONG rc;

    if (space < 2)
        return ERANGE;
    if (!result->expanded)
        result->expanded = xfs_path_alloc(VFS_PATH_MAX + 1);
    path = result->expanded;
    if (!path)
        return ENSMEM;
    memmove(path + space, suffix, tail);
    rc = xfs_readlink(&result->next, path, space);
    if (rc < 0)
        return rc;
    memmove(path + strlen(path), path + space, tail);
    return E_OK;
}

#define XFS_LINK_LIMIT 16

static LONG xfs_walk_path(PD *process, const char *path, XFS_PATH_KIND kind,
                          BOOL display, XFS_RESOLVED *result)
{
    unsigned depth = 0, links = 0;
    LONG rc;

    rc = xfs_start_path(process, vfs_separator(*path), result, display, &depth);
    if (rc < 0)
        return rc;
    for (path = vfs_skip_separators(path); *path; path = vfs_skip_separators(path)) {
        const char *end = vfs_component_end(path);
        size_t length = end - path;
        BOOL leaf = kind != XFS_DIRECTORY_PATH &&
                    (kind == XFS_RMDIR_PATH ? !*vfs_skip_separators(end) : !*end);
        BOOL parent, dot;
        UWORD type;

        if (length >= VFS_NAME_MAX)
            return ERANGE;
        result->name = *end ? xfs_copy_component(result, path, length) : path;
        if (!result->name)
            return ENSMEM;
        if (leaf && (kind == XFS_PARENT_PATH || kind == XFS_RMDIR_PATH))
            return E_OK;

        path = end;
        parent = !strcmp(result->name, "..");
        dot = !strcmp(result->name, ".");
        if (dot || parent)
            leaf = FALSE; /* Open and Fattrib resolve these as directories. */
        if (dot || (parent && !depth))
            continue;
        if (!leaf && (strchr(result->name, '*') || strchr(result->name, '?')))
            return EPTHNF;

        rc = xfs_lookup_node(&result->directory, result->name, &result->next, &type);
        if (rc == EFILNF && leaf)
            return E_OK;  /* Let the operation report a missing leaf or create it. */
        if (rc < 0)
            return rc == EFILNF ? EPTHNF : rc;
        result->next.mount = xfs_node_mount(&result->directory, &result->next);
        if (!result->next.mount)
            return ENSAME;

        if (type == XFS_IFLNK && !(leaf && kind == XFS_VOLUME_PATH)) {
            if (++links > XFS_LINK_LIMIT)
                return ELOOP;
            rc = xfs_expand_link(result, end);
            if (rc < 0)
                return rc;
            xfs_release_directory(&result->next);
            path = result->expanded;
            if (vfs_has_drive(path)) {
                if (vfs_path_drive(result->drive, &path) != result->drive ||
                    !vfs_separator(*path))
                    return ENSAME;
            }
            if (vfs_separator(*path)) {
                xfs_release_directory(&result->directory);
                result->cached = FALSE;
                rc = xfs_start_path(process, TRUE, result, FALSE, &depth);
                if (rc < 0)
                    return rc;
                cwd_put(result->spelling);
                result->spelling = NULL;
                depth = 0;
            }
            continue;
        }

        if (leaf)
            return E_OK;
        if (type != XFS_IFDIR)
            return EPTHNF;

        if (display) {
            rc = xfs_display_component(result, parent);
            if (rc < 0)
                return rc;
        }
        if (parent)
            depth--;
        else
            depth++;
        xfs_release_directory(&result->directory);
        result->directory = result->next;
        result->next = (XFS_DIRREF){0};
        result->cached = FALSE;
    }
    result->name = "";
    return display ? cwd_render(result->spelling, FALSE, NULL, VFS_PATH_MAX) : E_OK;
}

static LONG xfs_try_walk_path(PD *process, const char *path, XFS_PATH_KIND kind,
                              BOOL display, XFS_RESOLVED *result, XFS_DISK_FAILURE *failure)
{
    return XFS_TRY(xfs_walk_path(process, path, kind, display, result), failure);
}

static void xfs_release_path(XFS_RESOLVED *result)
{
    if (result->next.directory)
        xfs_release_directory(&result->next);
    if (result->directory.directory)
        xfs_release_directory(&result->directory);
    xfs_path_free(result->long_name);
    xfs_path_free(result->expanded);
    xfs_path_free(result->decoded);
    xfs_buffer_free(result->canonical);
    result->canonical = NULL;
    cwd_put(result->spelling);
    result->spelling = NULL;
    result->decoded=NULL;
    result->long_name = result->expanded = NULL;
}

static LONG xfs_resolve_path(PD *process, const char *path, XFS_PATH_KIND kind,
                             BOOL display, XFS_RESOLVED *result)
{
    LONG rc = vfs_path_check(path);

    if (rc < 0)
        return rc;
    if (!vfs_valid_utf8((const UBYTE *)path,strlen(path))) {
        result->decoded=xfs_path_alloc(VFS_PATH_MAX);
        if (!result->decoded)
            return ENSMEM;
        rc=vfs_atari_to_utf8(path,result->decoded,VFS_PATH_MAX);
        if (rc<0) {
            xfs_release_path(result);
            return rc;
        }
        path=result->decoded;
    }
    result->drive = vfs_path_drive(PD_CURDRV(process), &path);
    if (result->drive < 0) {
        xfs_release_path(result);
        return result->drive;
    }
    result->binding = xfs_alias(result->drive);
    if (!result->binding.mount) {
        xfs_release_path(result);
        return EDRIVE;
    }

    rc = XFS_GUARD(xfs_try_walk_path(process, path, kind, display, result, &_xfs_failure),
                   xfs_release_path(result));
    if (rc >= 0 && result->binding.generation != xfs_aliases[result->drive].generation)
        rc = E_CHNG;
    if (rc < 0)
        xfs_release_path(result);
    return rc;
}

/* ------------------------------------------------------------------ */
/* per-call handlers                                                  */
/* ------------------------------------------------------------------ */

static LONG xfs_query_pathconf(const XFS_DIRREF *node, WORD which, XFS_DISK_FAILURE *failure)
{
    fcookie *cookie = ptos_xfs_dir_cookie(node);
    FILESYS *driver = cookie->fs;
    long answer;

    failure->raised = FALSE;
    if (driver->pathconf) {
        answer = XFS_TRY(driver->pathconf(cookie, which), failure);
        if (failure->raised || answer != EINVFN || which != DP_CASE)
            return answer;
    }
    if (which == DP_CASE)
        return driver->fsflags & FS_CASESENSITIVE ? DP_CASESENS : DP_CASEINSENS;
    return EINVFN;
}

static LONG xfs_read_volume_label(fcookie *cookie, char *label, WORD capacity,
                                  XFS_DISK_FAILURE *failure)
{
    if (!cookie->fs->readlabel) {
        failure->raised=FALSE;
        return EFILNF;
    }
    return XFS_TRY(cookie->fs->readlabel(cookie,label,capacity),failure);
}

static LONG xfs_volume_call(const char *path, WORD which, char *label, WORD capacity, BOOL write)
{
    XFS_RESOLVED target = {0};
    LONG rc = xfs_resolve_path(run, path, XFS_VOLUME_PATH, FALSE, &target);

    if (rc < 0)
        return rc;
    if (*target.name && !target.next.directory)
        rc = EFILNF;
    else {
        const XFS_DIRREF *node = target.next.directory ? &target.next : &target.directory;
        fcookie *cookie = ptos_xfs_dir_cookie(node);
        if (!label)
            rc = XFS_GUARD(xfs_query_pathconf(node, which, &_xfs_failure), xfs_release_path(&target));
        else if (write)
            rc = cookie->fs->writelabel ?
                XFS_GUARD(XFS_TRY(cookie->fs->writelabel(cookie,label), &_xfs_failure), xfs_release_path(&target)) : EACCDN;
        else
            rc = XFS_GUARD(xfs_read_volume_label(cookie,label,capacity,&_xfs_failure),
                           xfs_release_path(&target));
    }
    xfs_release_path(&target);
    return rc;
}

LONG xfs_do_pathconf(const char *path, WORD which)
{
    return xfs_volume_call(path,which,NULL,0,FALSE);
}

LONG xfs_do_label(const char *path, char *label, WORD capacity, BOOL write)
{
    return xfs_volume_call(path,0,label,capacity,write);
}

LONG xfs_do_dfree(WORD drv, ULONG *buf)
{
    WORD drive = drv ? drv - 1 : PD_CURDRV(run);
    XFS_ALIAS binding;

    if (!valid_alias(drive))
        return EDRIVE;
    binding = xfs_alias(drive);
    if (!binding.mount)
        return EDRIVE;
    return xfs_dfree(binding.mount, binding.device, buf);
}

static LONG xfs_do_directory(const char *path, XFS_PATH_KIND kind,
                             LONG (*operation)(XFS_DIRREF *, const char *))
{
    XFS_RESOLVED target = {0};
    LONG rc = xfs_resolve_path(run, path, kind, FALSE, &target);

    if (rc < 0)
        return rc;
    rc = XFS_GUARD(xfs_try_directory(operation, &target.directory, target.name, &_xfs_failure),
                   xfs_release_path(&target));
    xfs_release_path(&target);
    return rc;
}

LONG xfs_do_mkdir(const char *path)
{
    return xfs_do_directory(path, XFS_PARENT_PATH, xfs_mkdir);
}

LONG xfs_do_rmdir(const char *path)
{
    return xfs_do_directory(path, XFS_RMDIR_PATH, xfs_rmdir);
}

static LONG xfs_chdir_at(PD *process, const char *path, BOOL select_drive)
{
    XFS_RESOLVED target = {0};
    LONG rc;

#if CONF_WITH_USER_ASPACE
    if (!kproc_file_references_allowed(process))
        return EACCDN;
#endif
    rc = xfs_resolve_path(process, path, XFS_DIRECTORY_PATH, TRUE, &target);
    if (rc < 0)
        return rc;
    if (target.cached) {
        if (select_drive)
            PD_CURDRV(process) = target.drive;
    } else {
        rc = xfs_cwd_set(process, target.drive, target.binding.generation,
                         &target.directory, &target.spelling, select_drive);
    }
    xfs_release_path(&target);
    return rc;
}

LONG xfs_do_chdir(const char *path)
{
    return xfs_chdir_at(run, path, FALSE);
}

LONG xfs_set_process_directory(const char *path, PD *process)
{
    if (!path || !process)
        return EINVAL;
    return xfs_chdir_at(process, path, TRUE);
}

LONG xfs_getcwd(char *buf, WORD drv, WORD size, BOOL short_names)
{
    WORD drive = drv ? drv - 1 : PD_CURDRV(run);
    XFS_RESOLVED target = {0};
    char path[3];
    LONG rc;

    if (size <= 0)
        return ERANGE;
    if (!valid_alias(drive))
        return EDRIVE;
    path[0] = 'A' + drive;
    path[1] = ':';
    path[2] = 0;
    rc = xfs_resolve_path(run, path, XFS_DIRECTORY_PATH, TRUE, &target);
    if (rc < 0)
        return rc;
    rc = cwd_render(target.spelling, short_names, buf, size);
    xfs_release_path(&target);
    return rc;
}

LONG xfs_do_getdir(char *buf, WORD drv)
{
    return xfs_getcwd(buf, drv, LEN_ZPATH, TRUE);
}

static LONG xfs_claim_slot(XFS_FILE *file, UWORD mode, BOOL process_private)
{
    WORD i;

    for (i = 0; i < OPNFILES; i++)
        if (!sft[i].f_own)
            break;
    if (i == OPNFILES)
        return ENHNDL;

#if CONF_WITH_USER_ASPACE
    if (!fs_sft_claim(i)) return ENHNDL;
    sft[i].f_open_mode = mode & MODE_FAC;
#else
    (void)mode;
#endif
    sft[i].f_own = run;
    sft[i].f_use = 1;
    sft[i].f_ofd = NULL;
    sft[i].f_bios = 0;
    sft[i].f_xfs = file;
#if CONF_WITH_PROCESS_FILES
    sft[i].f_process_private = process_private;
#else
    (void)process_private;
#endif
    return i + NUMSTD;
}

#if CONF_WITH_PROCESS_FILES
static void xfs_discard_slot(WORD backend)
{
    FTAB *slot = &sft[backend - NUMSTD];

    slot->f_xfs = NULL;
    slot->f_own = NULL;
    slot->f_use = 0;
}
#endif

static LONG xfs_alloc_handle(XFS_FILE *file, UWORD mode, BOOL process_private)
{
    LONG backend = xfs_claim_slot(file, mode, process_private);

#if CONF_WITH_PROCESS_FILES
    if (backend >= 0 && process_files_managed(run)) {
        LONG descriptor = process_files_open_begin(run, (WORD)backend);

        if (descriptor<0) {
            /* The caller still owns the file description on failure. */
            xfs_discard_slot((WORD)backend);
            return descriptor;
        }
        if (process_files_open_end(run, (WORD)descriptor, (WORD)backend,
                (mode & (0x70 | FO_NOINHERIT)) == (FO_DIRECTORY | FO_NOINHERIT)) != E_OK)
            panic("XFS descriptor publication revoked");
        return descriptor;
    }
#endif
    return backend;
}

#if CONF_WITH_PROCESS_FILES
LONG xfs_publish_private_device(XFS_FILE *file)
{
    if (!process_files_managed(run)) return EACCDN;
    return xfs_alloc_handle(file, file->fp.flags, TRUE);
}
#if CONF_WITH_FPIPE
/* Consumes both descriptions on all paths. Publication and the caller's
 * resident copyout cannot yield on the boot CPU. */
LONG xfs_publish_device_pair(XFS_FILE *read, XFS_FILE *write, KPROC_USER_COPY *output)
{
    WORD backend[2];
    LONG result;

    backend[0] = (WORD)xfs_claim_slot(read, read->fp.flags, FALSE);
    if (backend[0] < 0) {
        result = backend[0];
        goto done;
    }
    backend[1] = (WORD)xfs_claim_slot(write, write->fp.flags, FALSE);
    if (backend[1] >= 0) {
        result = process_files_open_pair(run, backend, output);
        if (!result)
            return E_OK;
        xfs_discard_slot(backend[1]);
    } else {
        result = backend[1];
    }
    xfs_discard_slot(backend[0]);
done:
    xfs_close_file(read);
    xfs_close_file(write);
    return result;
}
#endif
#endif

LONG xfs_open_description(const char *path, UWORD mode, UWORD attr, BOOL create, XFS_FILE **out)
{
    XFS_RESOLVED target = {0};
    LONG rc;

    *out = NULL;
    rc = xfs_resolve_path(run, path, XFS_OPEN_PATH, FALSE, &target);
    if (rc < 0)
        return rc;

    if (!target.name[0]) {
        xfs_release_path(&target);
        return EFILNF;
    }
    rc = XFS_GUARD(xfs_try_open(&target.directory, target.name, &target.next, mode, attr, create,
                                out, &_xfs_failure),
                   xfs_release_path(&target));
    xfs_release_path(&target);
    return rc;
}

static LONG xfs_open_path(const char *path, UWORD mode, UWORD attr, BOOL create)
{
    XFS_FILE *file;
    LONG rc;

#if CONF_WITH_PROCESS_FILES
    rc = process_files_change_admission(run);
    if (rc < 0)
        return rc;
#endif
    rc = xfs_open_description(path, mode, attr, create, &file);
    if (rc < 0)
        return rc;
    rc = xfs_alloc_handle(file, mode, FALSE);
    if (rc < 0) {
        XFS_CLEANUP_BEGIN(scope);
        xfs_close_file(file);
        XFS_CLEANUP_END(scope);
    }
    return rc;
}

#if CONF_WITH_USER_ASPACE
static LONG open_dir_fd(const char *path, UWORD mode);
#endif

LONG xfs_do_open(const char *path, WORD mode)
{
#if CONF_WITH_USER_ASPACE
    if ((mode & 0x70) == FO_DIRECTORY)
        return open_dir_fd(path, mode);
#endif
    return xfs_open_path(path, mode, 0, FALSE);
}

LONG xfs_do_create(const char *path, UWORD attr)
{
    return xfs_open_path(path, RW_MODE, attr, TRUE);
}

LONG xfs_do_unlink(const char *path)
{
    return xfs_do_directory(path, XFS_PARENT_PATH, xfs_remove);
}

LONG xfs_do_chmod(const char *path, WORD wrt, WORD mod)
{
    XFS_RESOLVED target = {0};
    const XFS_DIRREF *leaf;
    UWORD attr = mod;
    LONG rc = xfs_resolve_path(run, path, XFS_ATTR_PATH, FALSE, &target);

    if (rc < 0)
        return rc;

    leaf = target.next.directory ? &target.next : NULL;
    if (!target.name[0])
        leaf = &target.directory;
    rc = XFS_GUARD(xfs_try_chattr(&target.directory, target.name, leaf, wrt != 0, &attr,
                                  &_xfs_failure),
                   xfs_release_path(&target));
    xfs_release_path(&target);
    return rc < 0 ? rc : attr;
}

static LONG xfs_try_rename_target(const char *path, XFS_RESOLVED *target,
                                  XFS_DISK_FAILURE *failure)
{
    return XFS_TRY(xfs_resolve_path(run, path, XFS_PARENT_PATH, FALSE, target), failure);
}

LONG xfs_do_rename(const char *p1, const char *p2)
{
    XFS_RESOLVED old = {0}, new = {0};
    char *old_name;
    LONG rc = xfs_resolve_path(run, p1, XFS_PARENT_PATH, FALSE, &old);

    if (rc < 0)
        return rc;
    /* The upstream FILESYS.rename signature takes a mutable source name. */
    old_name = xfs_copy_component(&old, old.name, strlen(old.name));
    if (!old_name) {
        xfs_release_path(&old);
        return ENSMEM;
    }
    rc = XFS_GUARD(xfs_try_rename_target(p2, &new, &_xfs_failure), xfs_release_path(&old));
    if (rc >= 0) {
        if (old.binding.generation != xfs_aliases[old.drive].generation)
            rc = E_CHNG;
        else
            rc = XFS_GUARD(xfs_try_rename(&old.directory, old_name, &new.directory, new.name,
                                         &_xfs_failure),
                           xfs_release_path(&old); xfs_release_path(&new));
        xfs_release_path(&new);
    }
    xfs_release_path(&old);
    return rc;
}

static LONG xfs_try_duplicate_directory(const XFS_DIRREF *source, XFS_DIRREF *out,
                                         XFS_DISK_FAILURE *failure)
{
    return XFS_TRY(xfs_duplicate_directory(source, out), failure);
}

static LONG xfs_try_open_directory(XFS_DIRREF *directory, WORD flags, XFS_DISK_FAILURE *failure)
{
    return XFS_TRY(xfs_opendir(directory, flags), failure);
}

static LONG last_directory_handle;

static LONG xfs_new_search(XFS_SEARCH **out)
{
    LONG rc;
    if (last_directory_handle == INT32_MAX)
        return ENHNDL;
    rc=xfs_search_alloc(out);
    if (rc>=0)
        (*out)->handle=++last_directory_handle;
    return rc;
}

static LONG open_iterator(const char *path, WORD flags, XFS_DIRREF *out)
{
    XFS_RESOLVED target = {0};
    XFS_DIRREF owned = {0};
    LONG rc;
    if (flags != 0 && flags != TOS_SEARCH)
        return ERANGE;
    rc = xfs_resolve_path(run, path, XFS_DIRECTORY_PATH, FALSE, &target);
    if (rc < 0)
        return rc;
    rc = XFS_GUARD(xfs_try_duplicate_directory(&target.directory, &owned, &_xfs_failure),
                   xfs_release_path(&target));
    xfs_release_path(&target);
    if (rc < 0)
        return rc;
    rc = XFS_GUARD(xfs_try_open_directory(&owned, flags, &_xfs_failure),
                   xfs_release_directory(&owned));
    if (rc < 0) {
        xfs_release_directory(&owned);
        return rc;
    }
    *out = owned;
    return E_OK;
}

LONG xfs_do_opendir(const char *path, WORD flags)
{
    XFS_DIRREF owned = {0};
    XFS_SEARCH *slot;
    PD *pd = run;
#if CONF_WITH_PROCESS_FILES
    PROCESS_FILES *table = kproc_files(pd);
#endif
    LONG rc = open_iterator(path, flags, &owned);

    if (rc < 0)
        return rc;
#if CONF_WITH_PROCESS_FILES
    if (!search_process_live(table, pd)) {
        xfs_close_directory(&owned);
        return EACCDN;
    }
#endif
    rc = xfs_new_search(&slot);
    if (rc < 0) {
        xfs_close_directory(&owned);
        return rc;
    }
    slot->proc = pd;
#if CONF_WITH_PROCESS_FILES
    slot->process = table ? table->owner : NULL;
#endif
    slot->iterator.owned = TRUE;
    slot->iterator.directory = owned;
    return slot->handle;
}

static XFS_SEARCH *xfs_directory_handle(LONG handle)
{
    ULONG i;

    if (handle <= 0)
        return NULL;
    for (i=0; i<search_capacity; i++) {
        XFS_SEARCH *slot = xfs_searches[i];
        if (!slot || slot->handle != handle || slot->proc != run || slot->busy || slot->retiring)
            continue;
#if CONF_WITH_PROCESS_FILES
        if (slot->stage ||
            (slot->process && kproc_live_pd(slot->process) != run))
            return NULL;
#endif
        return slot;
    }
    return NULL;
}

LONG xfs_do_closedir(LONG handle)
{
    XFS_SEARCH *slot = xfs_directory_handle(handle);
    return slot ? xfs_search_free(slot) : EIHNDL;
}

static LONG peek_record(XFS_DIRREF *directory, XFS_RECORD **pending)
{
    XFS_RECORD *record = *pending;
    LONG rc;

    if (!record) {
        record=xfs_buffer_alloc(sizeof(*record));
        if (!record)
            return ENSMEM;
        memset(record,0,sizeof(*record));
        *pending=record;
    }
    if (!record->length) {
        rc=xfs_next_entry(directory,record->name,sizeof(record->name),&record->entry);
        if (rc < 0)
            return rc;
        record->length=rc;
    }
    return E_OK;
}

static void consume_record(XFS_RECORD *record)
{
    xfs_drop_entry(&record->entry);
    record->length = 0;
}

/* Both open-file descriptions and independent fork cursors read and encode
 * the held provider entry here. Only a successful delivery consumes it. */
static LONG next_dent(XFS_DIRREF *dir, XFS_RECORD **pending, BOOL indexed,
                      ULONG flags, WORD name_capacity, BOOL native_record)
{
    const struct ptos_xfs_extensions *ext = dir->mount->extensions;
    char alias[13] = "", utf8[37] = "";
    XATTR attr = {0};
    XFS_RECORD *record;
    ULONG ino = 0;
    STAT wide;
    const STAT *full = NULL;
    const char *name;
    LONG rc;
    if (dir->mount == mint_fat_mount()) {
        rc = mint_fat_check(ptos_xfs_dir_cookie(dir));
        if (rc < 0) return rc;
    }
    rc = peek_record(dir, pending);
    if (rc < 0) return rc;
    record = *pending;
    if (name_capacity && record->length > name_capacity) return ERANGE;
    name = record->name;
    if (!xfs_dir_short(dir)) {
        memcpy(&ino, name, sizeof(ino));
        name += sizeof(ino);
        if (!vfs_valid_utf8((const UBYTE *)name, strlen(name))) return EINVAL;
    }
    if (flags & DENT_SHORTNAME) {
        if (!strcmp(name, ".") || !strcmp(name, ".."))
            strcpy(alias, name);
        else if (ext && ext->size >= offsetof(struct ptos_xfs_extensions, component_names) +
                 sizeof(ext->component_names) && ext->component_names) {
            rc = ext->component_names(ptos_xfs_dir_cookie(dir), &record->entry, name,
                                      record->canonical, alias);
            if (rc < 0) return rc;
            if (!memchr(alias, 0, sizeof(alias))) return ERANGE;
        } else if (xfs_short_component(name)) {
            strcpy(alias, name);
        }
        rc = vfs_atari_to_utf8(alias, utf8, sizeof(utf8));
        if (rc < 0) return rc;
    }
    if ((flags & DENT_STAT) && ext &&
        ext->size >= offsetof(struct ptos_xfs_extensions, entry_stat) + sizeof(ext->entry_stat) &&
        ext->entry_stat) {
        memset(&wide, 0, sizeof(wide));
        rc = ext->entry_stat(&record->entry, &attr, &wide);
        if (!rc) full = &wide;
    } else {
        rc = xfs_entry_attributes(&record->entry, &attr);
    }
    if (native_record && xfs_dir_short(dir)) {
        LONG converted = vfs_atari_to_utf8(name, record->canonical, sizeof(record->canonical));
        if (converted < 0) return converted;
        name = record->canonical;
    }
    return dent_record(record->wire, name, utf8, ino, indexed, &attr,
                       (flags & DENT_STAT) != 0, rc, full);
}

static LONG xfs_dir_operation(XFS_SEARCH *slot, WORD capacity, DIR_EMIT_ENTRY emit, void *data,
                              BOOL extended)
{
    XFS_RECORD *record = slot->pending;
    LONG rc;
    if (!emit) {
        rc = xfs_rewinddir(&slot->iterator.directory);
        if (!rc && record) consume_record(record);
        return rc;
    }
    if (capacity <= 0) return ERANGE;
    rc = next_dent(&slot->iterator.directory, &slot->pending,
                   !xfs_dir_short(&slot->iterator.directory),
                   extended ? DENT_STAT : 0, capacity, FALSE);
    if (rc < 0) return rc;
    record = slot->pending;
    if (slot->media_lost || slot->retiring)
        return EIHNDL;
#if CONF_WITH_PROCESS_FILES
    if (slot->process && kproc_live_pd(slot->process) != run)
        return EIHNDL;
#endif
    rc = emit(data, record->wire, rc);
    if (rc >= 0)
        consume_record(record);
    return rc;
}

static LONG xfs_read_or_rewind(LONG handle, WORD capacity, DIR_EMIT_ENTRY emit,
                               void *data, BOOL extended)
{
    XFS_SEARCH *slot=xfs_directory_handle(handle);
    XFS_DISK_FAILURE failure = {0};
    LONG rc;

    if (!slot || !slot->iterator.owned)
        return EIHNDL;
    slot->busy++;
    rc=XFS_TRY(xfs_dir_operation(slot,capacity,emit,data,extended),&failure);
    if (rc == E_CHNG && !failure.raised)
        slot->media_lost=TRUE;
    slot->busy--;
    if (slot->retiring || slot->media_lost) {
        xfs_search_release(slot, slot->retiring);
        rc=EIHNDL;
    }
    if (failure.raised) {
        errcode=failure.code;rwerr=failure.rw;errdrv=failure.drive;longjmp(errbuf,1);
    }
    return rc;
}

LONG xfs_do_rewinddir(LONG handle)
{
    return xfs_read_or_rewind(handle,0,NULL,NULL,FALSE);
}

LONG xfs_do_readdir(LONG handle, WORD capacity, DIR_EMIT_ENTRY emit, void *data, BOOL extended)
{
    return xfs_read_or_rewind(handle,capacity,emit,data,extended);
}

void xfs_proc_exit(PD *r)
{
    ULONG i;
    UBYTE slots[NUMCURDIR];
    /* Unpublish the entire namespace before the first release callback. */
    memcpy(slots, PD_CURDIR(r), sizeof(slots));
    memset(PD_CURDIR(r), 0, sizeof(slots));
    for (i = 0; i < search_capacity; i++)
        if (xfs_searches[i] && xfs_searches[i]->proc == r
#if CONF_WITH_PROCESS_FILES
            && !xfs_searches[i]->stage
#endif
            ) xfs_search_free(xfs_searches[i]);
    for (i = 0; i < NUMCURDIR; i++) xfs_dirtbl_release(slots[i]);
}

void xfs_invalidate_fat_drive(WORD drive)
{
    const struct ptos_xfs_mount *fat = mint_fat_mount();
    ULONG i;
    for (i = 0; i < search_capacity; i++)
        if (xfs_searches[i] && xfs_searches[i]->proc && xfs_searches[i]->iterator.directory.mount == fat &&
            ptos_xfs_dir_cookie(&xfs_searches[i]->iterator.directory)->dev == drive)
        {
#if CONF_WITH_PROCESS_FILES
            if(xfs_searches[i]->process) {
                process_files_invalidate_epoch(kproc_ref_files(xfs_searches[i]->process));
            }
#endif
            xfs_searches[i]->media_lost=TRUE;
            if (!xfs_searches[i]->busy)
                xfs_search_release(xfs_searches[i],FALSE);
        }
    for (i = 1; i < XFS_MAX_CWD; i++) {
        XFS_DIRTBL_ENTRY *entry = &xfs_dirtbl[i];
        XFS_ALIAS binding;

        if (!entry->cwd.mount)
            continue;
        binding = xfs_alias(entry->drive);
        if ((binding.mount == fat && binding.device == drive) ||
            (entry->cwd.mount == fat && ptos_xfs_dir_cookie(&entry->cwd)->dev == drive))
            xfs_invalidate_cwd(entry);
    }
}


/* ------------------------------------------------------------------ */
/* handle-based dispatch (Fread/Fwrite/Fclose)                        */
/* ------------------------------------------------------------------ */

LONG xfs_bounded_seek(LONG position, ULONG size, LONG offset, WORD whence)
{
    QUAD target;

    if (whence < 0 || whence > 2)
        return EINVFN;
    target = offset;
    if (whence == 2)
    {
        /*
         * A driver caps a size of 4 GB or more at 0xffffffff (XFS_DOS_ATTR.size
         * is a ULONG).  Every real seek from the end of such a file lands
         * past what a LONG can hold, but from the capped size an offset of
         * -2^31 would land on 0x7fffffff: refuse them all.  (A file of
         * exactly 0xffffffff bytes loses that one valid seek.)
         */
        if (size == 0xffffffffUL)
            return ERANGE;
        target += size;
    }
    else if (whence == 1)
        target += position;

    /* within the file, and a position a LONG can hold */
    if ((target < 0) || (target > (QUAD)size) || (target > 0x7fffffffL))
        return ERANGE;

    return (LONG)target;
}

static LONG xfs_file_eof(XFS_FILE *file)
{
    XFS_DOS_ATTR attr;
    LONG rc;

    rc = xfs_fstat(file, &attr);
    if (rc < 0)
        return rc;

    return ((ULONG)file->fp.pos >= attr.size) ? 1 : 0;
}

static LONG xfs_file_datime(XFS_FILE *file, UWORD *time, UWORD *date, WORD wrt)
{
    XFS_DOS_ATTR attr;
    LONG rc;

    if (file->fp.dev->datime) {
        UWORD stamp[2];
        long result;

        if (wrt) {
            stamp[0] = *time;
            stamp[1] = *date;
        }
        result = file->fp.dev->datime(&file->fp, stamp, wrt);
        if (result < INT32_MIN || result > INT32_MAX)
            return ERANGE;
        if (result == E_OK && !wrt) {
            *time = stamp[0];
            *date = stamp[1];
        }
        return (LONG)result;
    }
    if (wrt)
        return EACCDN;

    rc = xfs_fstat(file, &attr);
    if (rc < 0)
        return rc;

    *time = attr.time;
    *date = attr.date;

    return E_OK;
}


/* Driver calls can reenter GEMDOS and close the last descriptor. Defer group
 * exit through cursor completion and final unpin, including on disk errors.
 * The enclosing GEMDOS boundary delivers cancellation after its own cleanup. */
#if CONF_WITH_USER_ASPACE
#define XFS_FILE_CALL(handle, call) \
__extension__ ({ \
    const FS_HANDLE *_handle = (handle); \
    FTAB *_file = _handle->slot; \
    FS_FILE_REFERENCE _pin = FS_FILE_REFERENCE_INIT; \
    volatile LONG _status = _file->f_xfs->io_busy ? EACCDN : fs_reference_pin(_handle, &_pin); \
    if (_status == E_OK) { \
        XFS_DISK_FAILURE _failure; \
        const long _position = _file->f_xfs->fp.pos; \
        const BOOL _serial = !xfs_concurrent_io(_file->f_xfs); \
        XFS_CLEANUP_BEGIN(_cleanup); \
        if (_serial) _file->f_xfs->io_busy = _file->f_io_busy = TRUE; \
        _status = XFS_TRY(call, &_failure); \
        if (_failure.raised) _file->f_xfs->fp.pos = _position; \
        if (_serial) _file->f_xfs->io_busy = _file->f_io_busy = FALSE; \
        fs_reference_unpin(&_pin); \
        XFS_CLEANUP_END(_cleanup); \
        if (_failure.raised) { \
            errcode = _failure.code; rwerr = _failure.rw; errdrv = _failure.drive; \
            longjmp(errbuf, 1); \
        } \
    } \
    _status; \
})
#else
#define XFS_FILE_CALL(handle, call) \
__extension__ ({ \
    XFS_FILE *_description = (handle)->slot->f_xfs; \
    const long _position = _description->fp.pos; \
    XFS_GUARD(XFS_TRY(call, &_xfs_failure), _description->fp.pos = _position); \
})
#endif

#if CONF_WITH_USER_ASPACE
/* A directory DEVDRV has an ordinary SFT lifetime and no byte I/O.
 * Its cookie, pending provider entry and cursor live until the last pin. */
typedef struct {
    XFS_DIRREF dir;
    XFS_RECORD *pending;
    BOOL indexed, eof;
    LONG deferred, key;
} DENT_STREAM;

static long _cdecl dirfd_close(FILEPTR *fp, int pid)
{
    DENT_STREAM *stream = (DENT_STREAM *)fp->devinfo;
    LONG rc;
    (void)pid;
    if (stream->pending) {
        consume_record(stream->pending);
        xfs_buffer_free(stream->pending);
    }
    rc = stream->dir.directory ? xfs_close_directory(&stream->dir) : E_OK;
    xfs_buffer_free(stream);
    return rc;
}

static long _cdecl dirfd_seek(FILEPTR *fp, long offset, int whence)
{
    DENT_STREAM *stream = (DENT_STREAM *)fp->devinfo;
    LONG rc;
    if (offset || whence)
        return EINVAL;
#if CONF_WITH_PROCESS_FILES
    rc = process_files_change_admission(run);
    if (rc < 0) return rc;
#endif
    rc = xfs_rewinddir(&stream->dir);
    if (!rc) {
        if (stream->pending)
            consume_record(stream->pending);
        stream->eof = FALSE;
        stream->deferred = 0;
    }
    return rc;
}

static const DEVDRV dirfd_device = { .close = dirfd_close, .lseek = dirfd_seek };

/* This ID lets userspace reject a stale MiNT token after an fd is reused.
 * Allocate on first query. Fork copies the ID with the cursor. */
static long _cdecl dirfd_ioctl(FILEPTR *fp, UWORD cmd, void *arg, ULONG bytes)
{
    static ULONG last;
    DENT_STREAM *stream = (DENT_STREAM *)fp->devinfo;
    (void)arg;
    (void)bytes;
    if (cmd != PTOS_F_DIRKEY) return EINVFN;
    if (!stream->key) {
        if (last == (INT32_MAX >> 8)) return ENHNDL;
        stream->key = (++last << 8) | (xfs_dir_short(&stream->dir) ? PTOS_DIR_SHORTKEY : 0);
    }
    return stream->key;
}

static long _cdecl dirfd_ioctl_spec(const FILEPTR *fp, UWORD cmd, XFS_IOCTL_SPEC *spec)
{
    (void)fp;
    if (cmd != PTOS_F_DIRKEY) return EINVFN;
    spec->kind = XFS_IOCTL_NONE;
    spec->size = 0;
    return E_OK;
}

static const struct ptos_xfs_extensions dirfd_extensions = {
    .version = PTOS_XFS_EXT_VERSION, .size = sizeof(struct ptos_xfs_extensions),
    .ioctl_spec = dirfd_ioctl_spec, .ioctl = dirfd_ioctl
};
typedef char dirfd_fits_token[(NUMHANDLES <= PTOS_DIR_FDMASK + 1) ? 1 : -1];

static XFS_FILE *dirfd_new(void)
{
    DENT_STREAM *stream = xfs_buffer_alloc(sizeof(*stream));
    XFS_FILE *file;
    if (!stream) return NULL;
    file = ptos_xfs_alloc(sizeof(*file));
    if (!file) {
        xfs_buffer_free(stream);
        return NULL;
    }
    memset(stream, 0, sizeof(*stream));
    memset(file, 0, sizeof(*file));
    file->extensions = &dirfd_extensions;
    file->fp.dev = (DEVDRV *)&dirfd_device;
    file->fp.links = 1;
    file->fp.devinfo = (long)stream;
    return file;
}

#if CONF_WITH_PROCESS_FILES
/* The caller holds a staged reference to the source description. A regular
 * file is inherited normally. A directory gets a new staged SFT owner. */
LONG xfs_fork_directory(const FS_HANDLE *handle, KPROC *target, FS_FILE_REFERENCE *out)
{
    XFS_FILE *original = handle->slot->f_xfs, *file;
    DENT_STREAM *source, *copy;
    XFS_DISK_FAILURE failure;
    LONG rc;
    PD *child;

    if (!original || original->fp.dev != &dirfd_device) return E_OK;
    if (original->io_busy) return EACCDN;
    file = dirfd_new();
    if (!file) return ENSMEM;
    source = (DENT_STREAM *)original->fp.devinfo;
    copy = (DENT_STREAM *)file->fp.devinfo;
    original->io_busy = handle->slot->f_io_busy = TRUE;
    rc = XFS_TRY(xfs_clone_directory(&source->dir, &copy->dir), &failure);
    if (!rc) rc = clone_pending(source->pending, &copy->pending, &failure);
    copy->key = source->key;
    copy->eof = source->eof;
    copy->indexed = source->indexed;
    copy->deferred = source->deferred;
    original->io_busy = handle->slot->f_io_busy = FALSE;
    child = kproc_live_pd(target);
    if (!rc && !child) rc = EACCDN;
    if (!rc) rc = xfs_claim_slot(file, FO_DIRECTORY, FALSE);
    if (rc < 0) {
        xfs_close_file(file);
        if (failure.raised && failure.code == E_CHNG) fs_media_changed(failure.drive);
        return rc;
    }
    {
        FTAB *slot = &sft[rc - NUMSTD];
        slot->f_own = child;
        if (fs_reference_unpublish((WORD)rc, slot->f_incarnation, out))
            panic("cannot stage new directory descriptor");
    }
    return E_OK;
}
#endif

static LONG open_dir_fd(const char *path, UWORD mode)
{
    XFS_DIRREF owned = {0};
    DENT_STREAM *stream;
    XFS_FILE *file;
#if CONF_WITH_PROCESS_FILES
    PD *pd = run;
    PROCESS_FILES *table = kproc_files(pd);
#endif
    LONG rc;
#if CONF_WITH_PROCESS_FILES
    rc = process_files_change_admission(pd);
    if (rc < 0)
        return rc;
#endif
    if ((mode & ~(FO_NOINHERIT | FO_SHORTNAME)) != FO_DIRECTORY)
        return EACCDN;
    rc = open_iterator(path, (mode & FO_SHORTNAME) ? TOS_SEARCH : 0, &owned);
    if (rc < 0)
        return rc;
    file = dirfd_new();
    if (!file) {
        xfs_close_directory(&owned);
        return ENSMEM;
    }
    stream = (DENT_STREAM *)file->fp.devinfo;
    stream->dir = owned;
    rc = XFS_GUARD(xfs_query_pathconf(&owned, DP_XATTRFIELDS, &_xfs_failure),
                   xfs_close_file(file));
    if (rc < 0 && rc != EINVFN) {
        xfs_close_file(file);
        return rc;
    }
    stream->indexed = !xfs_dir_short(&owned) && ((rc >= 0 && (rc & DP_INDEX)) ||
                      (xfs_flags(owned.mount) & PTOS_XFS_DIR_INDEX));
#if CONF_WITH_PROCESS_FILES
    if (run != pd || kproc_files(pd) != table || !search_process_live(table, pd)) {
        xfs_close_file(file);
        return EACCDN;
    }
#endif
    rc = xfs_alloc_handle(file, mode, FALSE);
    if (rc < 0)
        xfs_close_file(file);
    return rc;
}

/* Keep the disk-error jump buffer outside the loop owning byte progress. */
static LONG try_dirfd_record(DENT_STREAM *stream, ULONG flags, XFS_DISK_FAILURE *failure)
{
    LONG rc;
    if (stream->eof) return 0;
    rc = XFS_TRY(next_dent(&stream->dir, &stream->pending, stream->indexed,
                           flags, flags >> 16, TRUE), failure);
    if (rc == ENMFIL && !failure->raised) {
        stream->eof = TRUE;
        return 0;
    }
    return rc;
}

static LONG read_dir_fd(DENT_STREAM *stream, VADDR address, ULONG size, ULONG flags,
                        XFS_DISK_FAILURE *failure)
{
    ULONG done = 0;
    LONG rc = stream->deferred;
    stream->deferred = 0;
    if (rc) return rc;
    while (done < size) {
        rc = try_dirfd_record(stream, flags, failure);
        if (rc <= 0) {
            if (rc < 0 && done) stream->deferred = rc;
            break;
        }
        if ((ULONG)rc > size - done) {
            rc = ERANGE;
            break;
        }
        {
            LONG error = kproc_copy_to_user_checked(address + done, stream->pending->wire, rc);
            if (error) { rc = error; break; }
        }
        done += rc;
        consume_record(stream->pending);
        if (flags & DENT_SINGLE) break;
    }
    return done ? (LONG)done : rc;
}

LONG xfs_dreadents(WORD fd, uintptr_t address, ULONG size, ULONG flags)
{
    FS_HANDLE handle;
    XFS_FILE *file;
    XFS_DISK_FAILURE failure = {0};
    LONG rc = fs_handle_lookup(fd, &handle);
    if (rc < 0) return rc;
    if (handle.bios || !(file = handle.slot->f_xfs) || file->fp.dev != &dirfd_device)
        return EPTHNF;
#if CONF_WITH_PROCESS_FILES
    rc = process_files_change_admission(run);
    if (rc < 0) return rc;
#endif
    if (flags & ~(DENT_SHORTNAME | DENT_STAT | DENT_SINGLE |
                  ((flags & DENT_SINGLE) ? DENT_NAME_LIMIT(INT16_MAX) : 0))) return EINVAL;
    if (!size || size > INT32_MAX) return ERANGE;
    if (!address || address > UINT32_MAX || size - 1 > UINT32_MAX - address)
        return EIMBA;
    rc = XFS_FILE_CALL(&handle, read_dir_fd((DENT_STREAM *)file->fp.devinfo,
                                            address, size, flags, &failure));
    /* Cache and media retirement can revoke descriptors. Release the I/O
     * pin and preserve the count of previously committed records first. */
    if (failure.raised && failure.code == E_CHNG)
        fs_media_changed(failure.drive);
    return rc;
}
#endif

LONG xfs_handle_read(const FS_HANDLE *handle, LONG len, UBYTE *buf)
{
    return XFS_FILE_CALL(handle, xfs_read(handle->slot->f_xfs, len, buf));
}

LONG xfs_handle_write(const FS_HANDLE *handle, LONG len, const UBYTE *buf)
{
    return XFS_FILE_CALL(handle, xfs_write(handle->slot->f_xfs, len, buf));
}

#if CONF_WITH_FPIPE
LONG xfs_handle_user_transfer(const FS_HANDLE *handle, BOOL write, LONG len, void *buf)
{
    if (xfs_has_user_transfer(handle->slot->f_xfs))
        return XFS_FILE_CALL(handle, xfs_user_transfer(handle->slot->f_xfs, write, buf, len));
    return write ? xfs_handle_write(handle, len, buf) : xfs_handle_read(handle, len, buf);
}

static LONG xfs_stream_read_line(XFS_FILE *file, UBYTE *line, unsigned limit)
{
    unsigned count = 0;

    while (count < limit && xfs_read(file, 1, &line[count + 1]) == 1) {
        if (line[count + 1] == '\r') {
            UBYTE discard;

            /* Match redirected Cconrs: store the CR after the text, and
             * discard the following byte without including either in count. */
            xfs_read(file, 1, &discard);
            line[0] = count;
            return count + 2;
        }
        count++;
    }
    line[0] = count;
    return count + 1;
}

/* The description and the count/data buffer stay owned across stream waits. */
static LONG xfs_stream_console_line(XFS_FILE *file, VADDR address, unsigned limit)
{
    UBYTE line[256];
    KPROC_USER_COPY output = {0};
    LONG bytes, error;

    error = kproc_user_copy_begin(&output, address, limit + 1, TRUE);
    if (error)
        return error;
    bytes = XFS_GUARD(XFS_TRY(xfs_stream_read_line(file, line, limit), &_xfs_failure),
                      kproc_user_copy_end(&output));
    if (!kproc_user_copy_range(&output, 0, line, bytes))
        error = EIMBA;
    kproc_user_copy_end(&output);
    return error;
}

LONG xfs_read_console_line(WORD descriptor, UBYTE *output, unsigned limit)
{
    FS_HANDLE handle;
    LONG error = fs_handle_lookup(descriptor, &handle);

    if (error)
        return error;
    if (handle.bios || !handle.slot->f_xfs || !xfs_has_user_transfer(handle.slot->f_xfs))
        return EINVFN;
    if (limit > 255)
        return EINVAL;
    return XFS_FILE_CALL(&handle, xfs_stream_console_line(handle.slot->f_xfs,
                                                       (VADDR)(uintptr_t)output, limit));
}

UWORD xfs_handle_status_flags(const FS_HANDLE *handle)
{
    return handle->slot->f_open_mode | (handle->slot->f_xfs->fp.flags & GEMDOS_O_NDELAY);
}
#endif

LONG xfs_handle_seek(const FS_HANDLE *handle, LONG n, WORD flg)
{
    return XFS_FILE_CALL(handle, xfs_seek(handle->slot->f_xfs, n, flg));
}

LONG xfs_handle_eof(const FS_HANDLE *handle)
{
#if CONF_WITH_FPIPE
    XFS_FILE *file = handle->slot->f_xfs;

    if (xfs_has_user_transfer(file))
        return (file->fp.flags & MODE_FAC) == WO_MODE ||
               !(xfs_ready(file, FS_READY_READ) & FS_READY_READ);
#endif
    return XFS_FILE_CALL(handle, xfs_file_eof(handle->slot->f_xfs));
}

LONG xfs_handle_datime(const FS_HANDLE *handle, UWORD *time, UWORD *date, WORD wrt)
{
    return XFS_FILE_CALL(handle, xfs_file_datime(handle->slot->f_xfs, time, date, wrt));
}

#if CONF_WITH_USER_ASPACE
LONG xfs_handle_ioctl(const FS_HANDLE *handle, UWORD command, void *arg, ULONG size)
{
    XFS_FILE *file = handle->slot->f_xfs;

    return XFS_FILE_CALL(handle, xfs_ioctl(file, command, arg, size));
}

static LONG xfs_user_ioctl(XFS_FILE *file, UWORD command, UQUAD arg)
{
    XFS_IOCTL_SPEC spec = {0};
    KPROC_USER_COPY output = {0};
    XFS_DISK_FAILURE failure = {0};
    ULONG scalar = (ULONG)arg;
    void *buffer;
    LONG result = xfs_ioctl_spec(file, command, &spec);

    if (result < 0)
        return result;
    switch (spec.kind) {
    case XFS_IOCTL_NONE:
        return spec.size ? EINVAL : xfs_ioctl(file, command, NULL, 0);
    case XFS_IOCTL_SCALAR:
        return spec.size ? EINVAL : xfs_ioctl(file, command, &scalar, sizeof(scalar));
    case XFS_IOCTL_IN:
    case XFS_IOCTL_OUT:
    case XFS_IOCTL_INOUT:
        if (!spec.size)
            return EINVAL;
        break;
    default:
        return EINVAL;
    }

    if (!arg || arg != scalar)
        return EIMBA;
    buffer = kalloc(spec.size);
    if (!buffer)
        return ENSMEM;

    /* Hold the writable range before changing device state, including COW
     * and lazy backing. Keep the lease through final output publication. */
    result = E_OK;
    if (spec.kind != XFS_IOCTL_IN)
        result = kproc_user_copy_begin(&output, scalar, spec.size, TRUE);
    if (!result && spec.kind != XFS_IOCTL_OUT)
        result = kproc_copy_from_user_checked(buffer, scalar, spec.size);
    if (!result) {
        result = XFS_TRY(xfs_ioctl(file, command, buffer, spec.size), &failure);
        if (result >= 0 && output.active && !kproc_user_copy_write(&output, buffer))
            result = EIMBA;
    }
    kproc_user_copy_end(&output);
    kfree(buffer);
    if (failure.raised) {
        errcode = failure.code;
        rwerr = failure.rw;
        errdrv = failure.drive;
        longjmp(errbuf, 1);
    }
    return result;
}

LONG xfs_handle_user_ioctl(const FS_HANDLE *handle, UWORD command, UQUAD arg)
{
    XFS_FILE *file = handle->slot->f_xfs;

    return XFS_FILE_CALL(handle, xfs_user_ioctl(file, command, arg));
}
#endif
