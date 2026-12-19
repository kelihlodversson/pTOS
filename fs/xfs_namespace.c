/*
 * xfs_namespace.c - GEMDOS drive and path dispatch through XFS
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 *
 * Owns: the per-drive driver table, GEMDOS path-based call dispatch,
 * current-directory tracking and directory descriptors.  See
 * fs/xfs.h and doc/xfs-source-compatibility.txt for the driver contract.
 */

#include "config.h"
#include "portab.h"
#include "xfs.h"
#include "rootfs.h"
#include "volumefs.h"
#include "fpipe.h"
#include "fs.h"
#include "mint_fat.h"
#if CONF_WITH_EXT2
#include "ext2_xfs.h"
#endif
#include "xfs_bio_disk.h"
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
#if CONF_WITH_VOLUMEFS
#include "devfs.h"
#include "pty_xfs.h"
#include "volumefs_internal.h"
#endif
#include "kheap.h"
#include "../bdos/process_files.h"
#include "../bios/disk.h"
#include "biosext.h"
#include "../bios/blkdev.h"
#include "tosvars.h"    /* for drvbits, same convention as
                                 * bdos/proc.c and bdos/umem.c */
#include "../bdos/bdosstub.h"   /* for run, same convention as fs/fatfs.c */

#include "ksched_cleanup.h"
#define XFS_CLEANUP_BEGIN(scope) \
    KSCHED_CLEANUP_SCOPE scope = {0}; \
    ksched_cleanup_begin(&scope)
#define XFS_CLEANUP_END(scope) ksched_cleanup_end(&scope)

#include "xfs_disk.h"
#include "dent_record.h"

static LONG xfs_try_directory(LONG (*op)(XFS_DIRREF *, const char *),
                              XFS_DIRREF *dir, const char *name, XFS_DISK_FAILURE *failure)
{ return XFS_TRY(op(dir, name), failure); }
static LONG xfs_try_open(XFS_DIRREF *dir, const char *name, XFS_DIRREF *leaf, WORD mode,
                         UWORD attr, BOOL create, BOOL executable, XFS_FILE **out,
                         XFS_DISK_FAILURE *failure)
{
    return XFS_TRY(executable ? xfs_open_executable(dir, name, leaf, out) :
                               xfs_open(dir, name, leaf, mode, attr, create, out), failure);
}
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
static BOOL root_requires_media, root_detached;

static BOOL valid_alias(WORD alias)
{
    return alias >= 0 && alias < BLKDEVNUM;
}

const struct ptos_xfs_mount *xfs_block_mount(WORD device)
{
#if CONF_WITH_EXT2
    /* A rescan can change the partition type before the old driver has
     * released its BIO acquisition. Retire that driver before dispatch. */
    if (xfs_bio_media_invalidated(device))
        xfs_retire_block_mounts(device);
    if (ext2_partition(device))
        return ext2_mount();
#else
    UNUSED(device);
#endif
    return mint_fat_mount();
}

static XFS_ALIAS xfs_alias(WORD alias)
{
    XFS_ALIAS binding = xfs_aliases[alias];

    if (alias == ROOTFS_DRIVE && root_detached)
        return (XFS_ALIAS){0};
    if (!binding.mount && (drvbits & (1UL << alias))) {
        binding.mount = xfs_block_mount(alias);
        binding.device = alias;
    }
    return binding;
}

LONG xfs_drive_removable(WORD drive)
{
    const XFS_ALIAS *binding;
    WORD device = drive;

    if (!valid_alias(drive) || !(drvbits & (1UL << drive)) ||
        (drive == ROOTFS_DRIVE && root_detached))
        return EDRIVE;
    binding = &xfs_aliases[drive];

    if (binding->mount) {
#if CONF_WITH_VOLUMEFS
        if (binding->mount == volumefs_mount())
            return 0;
#endif
        if (binding->mount != mint_fat_mount()
#if CONF_WITH_EXT2
            && binding->mount != ext2_mount()
#endif
           )
            return EINVFN;
        device = binding->device;
    }

#if XFS_BIO_PARTITION_SLOTS
    if (device >= BLKDEVNUM) {
        XFS_BIO_VOLUME volume;

        return xfs_bio_volume(device,FALSE,&volume) == E_OK ? volume.removable : EDRIVE;
    }
#endif
    if (!valid_alias(device) || !(blkdev[device].flags & DEVICE_VALID))
        return EDRIVE;
    return (drvrem & (1UL << device)) != 0;
}

typedef struct {
    UWORD id;
    ULONG generation;
} XFS_VOLUME_ROUTE;

#if CONF_WITH_VOLUMEFS
static BOOL xfs_volume_live(const XFS_VOLUME_ROUTE *route)
{
    XFS_ALIAS binding;

    if (!route->id) return TRUE;
    if (route->id > BLKDEVNUM) return volumefs_mount_live(route->id,route->generation);
    binding = xfs_alias(route->id - 1);
    return binding.mount && binding.generation == route->generation;
}

static LONG xfs_open_volume(const XFS_VOLUME_ROUTE *route, XFS_DIRREF *root)
{
    XFS_ALIAS binding;

    if (route->id > BLKDEVNUM) return volumefs_open_mount(route->id,route->generation,root);
    binding = xfs_alias(route->id - 1);
    if (!binding.mount || binding.mount == volumefs_mount()) return EDRIVE;
    if (binding.generation != route->generation) return E_CHNG;
    return xfs_root(binding.mount,binding.device,root);
}
#endif

/* Drivers are resident. FILESYS.next is the kernel-owned FreeMiNT driver
 * chain. Removing a drive letter only removes a namespace binding; open
 * descriptions may still write and leave metadata pending after close. */
static FILESYS *sync_drivers;

void xfs_register_sync_driver(FILESYS *driver)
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
    xfs_register_sync_driver(mint_fat_mount()->driver);
#if CONF_WITH_EXT2
    xfs_register_sync_driver(ext2_mount()->driver);
#endif
    for (driver = sync_drivers; driver; driver = driver->next) {
        LONG rc = xfs_sync_driver(driver);
        if (first == E_OK && rc < 0)
            first = rc;
    }
    return first;
}

static void xfs_retire_alias_cwds(WORD alias, ULONG generation);

static LONG xfs_check_root_uuid(WORD device, const XFS_DIRREF *root, const UBYTE uuid[16])
{
    LONG rc = xfs_bio_check_media(device);

    if (rc < 0)
        return rc;
#if CONF_WITH_GPT_SUPPORT
    if (xfs_bio_mounted_guid_matches(device,uuid))
        return E_OK;
#endif
#if CONF_WITH_EXT2
    if (ext2_mounted_uuid_matches(ptos_xfs_dir_cookie(root),uuid))
        return E_OK;
#else
    (void)root;
#if !CONF_WITH_GPT_SUPPORT
    (void)uuid;
#endif
#endif
    return E_CHNG;
}

/* Each alias is bound to a provider and physical device. The binding
 * owns no driver cookie, so removing it cannot revoke an open file. */
static LONG xfs_bind_drive(WORD alias, const struct ptos_xfs_mount *mount, WORD device,
                           BOOL probe, const UBYTE uuid[16])
{
    XFS_ALIAS old;
    XFS_DIRREF root;
    WORD i;
    LONG rc;

    if (!valid_alias(alias) || device < 0 || device >= XFS_BIO_DEVICE_COUNT)
        return EDRIVE;
    if (!mount || !mount->driver)
        return EINVFN;
#if CONF_WITH_VOLUMEFS
    if (alias == VOLUMEFS_DRIVE && mount != volumefs_mount())
        return EACCDN;
#endif

    old = xfs_aliases[alias];
    if (!uuid && old.mount == mount && old.device == device)
        return E_OK;
    if (old.generation == UINT32_MAX)
        return ERANGE;

    for (i = 0; i < BLKDEVNUM; i++) {
        const XFS_ALIAS *binding = &xfs_aliases[i];

        if (i != alias && binding->mount && binding->mount != mount &&
            binding->mount->driver == mount->driver && binding->device == device)
            return EACCDN;
    }

    if (probe || uuid) {
        rc = xfs_root(mount, device, &root);
        if (rc < 0)
            return rc;
        if (uuid)
            rc = xfs_check_root_uuid(device,&root,uuid);
        xfs_release_directory(&root);
        if (rc < 0)
            return rc;
    }
    if (xfs_aliases[alias].generation != old.generation)
        return E_CHNG;

    xfs_register_sync_driver(mount->driver);
    xfs_aliases[alias] = (XFS_ALIAS) {
        mount, device, old.generation + 1,
        old.mount ? old.bios_visible : (drvbits & (1UL << alias)) != 0
    };
    drvbits |= 1UL << alias;
    xfs_retire_alias_cwds(alias, old.generation);
    return E_OK;
}

LONG xfs_rebind_drive(WORD alias, const struct ptos_xfs_mount *mount, WORD device)
{
    if (!valid_alias(device))
        return EDRIVE;
    if (alias == ROOTFS_DRIVE)
        return EACCDN;
    return xfs_bind_drive(alias,mount,device,TRUE,NULL);
}

static LONG xfs_install_root(const struct ptos_xfs_mount *mount, WORD device, BOOL require_media,
                             const UBYTE uuid[16])
{
    LONG rc = xfs_bind_drive(ROOTFS_DRIVE,mount,device,require_media,uuid);
    if (rc == E_OK) {
        root_requires_media = require_media;
        root_detached = FALSE;
    }
    return rc;
}

LONG xfs_bind_system_root(WORD device, BOOL require_media, const UBYTE uuid[16])
{
    if (device < 0 || device >= XFS_BIO_DEVICE_COUNT)
        return EDRIVE;
    return xfs_install_root(xfs_block_mount(device),device,require_media,uuid);
}

LONG xfs_bind_root_alias(WORD alias, BOOL require_media)
{
    XFS_ALIAS source;

    if (!valid_alias(alias) || alias == ROOTFS_DRIVE || alias == VOLUMEFS_DRIVE)
        return EDRIVE;
    source = xfs_alias(alias);
    if (!source.mount)
        return xfs_bind_system_root(alias,require_media,NULL);
    return xfs_install_root(source.mount,source.device,require_media,NULL);
}

BOOL xfs_system_root_present(void)
{
    const XFS_ALIAS *root = &xfs_aliases[ROOTFS_DRIVE];

    return root->mount && (!valid_alias(root->device) || (drvbits & (1UL << root->device)));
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
    if (target->fs == fat->driver && target->dev < XFS_BIO_DEVICE_COUNT)
        return fat;
#if CONF_WITH_EXT2
    if (target->fs == ext2_mount()->driver && target->dev < XFS_BIO_DEVICE_COUNT)
        return ext2_mount();
#endif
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
#if CONF_WITH_VOLUMEFS
    XFS_VOLUME_ROUTE volume;
#endif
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
    if (!kproc_file_references_allowed(child)) return EACCDN;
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

#if CONF_WITH_VOLUMEFS
static void xfs_retire_volume_cwds(void)
{
    WORD i;

    /* A label can disappear or acquire a suffix when another drive changes. */
    for (i = 1; i < XFS_MAX_CWD; i++)
        if (xfs_dirtbl[i].cwd.mount && xfs_dirtbl[i].volume.id)
            xfs_invalidate_cwd(&xfs_dirtbl[i]);
}
#endif

static void xfs_retire_alias_cwds(WORD alias, ULONG generation)
{
    WORD i;

    for (i = 1; i < XFS_MAX_CWD; i++) {
        XFS_DIRTBL_ENTRY *entry = &xfs_dirtbl[i];

        if (entry->cwd.mount && entry->drive == alias && entry->generation == generation)
            xfs_invalidate_cwd(entry);
    }
#if CONF_WITH_VOLUMEFS
    xfs_retire_volume_cwds();
#endif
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
#if CONF_WITH_EXT2
    if (directory->mount == ext2_mount())
        return ext2_media_status(ptos_xfs_dir_cookie(directory));
#endif
    return directory->mount == mint_fat_mount() ?
           mint_fat_check(ptos_xfs_dir_cookie(directory)) : E_OK;
}

/* Transfer an owned cookie only after acquiring replacement storage. Failure
 * leaves both the caller's cookie and the PROCESS's previous CWD untouched. */
static LONG xfs_cwd_set(PD *process, WORD drive, ULONG generation,
                        XFS_DIRREF *cwd, CWD_COMPONENT **path, BOOL select_drive,
                        const XFS_VOLUME_ROUTE *volume)
{
    WORD old = PD_CURDIR(process)[drive];
    WORD i;
    XFS_DIRREF replaced = {0};
    if (!kproc_file_references_allowed(process)) return EACCDN;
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
#if CONF_WITH_VOLUMEFS
    xfs_dirtbl[i].volume = *volume;
#else
    (void)volume;
#endif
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
/* Pending directory entries                                        */
/* ------------------------------------------------------------------ */

#define XFS_RECORD_MAX (sizeof(ULONG) + VFS_NAME_MAX)
typedef struct {
    fcookie entry;
    WORD length;
    char name[XFS_RECORD_MAX];
    UBYTE wire[PTOS_DENT_MAX];
    char canonical[VFS_NAME_MAX];
} XFS_RECORD;

static BOOL directory_owner_live(PROCESS_FILES *table,PD *pd)
{
    /* Shutdown closes cleanup admission before retiring individual tables. */
    return !table || (!table->retiring && kproc_live_pd(table->owner)==pd &&
                      kproc_file_references_allowed(pd));
}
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

/* ------------------------------------------------------------------ */
/* dir-cookie resolution for a path-based call                        */
/* ------------------------------------------------------------------ */

/* A path operation retains its starting directory until the next cookie is
 * acquired. The outer disk guard owns both references during a FAT unwind. */
typedef enum {
    XFS_PARENT_PATH, XFS_DIRECTORY_PATH, XFS_OPEN_PATH, XFS_ATTR_PATH, XFS_RMDIR_PATH,
    XFS_VOLUME_PATH, XFS_STAT_PATH, XFS_NOFOLLOW_PATH
} XFS_PATH_KIND;

typedef struct {
    XFS_DIRREF directory;
    XFS_DIRREF next;
    XFS_ALIAS binding;
    XFS_VOLUME_ROUTE volume;
    WORD drive;
    BOOL cached;
    BOOL device_alias;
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

BOOL xfs_short_component(const char *name)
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

static LONG xfs_display_component(XFS_RESOLVED *result, BOOL parent, const char *volume_name)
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
#if CONF_WITH_VOLUMEFS
    if (volume_name) {
        canonical = volume_name;
        volumefs_short_name(result->volume.id,volume_name,alias);
    } else
#else
    (void)volume_name;
#endif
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

    if (!entry) {
        rc = xfs_root(result->binding.mount, result->binding.device, &result->directory);
        if (rc == E_OK && result->drive == ROOTFS_DRIVE && root_detached) {
            xfs_release_directory(&result->directory);
            return E_CHNG;
        }
        return rc;
    }
#if CONF_WITH_VOLUMEFS
    result->volume = entry->volume;
    if (!xfs_volume_live(&result->volume)) return E_CHNG;
#endif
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

static LONG xfs_restart_at_root(PD *process, XFS_RESOLVED *result, unsigned *depth, WORD link_drive)
{
    CWD_COMPONENT *mount = NULL;
    LONG rc;

    xfs_release_directory(&result->directory);
    result->cached = FALSE;
#if CONF_WITH_VOLUMEFS
    if (result->volume.id && link_drive != result->drive) {
        rc = xfs_open_volume(&result->volume,&result->directory);
        if (rc < 0) return rc;
        mount = result->spelling;
        while (mount && mount->parent) mount = mount->parent;
        rc = cwd_hold(mount);
        if (rc < 0) return rc;
        *depth = 1;
    } else
#else
    (void)link_drive;
#endif
    {
        result->volume = (XFS_VOLUME_ROUTE){0};
        rc = xfs_start_path(process, TRUE, result, FALSE, depth);
        if (rc < 0) return rc;
        *depth = 0;
    }
    cwd_put(result->spelling);
    result->spelling = mount;
    return E_OK;
}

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
        const char *volume_name = NULL;
#if CONF_WITH_VOLUMEFS
        char canonical[VOLUMEFS_NAME_BYTES];
#endif

        if (length >= VFS_NAME_MAX)
            return ERANGE;
        rc = xfs_access(&result->directory, XFS_ACCESS_EXEC);
        if (rc < 0)
            return rc;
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

#if CONF_WITH_VOLUMEFS
        if (!depth && result->directory.mount == volumefs_mount()) {
            rc = volumefs_find(result->name,display ? canonical : NULL,
                               &result->volume.id,&result->volume.generation);
            if (!rc)
                rc = xfs_open_volume(&result->volume,&result->next);
            type = XFS_IFDIR;
            if (display) volume_name = canonical;
        } else if (parent && depth == 1 && result->volume.id) {
            rc = xfs_root(result->binding.mount,result->binding.device,&result->next);
            result->volume = (XFS_VOLUME_ROUTE){0};
            type = XFS_IFDIR;
        } else
#endif
        {
            rc = xfs_lookup_node(&result->directory, result->name, &result->next, &type);
            if (!rc) {
                result->next.mount = xfs_node_mount(&result->directory, &result->next);
                if (!result->next.mount) return ENSAME;
                if (xfs_flags(result->next.mount) & PTOS_XFS_POSIX_XATTR_MODE)
                    type = xfs_mint_mode(type);
            }
        }
        if (rc == EFILNF && leaf)
            return E_OK;  /* Let the operation report a missing leaf or create it. */
        if (rc < 0)
            return rc == EFILNF && kind != XFS_STAT_PATH && kind != XFS_NOFOLLOW_PATH ?
                   EPTHNF : rc;

        if (type == XFS_IFLNK && !(leaf && (kind == XFS_VOLUME_PATH || kind == XFS_NOFOLLOW_PATH))) {
            WORD link_drive = -1;

            if (++links > XFS_LINK_LIMIT)
                return ELOOP;
            rc = xfs_expand_link(result, end);
            if (rc < 0)
                return rc;
            xfs_release_directory(&result->next);
            path = result->expanded;
            if (vfs_has_drive(path)) {
                link_drive = vfs_path_drive(result->drive,&path);
                if (!vfs_separator(*path) || (link_drive != result->drive &&
                    (!result->volume.id || link_drive != result->volume.id - 1))) return ENSAME;
            }
            if (vfs_separator(*path)) {
                rc = xfs_restart_at_root(process,result,&depth,link_drive);
                if (rc < 0) return rc;
            }
            continue;
        }

        if (leaf)
            return E_OK;
        if (type != XFS_IFDIR)
            return EPTHNF;

        if (display) {
            rc = xfs_display_component(result,parent,volume_name);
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
    if (kind == XFS_DIRECTORY_PATH) {
        rc = xfs_access(&result->directory, XFS_ACCESS_EXEC);
        if (rc < 0)
            return rc;
    }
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

#if CONF_WITH_VOLUMEFS
static LONG xfs_expand_device_alias(XFS_RESOLVED *result, const char **path)
{
    static const char prefix[] = "V:/dev/";
    const char *name = *path, *colon = strchr(name, ':');
    char *out, *component;

    if (!colon || colon - name < 2 || colon[1] || vfs_component_end(name) != colon + 1)
        return E_OK;
    if (colon - name >= VFS_NAME_MAX) return ERANGE;
    result->expanded = xfs_path_alloc(VFS_PATH_MAX + 1);
    if (!result->expanded) return ENSMEM;
    memcpy(result->expanded, prefix, sizeof(prefix) - 1);
    component = out = result->expanded + sizeof(prefix) - 1;
    for (; name < colon; name++)
        *out++ = *name >= 'A' && *name <= 'Z' ? *name + ('a' - 'A') : *name;
    *out = 0;
    if (!strcmp(component, "nul")) strcpy(component, "null");
    result->device_alias = TRUE;
    *path = result->expanded;
    return E_OK;
}
#endif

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
#if CONF_WITH_VOLUMEFS
    rc = xfs_expand_device_alias(result, &path);
    if (rc < 0) {
        xfs_release_path(result);
        return rc;
    }
#endif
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
#if CONF_WITH_VOLUMEFS
    if (rc >= 0 && !xfs_volume_live(&result->volume))
        rc = E_CHNG;
#endif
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

#if CONF_WITH_VOLUMEFS
LONG xfs_mount_label(const struct ptos_xfs_mount *mount, WORD device, char *label, WORD capacity, BOOL *mounted)
{
    XFS_DISK_FAILURE failure;
    XFS_DIRREF root = {0};
    LONG rc;

    if (mounted) *mounted = FALSE;
    if (!mount->driver->readlabel) return EFILNF;
    rc = XFS_TRY(xfs_root(mount,device,&root),&failure);
    if (mounted) *mounted = rc == E_OK;
    if (!rc) {
        rc = xfs_read_volume_label(ptos_xfs_dir_cookie(&root),label,capacity,&failure);
        xfs_release_directory(&root);
    }
    return rc;
}

LONG xfs_drive_label(WORD drive, char *label, WORD capacity, ULONG *generation)
{
    XFS_ALIAS binding = xfs_alias(drive);

    if (!binding.mount || binding.mount == volumefs_mount()) return EDRIVE;
    *generation = binding.generation;
    /* A drive with a label error still appears under its letter. */
    return label ? xfs_mount_label(binding.mount,binding.device,label,capacity,NULL) : E_OK;
}
#endif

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

static LONG xfs_try_fs_info(fcookie *cookie, const char *name, GEMDOS_FS_INFORMATION *info,
                            XFS_DISK_FAILURE *failure)
{
    return XFS_TRY(cookie->fs->fscntl(cookie,name,GEMDOS_FS_INFO,(long)(uintptr_t)info),failure);
}

LONG xfs_do_fs_info(const char *path, GEMDOS_FS_INFORMATION *info)
{
    XFS_RESOLVED target = {0};
    LONG rc = xfs_resolve_path(run,path,XFS_VOLUME_PATH,FALSE,&target);

    if (rc < 0) return rc;
    if (*target.name && !target.next.directory) rc = EFILNF;
    else {
        fcookie *cookie = ptos_xfs_dir_cookie(target.next.directory ? &target.next : &target.directory);
        const char *name = target.next.directory ? target.name : "";

        rc = cookie->fs->fscntl ?
            XFS_GUARD(xfs_try_fs_info(cookie,name,info,&_xfs_failure),
                      xfs_release_path(&target)) : EINVFN;
    }
    xfs_release_path(&target);
    return rc;
}

LONG xfs_do_label(const char *path, char *label, WORD capacity, BOOL write)
{
    LONG result = xfs_volume_call(path,0,label,capacity,write);

#if CONF_WITH_VOLUMEFS
    if (result == E_OK && write) xfs_retire_volume_cwds();
#endif
    return result;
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
#if CONF_WITH_VOLUMEFS
    if (binding.mount == volumefs_mount()) {
        const XFS_DIRTBL_ENTRY *cwd = xfs_cwd_entry(run,drive);

        if (cwd && cwd->volume.id && xfs_volume_live(&cwd->volume))
            return xfs_dfree(cwd->cwd.mount,ptos_xfs_dir_cookie(&cwd->cwd)->dev,buf);
    }
#endif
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

    if (!kproc_file_references_allowed(process))
        return EACCDN;
    rc = xfs_resolve_path(process, path, XFS_DIRECTORY_PATH, TRUE, &target);
    if (rc < 0)
        return rc;
    if (target.cached) {
        if (select_drive)
            PD_CURDRV(process) = target.drive;
    } else {
        rc = xfs_cwd_set(process, target.drive, target.binding.generation,
                         &target.directory, &target.spelling, select_drive,&target.volume);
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

static LONG xfs_claim_owner(XFS_FILE *file, UWORD mode, BOOL process_private, FTAB **out)
{
    FTAB *owner;

    if (process_files_managed(run)) {
        if (!kproc_file_references_allowed(run))
            return EACCDN;
        owner = fs_owner_create();
        if (!owner)
            return ENSMEM;
    } else
    {
        WORD i;

        for (i = 0; i < OPNFILES; i++)
            if (!sft[i].f_own)
                break;
        if (i == OPNFILES)
            return ENHNDL;
        if (!fs_sft_claim(i))
            return ENHNDL;
        owner = &sft[i];
        owner->f_own = run;
        owner->f_use = 1;
    }
    owner->f_open_mode = mode & MODE_FAC;
    owner->f_process_private = process_private;
    owner->f_ofd = NULL;
    owner->f_bios = 0;
    owner->f_xfs = file;
    *out = owner;
    return E_OK;
}

static LONG xfs_alloc_handle(XFS_FILE *file, UWORD mode, BOOL process_private,
                             UBYTE fd_flags, PROCESS_FD max_fd)
{
    FTAB *owner;
    LONG result = xfs_claim_owner(file, mode, process_private, &owner);

    if (result)
        return result;
    if (owner->f_dynamic) {
        PROCESS_FD descriptor = process_files_open_begin(run, owner, max_fd);

        if (descriptor < 0) {
            /* The caller still owns the provider file on failure. */
            fs_owner_discard(owner);
            return descriptor;
        }
        if ((mode & 0x70) == FO_DIRECTORY || (file->fp.flags & MODE_FSM)) {
            if (mode & FO_NOINHERIT) fd_flags |= GEMDOS_FD_CLOEXEC;
            if (mode & FO_CLOFORK) fd_flags |= GEMDOS_FD_CLOFORK;
        }
        if (process_files_open_end(run, descriptor, owner, fd_flags) != E_OK)
            panic("XFS descriptor publication revoked");
        return descriptor;
    }
    (void)fd_flags;
    result = owner - sft + NUMSTD;
    if (result > max_fd) {
        owner->f_xfs = NULL;
        owner->f_own = NULL;
        owner->f_use = 0;
        return ENHNDL;
    }
    return result;
}

LONG xfs_open_boot_config(WORD device, BOOL physical)
{
    XFS_RESOLVED target = {0};
    XFS_FILE *file;
    XFS_DISK_FAILURE failure;
    LONG rc;

    if (device < 0 || device >= XFS_BIO_DEVICE_COUNT || (!physical && !valid_alias(device)))
        return EDRIVE;
    target.drive = device;
    target.binding = physical ? (XFS_ALIAS){ .mount = xfs_block_mount(device), .device = device } :
                                xfs_alias(device);
    if (!target.binding.mount)
        return device < NUMFLOPPIES && !physical ? EFILNF : EDRIVE;
    rc = xfs_try_walk_path(run,"\\PTOS.INI",XFS_OPEN_PATH,FALSE,&target,&failure);
    if (rc >= 0) {
        rc = target.name[0] ?
             xfs_try_open(&target.directory,target.name,&target.next,RO_MODE,0,FALSE,FALSE,&file,&failure) :
             EFILNF;
    } else if (!physical && rc == EDRVNR && !target.directory.directory &&
               target.binding.device < NUMFLOPPIES && target.binding.mount == mint_fat_mount()) {
        /* An empty floppy drive supplies no boot configuration. */
        rc = EFILNF;
    }
    xfs_release_path(&target);
    if (rc < 0)
        return rc;
    rc = xfs_alloc_handle(file,RO_MODE,FALSE,0,INT16_MAX);
    if (rc < 0)
        xfs_close_file(file);
    return rc;
}

LONG xfs_publish_private_device(XFS_FILE *file)
{
    return xfs_publish_private_device_flags(file, 0);
}

LONG xfs_publish_private_device_flags(XFS_FILE *file, UBYTE fd_flags)
{
    return xfs_publish_file(file, TRUE, fd_flags, INT32_MAX);
}

LONG xfs_publish_file(XFS_FILE *file, BOOL process_private, UBYTE fd_flags, LONG max_fd)
{
    if (!process_files_managed(run)) return EACCDN;
    return xfs_alloc_handle(file, file->fp.flags, process_private, fd_flags, max_fd);
}
/* Consumes both descriptions on all paths. Publication and the caller's
 * resident copyout cannot yield on the boot CPU. */
LONG xfs_publish_device_pair(XFS_FILE *read, XFS_FILE *write, KPROC_USER_COPY *output,
                             UBYTE fd_flags, BOOL wide)
{
    FTAB *owners[2];
    LONG result = xfs_claim_owner(read, read->fp.flags, FALSE, &owners[0]);

    if (result)
        goto done;
    result = xfs_claim_owner(write, write->fp.flags, FALSE, &owners[1]);
    if (!result) {
        result = process_files_open_pair(run, owners, output, fd_flags, wide ? INT32_MAX : INT16_MAX, wide);
        if (!result)
            return E_OK;
        fs_owner_discard(owners[1]);
    }
    fs_owner_discard(owners[0]);
done:
    xfs_close_file(read);
    xfs_close_file(write);
    return result;
}

static LONG xfs_open_resolved(const char *path, UWORD mode, UWORD attr, BOOL create,
                              BOOL socket_name, BOOL executable, XFS_FILE **out)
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
    if (socket_name && !xfs_mount_has_backing_key(target.next.directory ?
                              target.next.mount : target.directory.mount)) {
        xfs_release_path(&target);
        return EOPNOTSUPP;
    }
#if CONF_WITH_VOLUMEFS
    /* A classic BIOS name always opened a bidirectional device. */
    if (target.device_alias && target.next.directory &&
        devfs_is_legacy_character(ptos_xfs_dir_cookie(&target.next)))
        mode = (mode & ~MODE_FAC) | RW_MODE;
#endif
    rc = XFS_GUARD(xfs_try_open(&target.directory, target.name, &target.next, mode, attr, create,
                                executable, out, &_xfs_failure),
                   xfs_release_path(&target));
    xfs_release_path(&target);
    return rc;
}

LONG xfs_open_description(const char *path, UWORD mode, UWORD attr, BOOL create, XFS_FILE **out)
{
    return xfs_open_resolved(path, mode, attr, create, FALSE, FALSE, out);
}

LONG xfs_open_program(const char *path, XFS_FILE **out)
{
    return xfs_open_resolved(path, RO_MODE, 0, FALSE, FALSE, TRUE, out);
}

LONG xfs_open_socket_name(const char *path, BOOL bind, XFS_FILE **out)
{
    UWORD mode = RW_MODE | XFS_DENY_NONE;

    if (bind)
        mode |= XFS_CREAT | XFS_EXCL;
    return xfs_open_resolved(path, mode, 0, FALSE, TRUE, FALSE, out);
}

static LONG xfs_open_path(const char *path, UWORD mode, UWORD attr, BOOL create, LONG max_fd)
{
    XFS_FILE *file;
    LONG rc;
    BOOL process_private = FALSE;

    rc = process_files_change_admission(run);
    if (rc < 0)
        return rc;
    rc = xfs_open_description(path, mode, attr, create, &file);
    if (rc < 0)
        return rc;
#if CONF_WITH_VOLUMEFS
    if (devfs_is_legacy_character(&file->fp.fc))
        mode = (mode & ~MODE_FAC) | (file->fp.flags & MODE_FAC);
#if CONF_WITH_CUIS
    process_private = devfs_is_keyboard(&file->fp.fc);
#endif
#endif
    rc = xfs_alloc_handle(file, mode, process_private, 0, max_fd);
    if (rc < 0) {
        XFS_CLEANUP_BEGIN(scope);
        xfs_close_file(file);
        XFS_CLEANUP_END(scope);
    }
    return rc;
}

static LONG open_dir_fd(const char *path, UWORD mode, LONG max_fd);

LONG xfs_do_open(const char *path, WORD mode)
{
    return xfs_do_open_bounded(path, mode, INT32_MAX);
}

LONG xfs_do_open_bounded(const char *path, WORD mode, LONG max_fd)
{
    if ((mode & 0x70) == FO_DIRECTORY)
        return open_dir_fd(path, mode, max_fd);
    return xfs_open_path(path, mode, 0, FALSE, max_fd);
}

LONG xfs_do_create(const char *path, UWORD attr, PROCESS_FD max_fd)
{
    return xfs_open_path(path, RW_MODE, attr, TRUE, max_fd);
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

static LONG xfs_stat_node(const XFS_DIRREF *node, GEMDOS_STAT64 *out)
{
    return xfs_stat64(ptos_xfs_dir_cookie(node), node->mount->extensions, out);
}

LONG xfs_do_stat64(const char *path, BOOL nofollow, GEMDOS_STAT64 *out)
{
    XFS_RESOLVED target = {0};
    LONG rc;

    if (!*path)
        return EFILNF;
    rc = xfs_resolve_path(run, path, nofollow ? XFS_NOFOLLOW_PATH : XFS_STAT_PATH,
                          FALSE, &target);
    if (rc < 0)
        return rc;
    if (target.next.directory || !target.name[0])
        rc = XFS_GUARD(XFS_TRY(xfs_stat_node(target.next.directory ? &target.next : &target.directory,
                                            out), &_xfs_failure),
                       xfs_release_path(&target));
    else
        rc = EFILNF;
    xfs_release_path(&target);
    return rc;
}

LONG xfs_do_permissions(const char *path, BOOL change_owner, UWORD mode_or_uid, UWORD gid)
{
    XFS_RESOLVED target = {0};
    const XFS_DIRREF *node;
    LONG rc;

    if (!*path)
        return EFILNF;
    rc = xfs_resolve_path(run, path, change_owner ? XFS_NOFOLLOW_PATH : XFS_STAT_PATH, FALSE, &target);
    if (rc < 0)
        return rc;
    node = target.next.directory ? &target.next : &target.directory;
    if (target.next.directory || !target.name[0])
        rc = XFS_GUARD(XFS_TRY(change_owner ? xfs_chown(node, mode_or_uid, gid) :
                                             xfs_chmode(node, mode_or_uid), &_xfs_failure),
                       xfs_release_path(&target));
    else
        rc = EFILNF;
    xfs_release_path(&target);
    return rc;
}

static LONG symlink_node(XFS_DIRREF *node, const char *name, const char *target)
{
    fcookie *cookie = ptos_xfs_dir_cookie(node);
    long result;

    if (!cookie->fs->symlink)
        return EINVFN;
    result = xfs_access(node, XFS_ACCESS_WRITE | XFS_ACCESS_EXEC);
    if (result < 0)
        return result;
    result = cookie->fs->symlink(cookie, name, target);
    return result < INT32_MIN || result > INT32_MAX ? EOVERFLOW : (LONG)result;
}

LONG xfs_do_symlink(const char *target, const char *path)
{
    XFS_RESOLVED link = {0};
    LONG rc = xfs_resolve_path(run, path, XFS_PARENT_PATH, FALSE, &link);

    if (rc < 0)
        return rc;
    rc = XFS_GUARD(XFS_TRY(symlink_node(&link.directory, link.name, target), &_xfs_failure),
                   xfs_release_path(&link));
    xfs_release_path(&link);
    return rc;
}

LONG xfs_do_readlink(const char *path, char *out, WORD capacity)
{
    XFS_RESOLVED link = {0};
    LONG rc = xfs_resolve_path(run, path, XFS_NOFOLLOW_PATH, FALSE, &link);

    if (rc < 0)
        return rc;
    if (link.next.directory)
        rc = XFS_GUARD(XFS_TRY(xfs_readlink(&link.next, out, capacity), &_xfs_failure),
                       xfs_release_path(&link));
    else
        rc = link.name[0] ? EFILNF : EACCDN;
    xfs_release_path(&link);
    return rc;
}

static LONG xfs_try_rename_target(const char *path, XFS_RESOLVED *target,
                                  XFS_DISK_FAILURE *failure)
{
    return XFS_TRY(xfs_resolve_path(run, path, XFS_PARENT_PATH, FALSE, target), failure);
}

static LONG hardlink_node(XFS_RESOLVED *from, XFS_RESOLVED *to)
{
    fcookie *source = ptos_xfs_dir_cookie(&from->directory);
    fcookie *dest = ptos_xfs_dir_cookie(&to->directory);
    long rc;

    if (!from->name[0] || !to->name[0])
        return EACCDN;
    if (source->fs != dest->fs || source->dev != dest->dev)
        return ENSAME;
    if (!source->fs->hardlink)
        return EINVFN;
    rc = xfs_access(&to->directory,XFS_ACCESS_WRITE | XFS_ACCESS_EXEC);
    if (rc < 0)
        return rc;
    rc = source->fs->hardlink(source,from->name,dest,to->name);
    return rc < INT32_MIN || rc > INT32_MAX ? EOVERFLOW : (LONG)rc;
}

LONG xfs_do_hardlink(const char *source, const char *dest)
{
    XFS_RESOLVED from = {0}, to = {0};
    LONG rc = xfs_resolve_path(run,source,XFS_PARENT_PATH,FALSE,&from);

    if (rc < 0)
        return rc;
    rc = XFS_GUARD(xfs_try_rename_target(dest,&to,&_xfs_failure),xfs_release_path(&from));
    if (rc >= 0) {
        rc = XFS_GUARD(XFS_TRY(hardlink_node(&from,&to),&_xfs_failure),
                       xfs_release_path(&from); xfs_release_path(&to));
        xfs_release_path(&to);
    }
    xfs_release_path(&from);
    return rc;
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
#if CONF_WITH_VOLUMEFS
        else if (!xfs_volume_live(&old.volume))
            rc = E_CHNG;
#endif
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
                      ULONG flags, WORD name_capacity)
{
    const struct ptos_xfs_extensions *ext = dir->mount->extensions;
    char alias[13] = "", utf8[37] = "";
    XATTR attr = {0};
    XFS_RECORD *record;
    ULONG ino = 0;
    STAT wide;
    const STAT *full = NULL;
    const char *name;
    BOOL short_mode = xfs_dir_short(dir);
    LONG rc;
    rc = peek_record(dir, pending);
    if (rc < 0) return rc;
    record = *pending;
    if (name_capacity && record->length > name_capacity) return ERANGE;
    name = record->name;
    if (!short_mode) {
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
    if (short_mode) {
        LONG converted = vfs_atari_to_utf8(name, record->canonical, sizeof(record->canonical));
        if (converted < 0) return converted;
        name = record->canonical;
    }
    return dent_record(record->wire, name, utf8, ino, indexed, short_mode, &attr,
                       (flags & DENT_STAT) != 0, rc, full);
}

void xfs_proc_exit(PD *r)
{
    ULONG i;
    UBYTE slots[NUMCURDIR];
    /* Unpublish the entire namespace before the first release callback. */
    memcpy(slots, PD_CURDIR(r), sizeof(slots));
    memset(PD_CURDIR(r), 0, sizeof(slots));
    for (i = 0; i < NUMCURDIR; i++) xfs_dirtbl_release(slots[i]);
}

void xfs_shutdown_cwds(void)
{
    WORD i;

    /* No process can install another current directory after shutdown admission. */
    for (i = 1; i < XFS_MAX_CWD; i++)
        if (xfs_dirtbl[i].cwd.mount)
            xfs_invalidate_cwd(&xfs_dirtbl[i]);
}

void xfs_invalidate_block_drive(const struct ptos_xfs_mount *mount, WORD drive)
{
    const XFS_ALIAS *root = &xfs_aliases[ROOTFS_DRIVE];
    ULONG i;

    if (root_requires_media && root->mount == mount && root->device == drive)
        root_detached = TRUE;
    for (i = 1; i < XFS_MAX_CWD; i++) {
        XFS_DIRTBL_ENTRY *entry = &xfs_dirtbl[i];
        XFS_ALIAS binding;

        if (!entry->cwd.mount)
            continue;
        binding = xfs_aliases[entry->drive];
        if ((binding.mount == mount && binding.device == drive) ||
            (entry->cwd.mount == mount && ptos_xfs_dir_cookie(&entry->cwd)->dev == drive))
            xfs_invalidate_cwd(entry);
    }
#if CONF_WITH_VOLUMEFS
    xfs_retire_volume_cwds();
#endif
}


void xfs_invalidate_fat_drive(WORD drive)
{
    xfs_invalidate_block_drive(mint_fat_mount(),drive);
}

void xfs_retire_block_mounts(WORD drive)
{
#if CONF_WITH_EXT2
    ext2_retire(drive);
#endif
    mint_fat_retire(drive);
    xfs_invalidate_fat_drive(drive);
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

/* Driver calls can reenter GEMDOS and close the last descriptor. Defer group
 * exit through cursor completion and final unpin, including on disk errors.
 * The enclosing GEMDOS boundary delivers cancellation after its own cleanup. */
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

/* A directory DEVDRV has an ordinary open-file lifetime and no byte I/O.
 * Its cookie, pending provider entry and cursor live until the last pin. */
typedef struct {
    XFS_DIRREF dir;
    XFS_RECORD *pending;
    BOOL indexed, eof;
    LONG deferred;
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
    rc = process_files_change_admission(run);
    if (rc < 0) return rc;
    rc = xfs_check_cwd(&stream->dir);
    if (!rc) rc = xfs_rewinddir(&stream->dir);
    if (!rc) {
        if (stream->pending)
            consume_record(stream->pending);
        stream->eof = FALSE;
        stream->deferred = 0;
    }
    return rc;
}

static const DEVDRV dirfd_device = { .close = dirfd_close, .lseek = dirfd_seek };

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
    file->fp.dev = (DEVDRV *)&dirfd_device;
    file->fp.links = 1;
    file->fp.devinfo = (long)stream;
    return file;
}

/* The caller holds a staged reference to the source description. A regular
 * file is inherited normally. A directory gets a new staged SFT owner. */
LONG xfs_fork_directory(const FS_HANDLE *handle, KPROC *target, FS_FILE_REFERENCE *out)
{
    XFS_FILE *original = handle->slot->f_xfs, *file;
    DENT_STREAM *source, *copy;
    XFS_DISK_FAILURE failure;
    LONG rc;
    FTAB *owner;

    if (!original || original->fp.dev != &dirfd_device) return E_OK;
    if (original->io_busy) return EACCDN;
    file = dirfd_new();
    if (!file) return ENSMEM;
    source = (DENT_STREAM *)original->fp.devinfo;
    copy = (DENT_STREAM *)file->fp.devinfo;
    original->io_busy = handle->slot->f_io_busy = TRUE;
    rc = XFS_TRY(xfs_clone_directory(&source->dir, &copy->dir), &failure);
    if (!rc) rc = clone_pending(source->pending, &copy->pending, &failure);
    copy->eof = source->eof;
    copy->indexed = source->indexed;
    copy->deferred = source->deferred;
    if (!rc) rc = XFS_TRY(xfs_check_cwd(&source->dir), &failure);
    original->io_busy = handle->slot->f_io_busy = FALSE;
    if (!rc && !kproc_live_pd(target))
        rc = EACCDN;
    if (!rc)
        rc = xfs_claim_owner(file, FO_DIRECTORY, FALSE, &owner);
    if (rc < 0) {
        xfs_close_file(file);
        if (failure.raised && failure.code == E_CHNG) fs_media_changed(failure.drive);
        return rc;
    }
    if (fs_reference_unpublish(owner, owner->f_incarnation, out))
        panic("cannot stage new directory description");
    return E_OK;
}

static LONG open_dir_fd(const char *path, UWORD mode, LONG max_fd)
{
    XFS_DIRREF owned = {0};
    DENT_STREAM *stream;
    XFS_FILE *file;
    PD *pd = run;
    PROCESS_FILES *table = kproc_files(pd);
    LONG rc;
    rc = process_files_change_admission(pd);
    if (rc < 0)
        return rc;
    if ((mode & ~(FO_NOINHERIT | FO_SHORTNAME | FO_CLOFORK)) != FO_DIRECTORY)
        return EACCDN;
    if (mode & (FO_NOINHERIT | FO_CLOFORK)) {
        if (!process_files_managed(run))
            return EINVFN;
    }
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
    if (run != pd || kproc_files(pd) != table || !directory_owner_live(table, pd)) {
        xfs_close_file(file);
        return EACCDN;
    }
    rc = xfs_alloc_handle(file, mode, FALSE, 0, max_fd);
    if (rc < 0)
        xfs_close_file(file);
    return rc;
}

static LONG dirfd_record(DENT_STREAM *stream, ULONG flags)
{
    LONG rc = xfs_check_cwd(&stream->dir);
    if (rc < 0 || stream->eof) return rc;
    rc = next_dent(&stream->dir, &stream->pending, stream->indexed, flags, flags >> 16);
    if (rc == ENMFIL) {
        stream->eof = TRUE;
        return 0;
    }
    if (rc > 0) {
        LONG status = xfs_check_cwd(&stream->dir);
        if (status < 0) return status;
    }
    return rc;
}

/* Keep the disk-error jump buffer outside the loop owning byte progress. */
static LONG try_dirfd_record(DENT_STREAM *stream, ULONG flags, XFS_DISK_FAILURE *failure)
{
    return XFS_TRY(dirfd_record(stream, flags), failure);
}

static LONG read_dir_fd(DENT_STREAM *stream, void *data, ULONG size, ULONG flags,
                        DIR_EMIT_ENTRY emit, XFS_DISK_FAILURE *failure)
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
            LONG error = emit(data, stream->pending->wire, rc);
            if (error) { rc = error; break; }
        }
        done += rc;
        consume_record(stream->pending);
        if (flags & DENT_SINGLE) break;
    }
    return done ? (LONG)done : rc;
}

static LONG read_directory(PROCESS_FD fd, void *data, ULONG size, ULONG flags,
                           DIR_EMIT_ENTRY emit, BOOL valid_buffer)
{
    FS_HANDLE handle;
    XFS_FILE *file;
    XFS_DISK_FAILURE failure = {0};
    LONG rc = fs_handle_lookup(fd, &handle);
    if (rc < 0) return rc;
    if (handle.bios || !(file = handle.slot->f_xfs) || file->fp.dev != &dirfd_device)
        return EPTHNF;
    rc = process_files_change_admission(run);
    if (rc < 0) return rc;
    if (flags & ~(DENT_SHORTNAME | DENT_STAT | DENT_SINGLE |
                  ((flags & DENT_SINGLE) ? DENT_NAME_LIMIT(INT16_MAX) : 0))) return EINVAL;
    if (!size || size > INT32_MAX) return ERANGE;
    if (!valid_buffer)
        return EIMBA;
    rc = XFS_FILE_CALL(&handle, read_dir_fd((DENT_STREAM *)file->fp.devinfo,
                                            data, size, flags, emit, &failure));
    /* Cache and media retirement can revoke descriptors. Release the I/O
     * pin and preserve the count of previously committed records first. */
    if (failure.raised && failure.code == E_CHNG)
        fs_media_changed(failure.drive);
    return rc;
}

static LONG copy_dent_to_user(void *data, const UBYTE *record, LONG bytes)
{
    uintptr_t *address = data;
    LONG rc = kproc_copy_to_user_checked(*address, record, bytes);
    if (!rc) *address += bytes;
    return rc;
}

LONG xfs_dreadents(PROCESS_FD fd, uintptr_t address, ULONG size, ULONG flags)
{
    BOOL valid = address && address <= UINT32_MAX && size - 1 <= UINT32_MAX - address;
    return read_directory(fd, &address, size, flags, copy_dent_to_user, valid);
}

/* Boot and VDI consume one record in kernel memory before returning to a visitor. */
LONG xfs_read_kernel_entry(PROCESS_FD fd, WORD capacity, DIR_EMIT_ENTRY emit, void *data)
{
    LONG rc = read_directory(fd, data, PTOS_DENT_MAX,
                             DENT_SINGLE | DENT_STAT | DENT_NAME_LIMIT(capacity), emit, TRUE);
    return rc > 0 ? E_OK : rc == 0 ? ENMFIL : rc;
}

static LONG stat_description(XFS_FILE *file, GEMDOS_STAT64 *out)
{
    if (file->fp.dev == &dirfd_device) {
        DENT_STREAM *stream = (DENT_STREAM *)file->fp.devinfo;
        LONG rc = xfs_check_cwd(&stream->dir);
        return rc < 0 ? rc : xfs_stat_node(&stream->dir, out);
    }
    return xfs_file_stat64(file, out);
}

LONG xfs_fd_stat64(PROCESS_FD fd, GEMDOS_STAT64 *out)
{
    FS_HANDLE handle;
    LONG rc = fs_handle_lookup(fd, &handle);
    if (rc < 0)
        return rc;
    if (handle.bios) {
        out->mode = 0020666; /* character device */
        out->links = 1;
        return E_OK;
    }
    if (!handle.slot->f_xfs)
        return EINVFN;
    return XFS_FILE_CALL(&handle, stat_description(handle.slot->f_xfs, out));
}

LONG xfs_handle_read(const FS_HANDLE *handle, LONG len, UBYTE *buf)
{
    return XFS_FILE_CALL(handle, xfs_read(handle->slot->f_xfs, len, buf));
}

LONG xfs_handle_write(const FS_HANDLE *handle, LONG len, const UBYTE *buf)
{
    return XFS_FILE_CALL(handle, xfs_write(handle->slot->f_xfs, len, buf));
}

BOOL xfs_handle_is_pty_slave(const FS_HANDLE *handle)
{
#if CONF_WITH_VOLUMEFS
    XFS_FILE *file = handle->slot->f_xfs;

    return file && file->fp.dev == &pty_slave_device;
#else
    UNUSED(handle);
    return FALSE;
#endif
}

LONG xfs_handle_pty_bios_input_status(const FS_HANDLE *handle)
{
#if CONF_WITH_VOLUMEFS
    return pty_bios_input_status(&handle->slot->f_xfs->fp);
#else
    UNUSED(handle);
    return 0;
#endif
}

LONG xfs_handle_pty_bios_read(const FS_HANDLE *handle, UBYTE *byte)
{
#if CONF_WITH_VOLUMEFS
    return XFS_FILE_CALL(handle, pty_bios_read(&handle->slot->f_xfs->fp, byte));
#else
    UNUSED(handle);
    UNUSED(byte);
    return EINVFN;
#endif
}

LONG xfs_handle_pty_bios_output(const FS_HANDLE *handle, UBYTE byte, BOOL status)
{
#if CONF_WITH_VOLUMEFS
    return XFS_FILE_CALL(handle, pty_bios_output(&handle->slot->f_xfs->fp, byte, status));
#else
    UNUSED(handle);
    UNUSED(byte);
    UNUSED(status);
    return EINVFN;
#endif
}

LONG xfs_handle_user_transfer(const FS_HANDLE *handle, BOOL write, LONG len, void *buf)
{
    if (xfs_has_user_transfer(handle->slot->f_xfs))
        return XFS_FILE_CALL(handle, xfs_user_transfer(handle->slot->f_xfs, write, buf, len));
    return write ? xfs_handle_write(handle, len, buf) : xfs_handle_read(handle, len, buf);
}

static LONG xfs_stream_read_line(XFS_FILE *file, UBYTE *line, unsigned limit)
{
    unsigned count = 0;
    BOOL terminal = file->type == XFS_IFCHR;

    while (count < limit && xfs_read(file, 1, &line[count + 1]) == 1) {
        UBYTE ch = line[count + 1];

        if (ch == '\r' || (terminal && ch == '\n')) {
            /* A terminal delivers one Enter byte. Redirected DOS files
             * and pipes continue consuming both bytes of CRLF. */
            if (!terminal) {
                UBYTE discard;

                xfs_read(file, 1, &discard);
            }
            line[count + 1] = '\r';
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

LONG xfs_handle_seek(const FS_HANDLE *handle, LONG n, WORD flg)
{
    return XFS_FILE_CALL(handle, xfs_seek(handle->slot->f_xfs, n, flg));
}

LONG xfs_handle_eof(const FS_HANDLE *handle)
{
    XFS_FILE *file = handle->slot->f_xfs;

    if (xfs_has_user_transfer(file))
        return (file->fp.flags & MODE_FAC) == WO_MODE ||
               !(xfs_ready(file, FS_READY_READ) & FS_READY_READ);
    return XFS_FILE_CALL(handle, xfs_file_eof(handle->slot->f_xfs));
}

LONG xfs_handle_datime(const FS_HANDLE *handle, UWORD *time, UWORD *date, WORD wrt)
{
    return XFS_FILE_CALL(handle, xfs_file_datime(handle->slot->f_xfs, time, date, wrt));
}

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
