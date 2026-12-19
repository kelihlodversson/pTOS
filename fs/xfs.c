/* Native FILESYS and DEVDRV operations for the GEMDOS namespace and SFT.
 * GPL version 2 or later. See doc/license.txt. */
#include "emutos.h"
#include "xfs.h"
#if CONF_WITH_XFS_BIO
#include "xfs_bio_disk.h"
#endif
#include "bdosstub.h"
#include "fpipe.h"
#include "fs.h"
#include "gemerror.h"
#include "kheap.h"
#include "kproc.h"
#include "mem.h"
#include "string.h"
#include "xfs_disk.h"
#include "xfs_time.h"
#include "xfs_buffer.h"

/* One independently owned cookie per directory owner. The search's cookie
 * keeps its native cursor in that DIR. */
typedef struct xfs_directory {
    DIR dir;
    UWORD references;
    BOOL opened;
} XFS_DIRECTORY;

#if !CONF_WITH_KHEAP
typedef char XFS_DIRECTORY_fits_osmem[(sizeof(XFS_DIRECTORY) <= OSM_PAYLOAD_BYTES) ? 1 : -1];
typedef char XFS_FILE_fits_osmem[(sizeof(XFS_FILE) <= OSM_PAYLOAD_BYTES) ? 1 : -1];
#endif

static LONG xfs_result(long result)
{
    return result < INT32_MIN || result > INT32_MAX ? ERANGE : (LONG)result;
}

LONG xfs_sync_driver(FILESYS *driver)
{
    XFS_DISK_FAILURE failure;
    return XFS_TRY(xfs_result(driver->sync()), &failure);
}

#if CONF_WITH_MFASTCALL
/* The m68k SDK reads indirect cdecl pointer results in A0 in a
 * fastcall function. The XFS stack ABI returns them in D0. */
FILESYS *ptos_xfs_call_init(PTOS_XFS_INIT init, struct kerinfo *services);
DEVDRV *ptos_xfs_call_getdev(DEVDRV * _cdecl (*getdev)(fcookie *, long *),
                            fcookie *cookie, long *special);
void * _cdecl ptos_xfs_cdecl_kmalloc(ulong bytes);
void _cdecl ptos_xfs_cdecl_kfree(void *address);
#endif
void *ptos_xfs_alloc(ulong bytes)
{
#if CONF_WITH_KHEAP
    return bytes <= UINT32_MAX ? kalloc((ULONG)bytes) : NULL;
#else
    return bytes && bytes <= OSM_PAYLOAD_BYTES ? xmgetblk(MEMTYPE_XFS) : NULL;
#endif
}

void ptos_xfs_free(void *address)
{
#if CONF_WITH_KHEAP
    kfree(address);
#else
    if (address)
        xmfreblk(address);
#endif
}

/* These are also the C targets of the m68k stack-ABI veneers. */
void *ptos_xfs_kmalloc(ulong bytes)
{
    return xfs_buffer_alloc(bytes);
}

void ptos_xfs_kfree(void *buffer)
{
    xfs_buffer_free(buffer);
}

FILESYS *ptos_xfs_init_driver(PTOS_XFS_INIT init)
{
    static struct kerinfo services;
    static const struct kerinfo initial = {
        .default_perm = 0666,
#if CONF_WITH_XFS_BIO
        /* The MiNT ABI declares the read-only BIO service vector mutable. */
        .bio = (struct bio *)&ptos_bio,
#endif
#if CONF_WITH_MFASTCALL
        .kmalloc = ptos_xfs_cdecl_kmalloc,
        .kfree = ptos_xfs_cdecl_kfree
#else
        .kmalloc = ptos_xfs_kmalloc,
        .kfree = ptos_xfs_kfree
#endif
    };

    if (!services.kmalloc)
        services = initial;

#if CONF_WITH_MFASTCALL
    return init ? ptos_xfs_call_init(init, &services) : NULL;
#else
    return init ? init(&services) : NULL;
#endif
}

#define XFS_HAS(ext, field) ((ext) && (ext)->size >= \
                            offsetof(struct ptos_xfs_extensions, field) + sizeof((ext)->field))

static UWORD xfs_extension_flags(const struct ptos_xfs_extensions *ext)
{
    return XFS_HAS(ext, flags) ? ext->flags : 0;
}

UWORD xfs_flags(const struct ptos_xfs_mount *mount)
{
    return xfs_extension_flags(mount->extensions);
}

static BOOL xfs_stream_io(const XFS_FILE *description)
{
    return description->type != XFS_IFBLK &&
           (xfs_extension_flags(description->extensions) & PTOS_XFS_STREAM_IO);
}

BOOL xfs_concurrent_io(const XFS_FILE *description)
{
    return xfs_stream_io(description) &&
           (xfs_extension_flags(description->extensions) & PTOS_XFS_CONCURRENT_IO);
}

BOOL xfs_has_user_transfer(const XFS_FILE *description)
{
    const struct ptos_xfs_extensions *ext = description->extensions;

    return description->type != XFS_IFBLK && XFS_HAS(ext, user_transfer) && ext->user_transfer;
}

LONG xfs_user_transfer(XFS_FILE *description, BOOL write, const void *buf, LONG len)
{
    FILEPTR *file = &description->fp;
    UWORD mode = file->flags & MODE_FAC;
    uintptr_t address = (uintptr_t)buf;
    long result;

    if (mode == (write ? RO_MODE : WO_MODE))
        return EACCDN;
    if (len < 0)
        return ERANGE;
    if (len && (!address || address > UINT32_MAX || (ULONG)len - 1 > UINT32_MAX - address))
        return EIMBA;
    result = description->extensions->user_transfer(file, write, (ULONG)address, len);
    return result > len ? EGENRL : xfs_result(result);
}

fcookie *ptos_xfs_dir_cookie(const XFS_DIRREF *ref)
{
    return &ref->directory->dir.fc;
}

BOOL xfs_dir_short(const XFS_DIRREF *ref)
{
    return ref->directory->dir.flags == TOS_SEARCH;
}

static LONG xfs_release(fcookie *cookie)
{
    return cookie->fs && cookie->fs->release ? xfs_result(cookie->fs->release(cookie)) : E_OK;
}

static LONG xfs_validate(FILESYS *driver, fcookie *cookie)
{
    if (cookie->fs == driver)
        return E_OK;
    xfs_release(cookie);
    return ENSAME;
}

static LONG xfs_dup(fcookie *source, fcookie *target)
{
    FILESYS *driver = source->fs;
    LONG rc;

    if (!driver->dupcookie) {
        *target = *source; /* Admitted only when there is no release right. */
        return E_OK;
    }
    rc = xfs_result(driver->dupcookie(target, source));
    return rc < 0 ? rc : xfs_validate(driver, target);
}

static LONG xfs_wrap_directory(const struct ptos_xfs_mount *mount, fcookie *owned, XFS_DIRREF *out)
{
    XFS_DIRECTORY *directory = ptos_xfs_alloc(sizeof(*directory));

    if (!directory) {
        xfs_release(owned);
        return ENSMEM;
    }
    memset(directory, 0, sizeof(*directory));
    directory->references = 1;
    directory->dir.fc = *owned;
    *out = (XFS_DIRREF){ mount, directory };
    return E_OK;
}

LONG xfs_root(const struct ptos_xfs_mount *mount, WORD drive, XFS_DIRREF *out)
{
    FILESYS *driver = mount->driver;
    fcookie root = {0};
    LONG rc = xfs_result(driver->root(drive, &root));

    if (rc >= 0)
        rc = xfs_validate(driver, &root);
    return rc < 0 ? rc : xfs_wrap_directory(mount, &root, out);
}

static LONG xfs_lookup_component(fcookie *dir, const char *name, fcookie *out)
{
    LONG rc = xfs_result(dir->fs->lookup(dir, name, out));

    return rc < 0 ? rc : xfs_validate(dir->fs, out);
}

static LONG xfs_try_getxattr(fcookie *cookie, XATTR *attr, XFS_DISK_FAILURE *failure)
{
    return XFS_TRY(xfs_result(cookie->fs->getxattr(cookie, attr)), failure);
}

typedef struct {
    UWORD mode;
    ULONG uid, gid;
} XFS_PERMISSIONS;

static LONG xfs_permissions(fcookie *cookie, const struct ptos_xfs_extensions *ext,
                            const XATTR *known, XFS_PERMISSIONS *out)
{
    XATTR basic;
    LONG rc;

    if (xfs_extension_flags(ext) & PTOS_XFS_STAT64_IDS) {
        STAT wide = {0};
        if (!cookie->fs->stat64)
            return EINVFN;
        rc = xfs_result(cookie->fs->stat64(cookie,&wide));
        if (rc < 0)
            return rc;
        if (wide.uid > UINT32_MAX || wide.gid > UINT32_MAX || wide.mode > UINT16_MAX)
            return EOVERFLOW;
        *out = (XFS_PERMISSIONS){wide.mode,wide.uid,wide.gid};
        return E_OK;
    }
    if (!known) {
        rc = xfs_result(cookie->fs->getxattr(cookie,&basic));
        if (rc < 0)
            return rc;
        known = &basic;
    }
    *out = (XFS_PERMISSIONS){known->mode,known->uid,known->gid};
    return E_OK;
}

static LONG xfs_try_permissions(fcookie *cookie, const struct ptos_xfs_extensions *ext,
                                const XATTR *known, XFS_PERMISSIONS *out,
                                XFS_DISK_FAILURE *failure)
{
    return XFS_TRY(xfs_permissions(cookie,ext,known,out),failure);
}

static BOOL xfs_group_member(const KPROC_CREDENTIALS *credentials, ULONG gid)
{
    return gid <= UINT16_MAX && kproc_group_member(credentials,(UWORD)gid);
}

static LONG xfs_mode_access(const XFS_PERMISSIONS *attr, const KPROC_CREDENTIALS *credentials, UWORD access)
{
    if (!credentials->user.effective)
        return E_OK;
    if (credentials->user.effective == attr->uid)
        access <<= 6;
    else if (xfs_group_member(credentials,attr->gid))
        access <<= 3;
    return (attr->mode & access) == access ? E_OK : EACCDN;
}

static LONG xfs_cookie_access(const struct ptos_xfs_extensions *ext, fcookie *cookie, UWORD access)
{
    KPROC_CREDENTIALS credentials;
    XFS_PERMISSIONS attr;
    LONG rc;

    if (!(xfs_extension_flags(ext) & PTOS_XFS_MODE_PERMISSIONS) ||
        !kproc_credentials(run, &credentials) || !credentials.user.effective)
        return E_OK;
    rc = xfs_permissions(cookie,ext,NULL,&attr);
    return rc < 0 ? rc : xfs_mode_access(&attr, &credentials, access);
}

LONG xfs_access(const XFS_DIRREF *node, UWORD access)
{
    return xfs_cookie_access(node->mount->extensions, ptos_xfs_dir_cookie(node), access);
}

static UWORD xfs_creation_mode(const struct ptos_xfs_mount *mount, BOOL directory)
{
    const struct ptos_xfs_extensions *ext = mount->extensions;
    KPROC_CREDENTIALS credentials;
    UWORD mode = directory ? 0777 : 0666;

    if (XFS_HAS(ext, creation_mode) && ext->creation_mode)
        mode = ext->creation_mode(directory);
    if ((xfs_flags(mount) & PTOS_XFS_MODE_PERMISSIONS) && kproc_credentials(run, &credentials))
        mode &= ~credentials.umask;
    return mode;
}

LONG xfs_chmode(const XFS_DIRREF *node, UWORD mode)
{
    fcookie *cookie = ptos_xfs_dir_cookie(node);
    KPROC_CREDENTIALS credentials = {0};
    XFS_PERMISSIONS attr;
    LONG rc;

    if ((xfs_flags(node->mount) & (PTOS_XFS_MODE_PERMISSIONS | PTOS_XFS_FIXED_MODE)) !=
        PTOS_XFS_MODE_PERMISSIONS || !cookie->fs->chmode)
        return EINVFN;
    rc = xfs_permissions(cookie,node->mount->extensions,NULL,&attr);
    if (rc < 0)
        return rc;
    (void)kproc_credentials(run, &credentials);
    if (credentials.user.effective && credentials.user.effective != attr.uid)
        return EACCDN;
    /* Directory setgid and sticky bits affect namespace operations only. */
    mode &= (xfs_mint_mode(attr.mode) & XFS_IFMT) == XFS_IFDIR ? 03777 : 0777;
    if (credentials.user.effective && !xfs_group_member(&credentials, attr.gid))
        mode &= ~02000;
    return xfs_result(cookie->fs->chmode(cookie, mode));
}

LONG xfs_chown(const XFS_DIRREF *node, UWORD uid, UWORD gid)
{
    fcookie *cookie = ptos_xfs_dir_cookie(node);
    KPROC_CREDENTIALS credentials = {0};
    XFS_PERMISSIONS attr;
    LONG rc;
    ULONG requested_uid, requested_gid;
    BOOL wide = xfs_flags(node->mount) & PTOS_XFS_STAT64_IDS;

    if ((xfs_flags(node->mount) & (PTOS_XFS_MODE_PERMISSIONS | PTOS_XFS_FIXED_MODE)) !=
        PTOS_XFS_MODE_PERMISSIONS || !cookie->fs->chown)
        return EINVFN;
    rc = xfs_permissions(cookie,node->mount->extensions,NULL,&attr);
    if (rc < 0)
        return rc;
    (void)kproc_credentials(run, &credentials);
    requested_uid = uid == KPROC_ID_UNCHANGED ? attr.uid : uid;
    requested_gid = gid == KPROC_ID_UNCHANGED ? attr.gid : gid;
    if (credentials.user.effective &&
        (credentials.user.effective != attr.uid || requested_uid != attr.uid ||
         (requested_gid != attr.gid && !xfs_group_member(&credentials,requested_gid))))
        return EACCDN;
    return xfs_result(cookie->fs->chown(cookie,
                      wide && uid == KPROC_ID_UNCHANGED ? -1 : (int)requested_uid,
                      wide && gid == KPROC_ID_UNCHANGED ? -1 : (int)requested_gid));
}

LONG xfs_retain_directory(const XFS_DIRREF *source, XFS_DIRREF *out)
{
    if (source->directory->references == 0xffff)
        return ENSMEM;
    source->directory->references++;
    *out = *source;
    return E_OK;
}

LONG xfs_duplicate_directory(const XFS_DIRREF *dir, XFS_DIRREF *out)
{
    fcookie owned = {0};
    LONG rc = xfs_dup(ptos_xfs_dir_cookie(dir), &owned);

    return rc < 0 ? rc : xfs_wrap_directory(dir->mount, &owned, out);
}

/* Namespace walks may cross into a registered mount. Its identity is
 * checked by the namespace before the returned node is used further. */
LONG xfs_lookup_node(const XFS_DIRREF *dir, const char *name, XFS_DIRREF *out, UWORD *type)
{
    fcookie *parent = ptos_xfs_dir_cookie(dir);
    fcookie child = {0};
    XATTR attr;
    LONG rc = xfs_result(parent->fs->lookup(parent, name, &child));

    if (rc < 0)
        return rc;
    if (!child.fs || !child.fs->getxattr) {
        xfs_release(&child);
        return EINVFN;
    }
    rc = XFS_GUARD(xfs_try_getxattr(&child, &attr, &_xfs_failure), xfs_release(&child));
    if (rc < 0) {
        xfs_release(&child);
        return rc;
    }
    *type = attr.mode & XFS_IFMT;
    return xfs_wrap_directory(dir->mount, &child, out);
}

LONG xfs_readlink(const XFS_DIRREF *node, char *out, int size)
{
    fcookie *cookie = ptos_xfs_dir_cookie(node);
    LONG rc;

    if (!cookie->fs->readlink)
        return EINVFN;
    memset(out, 0xff, size);
    rc = xfs_result(cookie->fs->readlink(cookie, out, size));
    if (rc < 0)
        return rc;
    if (!memchr(out, 0, size))
        return ERANGE;
    return *out ? E_OK : EPTHNF;
}

LONG xfs_close_directory(XFS_DIRREF *ref)
{
    XFS_DIRECTORY *directory = ref->directory;
    LONG rc = E_OK, released;

    *ref = (XFS_DIRREF){ NULL, NULL };
    if (--directory->references)
        return E_OK;
    if (directory->opened)
        rc = xfs_result(directory->dir.fc.fs->closedir(&directory->dir));
    released = xfs_release(&directory->dir.fc);
    ptos_xfs_free(directory);
    return rc < 0 ? rc : released;
}

void xfs_release_directory(XFS_DIRREF *ref)
{
    xfs_close_directory(ref);
}

static LONG xfs_stat(fcookie *fc, const struct ptos_xfs_extensions *ext, XFS_DOS_ATTR *out)
{
    XATTR attr;
    LONG rc;

    if (!fc->fs || !fc->fs->getxattr)
        return EINVFN;
    rc = xfs_result(fc->fs->getxattr(fc, &attr));
    if (rc < 0)
        return rc;
    if (attr.size < 0 && (sizeof(long) > sizeof(ULONG) ||
                          !(xfs_extension_flags(ext) & PTOS_XFS_UNSIGNED_DOS_FIELDS)))
        return ERANGE;
    out->size = (ulong)attr.size > UINT32_MAX ? UINT32_MAX : (ULONG)attr.size;
    out->dos_attr = attr.attr;
    out->date = attr.mdate;
    out->time = attr.mtime;
    return E_OK;
}

/* Convert the provider's source ABI to FreeMiNT's fixed-width wire ABI. */
LONG xfs_stat64(fcookie *cookie, const struct ptos_xfs_extensions *ext,
                GEMDOS_STAT64 *out)
{
    XATTR attr = {0};
    STAT wide = {0};
    UWORD flags = xfs_extension_flags(ext);
    UQUAD sectors_per_unit;
    LONG rc;

    if (!cookie->fs || !cookie->fs->getxattr)
        return EINVFN;

    if (cookie->fs->fsflags & FS_EXT_3) {
        rc = xfs_result(cookie->fs->stat64(cookie, &wide));
        if (rc < 0)
            return rc;
        if (wide.size < 0 || wide.blocks < 0 || wide.blksize > UINT32_MAX ||
            wide.ino > UINT32_MAX || wide.mode > UINT32_MAX || wide.nlink > UINT32_MAX ||
            wide.uid > UINT32_MAX || wide.gid > UINT32_MAX ||
            wide.flags > UINT32_MAX || wide.gen > UINT32_MAX)
            return EOVERFLOW;
        if (wide.atime.nanoseconds >= 1000000000UL ||
            wide.mtime.nanoseconds >= 1000000000UL ||
            wide.ctime.nanoseconds >= 1000000000UL)
            return EINVAL;
        out->device = wide.dev;
        out->inode = wide.ino;
        out->mode = wide.mode;
        out->links = wide.nlink;
        out->uid = wide.uid;
        out->gid = wide.gid;
        out->special_device = wide.rdev;
        out->flags = wide.flags;
        out->generation = wide.gen;
        out->size = wide.size;
        out->blocks = wide.blocks;
        out->block_size = wide.blksize;
        out->access = (GEMDOS_STAT_TIME){wide.atime.time64, wide.atime.nanoseconds};
        out->modification = (GEMDOS_STAT_TIME){wide.mtime.time64, wide.mtime.nanoseconds};
        out->change = (GEMDOS_STAT_TIME){wide.ctime.time64, wide.ctime.nanoseconds};
        return E_OK;
    }

    rc = xfs_result(cookie->fs->getxattr(cookie, &attr));
    if (rc < 0)
        return rc;
    if (sizeof(long) > sizeof(ULONG) && (ulong)attr.index > UINT32_MAX)
        return EOVERFLOW;
    out->device = attr.dev;
    out->inode = (ULONG)attr.index;
    out->mode = flags & PTOS_XFS_POSIX_XATTR_MODE ? xfs_mint_mode(attr.mode) : attr.mode;
    out->links = attr.nlink;
    out->uid = attr.uid;
    out->gid = attr.gid;
    out->special_device = attr.rdev;
    if (sizeof(long) == sizeof(ULONG) && (flags & PTOS_XFS_UNSIGNED_DOS_FIELDS)) {
        out->size = (ULONG)attr.size;
        out->blocks = (ULONG)attr.nblocks;
    } else {
        if (attr.size < 0 || attr.nblocks < 0)
            return EOVERFLOW;
        out->size = attr.size;
        out->blocks = attr.nblocks;
    }
    if (attr.blksize < 0 || (ulong)attr.blksize > UINT32_MAX)
        return EOVERFLOW;
    out->block_size = attr.blksize;
    sectors_per_unit = out->block_size >> 9;
    if (sectors_per_unit > 1) {
        if ((UQUAD)out->blocks > INT64_MAX / sectors_per_unit)
            return EOVERFLOW;
        out->blocks *= sectors_per_unit;
    }
    out->access.seconds = xfs_unix_time(attr.adate, attr.atime, 0);
    out->modification.seconds = xfs_unix_time(attr.mdate, attr.mtime, 0);
    out->change.seconds = xfs_unix_time(attr.cdate, attr.ctime, 0);
    return E_OK;
}

LONG xfs_file_stat64(XFS_FILE *file, GEMDOS_STAT64 *out)
{
    const struct ptos_xfs_extensions *ext = file->extensions;

    if (file->fp.fc.fs)
        return xfs_stat64(&file->fp.fc, ext, out);
    if (!XFS_HAS(ext, device_mode) || !ext->device_mode)
        return EINVFN;
    out->mode = ext->device_mode;
    out->links = 1;
    return E_OK;
}

static LONG xfs_try_stat(fcookie *cookie, const struct ptos_xfs_extensions *ext,
                         XFS_DOS_ATTR *out, XFS_DISK_FAILURE *failure)
{
    return XFS_TRY(xfs_stat(cookie, ext, out), failure);
}

/* A caller opens an independently owned directory. An unopened namespace
 * cookie has no cursor and remains usable for lookup. */
LONG xfs_opendir(XFS_DIRREF *ref, WORD flags)
{
    XFS_DIRECTORY *directory = ref->directory;
    FILESYS *driver = directory->dir.fc.fs;
    LONG rc;

    if (flags != 0 && flags != TOS_SEARCH)
        return ERANGE;
    if (directory->opened || directory->references != 1)
        return EACCDN;
    if (!driver->opendir || !driver->readdir || !driver->closedir)
        return EINVFN;
    rc = xfs_access(ref, XFS_ACCESS_READ | XFS_ACCESS_EXEC);
    if (rc < 0)
        return rc;
    directory->dir.flags = flags;
    directory->dir.fd = -1;
    rc = xfs_result(driver->opendir(&directory->dir, flags));
    if (rc >= 0)
        directory->opened = TRUE;
    return rc;
}

LONG xfs_rewinddir(XFS_DIRREF *ref)
{
    DIR *dir = &ref->directory->dir;

    if (!ref->directory->opened)
        return EIHNDL;
    return dir->fc.fs->rewinddir ? xfs_result(dir->fc.fs->rewinddir(dir)) : EINVFN;
}

/* Keep the entry cookie until delivery. A short userspace buffer can
 * retry with either read call and still query this exact entry. */
LONG xfs_next_entry(XFS_DIRREF *ref, char *record, int size, fcookie *owned)
{
    DIR *dir = &ref->directory->dir;
    FILESYS *driver = dir->fc.fs;
    int prefix = dir->flags == TOS_SEARCH ? 0 : sizeof(ULONG);
    fcookie entry = {0};
    LONG rc;

    if (!ref->directory->opened)
        return EIHNDL;
    if (size <= prefix)
        return ERANGE;
    memset(record, 0xff, size);
    rc = xfs_result(driver->readdir(dir, record, size, &entry));
    if (rc < 0)
        return rc;
    rc = xfs_validate(driver, &entry);
    if (rc < 0)
        return rc;
    if (!memchr(record + prefix, 0, size - prefix)) {
        xfs_release(&entry);
        return ERANGE;
    }
    *owned = entry;
    return prefix + strlen(record + prefix) + 1;
}

LONG xfs_entry_attributes(fcookie *entry, XATTR *attributes)
{
    XFS_DISK_FAILURE failure;
    return xfs_try_getxattr(entry, attributes, &failure);
}

void xfs_drop_entry(fcookie *entry)
{
    fcookie owned = *entry;
    memset(entry, 0, sizeof(*entry));
    xfs_release(&owned);
}

LONG xfs_dup_entry(fcookie *entry, fcookie *copy)
{
    return xfs_dup(entry, copy);
}

LONG xfs_readdir(XFS_DIRREF *ref, char *name, int size, XFS_DOS_ATTR *attr)
{
    LONG rc;
    fcookie entry;

    if (!ref->directory->opened) {
        rc = xfs_opendir(ref, TOS_SEARCH);
        if (rc < 0)
            return rc;
    }
    rc = xfs_next_entry(ref, name, size, &entry);
    if (rc < 0)
        return rc;
    rc = XFS_GUARD(xfs_try_stat(&entry, ref->mount->extensions, attr, &_xfs_failure),
                   xfs_drop_entry(&entry));
    xfs_drop_entry(&entry);
    return rc;
}

BOOL xfs_directory_opened(const XFS_DIRREF *ref)
{
    return ref->directory && ref->directory->opened;
}

static LONG xfs_try_clone_directory(const struct ptos_xfs_extensions *ext,
                                   DIR *directory, const DIR *original,
                                   XFS_DISK_FAILURE *failure)
{
    return XFS_TRY(xfs_result(ext->clone_dir(directory, original)), failure);
}

LONG xfs_clone_directory(const XFS_DIRREF *source, XFS_DIRREF *out)
{
    const struct ptos_xfs_extensions *ext = source->mount->extensions;
    const XFS_DIRECTORY *original = source->directory;
    XFS_DIRECTORY *directory;
    XFS_DIRREF copy;
    LONG rc;

    if (!ext || !ext->clone_dir)
        return EINVFN;
    if (!xfs_directory_opened(source))
        return E_CHNG;
    rc = xfs_duplicate_directory(source, &copy);
    if (rc < 0)
        return rc;
    directory = copy.directory;
    directory->dir.flags = original->dir.flags;
    directory->dir.fd = -1;
    rc = XFS_GUARD(xfs_try_clone_directory(ext, &directory->dir, &original->dir, &_xfs_failure),
                   xfs_release_directory(&copy));
    if (rc < 0) {
        xfs_release_directory(&copy);
        return rc;
    }
    directory->opened = TRUE;
    *out = copy;
    return E_OK;
}

BOOL xfs_hold_file(XFS_FILE *description)
{
    if (description->fp.links <= 0 || description->fp.links == INT32_MAX)
        return FALSE;
    description->fp.links++;
    return TRUE;
}

LONG xfs_close_file(XFS_FILE *description)
{
    FILEPTR *file = &description->fp;
    LONG rc, released;

    if (file->links > 1) {
        file->links--;
        return E_OK;
    }
    file->links = 0;
#if CONF_WITH_KPROC
    rc = xfs_result(file->dev->close(file, run ? kproc_pid(run) : 0));
#else
    rc = xfs_result(file->dev->close(file, 0));
#endif
    released = xfs_release(&file->fc);
    ptos_xfs_free(description);
    return rc < 0 ? rc : released;
}

static LONG xfs_try_creat(fcookie *parent, const char *name, UWORD mode, UWORD attr,
                          fcookie *out, XFS_DISK_FAILURE *failure)
{
    return XFS_TRY(xfs_result(parent->fs->creat(parent, name, mode, attr, out)),
                   failure);
}

static LONG xfs_device_open(FILEPTR *file)
{
    FILESYS *driver = file->fc.fs;

#if CONF_WITH_MFASTCALL
    file->dev = ptos_xfs_call_getdev(driver->getdev, &file->fc, &file->devinfo);
#else
    file->dev = driver->getdev(&file->fc, &file->devinfo);
#endif
    if (!file->dev)
        return file->devinfo < 0 ? xfs_result(file->devinfo) : EINVFN;
    if (!file->dev->open || !file->dev->close)
        return EINVFN;
    return xfs_result(file->dev->open(file));
}

static LONG xfs_try_device_open(FILEPTR *file, XFS_DISK_FAILURE *failure)
{
    return XFS_TRY(xfs_device_open(file), failure);
}

static LONG xfs_try_set_attr(fcookie *cookie, UWORD attr, XFS_DISK_FAILURE *failure)
{
    return XFS_TRY(xfs_result(cookie->fs->chattr(cookie, attr)), failure);
}

static LONG xfs_open_file(const struct ptos_xfs_mount *mount, fcookie *parent,
                          const char *name, fcookie *existing, UWORD flags,
                          UWORD dos_attr, BOOL set_attributes, UWORD access, XFS_FILE **out)
{
    FILESYS *driver = mount->driver;
    XFS_FILE *description;
    FILEPTR *file;
    XATTR attr;
    LONG rc;
    BOOL created = existing == NULL;
    BOOL change_attr = FALSE;

    if (created && (!(flags & XFS_CREAT) || !driver->creat))
        return EFILNF;
    if (created) {
        rc = xfs_cookie_access(mount->extensions, parent, XFS_ACCESS_WRITE | XFS_ACCESS_EXEC);
        if (rc < 0)
            return rc;
    }
    description = ptos_xfs_alloc(sizeof(*description));
    if (!description)
        return ENSMEM;
    memset(description, 0, sizeof(*description));
    description->extensions = mount->extensions;
    file = &description->fp;
    if (created) {
        UWORD mode = XFS_IFREG | xfs_creation_mode(mount, FALSE);

        rc = XFS_GUARD(xfs_try_creat(parent, name, mode, dos_attr, &file->fc, &_xfs_failure),
                       ptos_xfs_free(description));
        if (rc >= 0)
            rc = xfs_validate(driver, &file->fc);
        if (rc < 0)
            goto failed;
    } else {
        /* Transfer the lookup cookie into the file before any open callback. */
        file->fc = *existing;
        *existing = (fcookie){0};
    }

    if (!(xfs_flags(mount) & PTOS_XFS_LEGACY_OPEN)) {
        UWORD type;

        rc = XFS_GUARD(xfs_try_getxattr(&file->fc, &attr, &_xfs_failure),
                       xfs_release(&file->fc); ptos_xfs_free(description));
        if (rc < 0)
            goto release;
        type = attr.mode & XFS_IFMT;
        if ((type != XFS_IFREG && type != XFS_IFCHR && type != XFS_IFBLK) ||
            (!created && (flags & MODE_FAC) != RO_MODE && (attr.attr & FA_RO))) {
            rc = EACCDN;
            goto release;
        }
        description->type = type;
        change_attr = type == XFS_IFREG && !created && set_attributes && (UWORD)attr.attr != dos_attr;
        if (!created && (xfs_flags(mount) & PTOS_XFS_MODE_PERMISSIONS)) {
            KPROC_CREDENTIALS credentials = {0};
            XFS_PERMISSIONS permissions;

            (void)kproc_credentials(run, &credentials);
            if (!access) {
                if ((flags & MODE_FAC) != WO_MODE) access |= XFS_ACCESS_READ;
                if ((flags & MODE_FAC) != RO_MODE) access |= XFS_ACCESS_WRITE;
            }
            rc = XFS_GUARD(xfs_try_permissions(&file->fc,mount->extensions,&attr,&permissions,
                                               &_xfs_failure),
                           xfs_release(&file->fc); ptos_xfs_free(description));
            if (rc < 0)
                goto release;
            rc = xfs_mode_access(&permissions, &credentials, access);
            if (rc < 0 || (change_attr && !(xfs_flags(mount) & PTOS_XFS_FIXED_MODE) &&
                           credentials.user.effective &&
                           credentials.user.effective != permissions.uid)) {
                rc = EACCDN;
                goto release;
            }
        }
        if (change_attr && !driver->chattr) {
            rc = EACCDN;
            goto release;
        }
    }

    file->links = 1;
    file->flags = flags;
    rc = XFS_GUARD(xfs_try_device_open(file, &_xfs_failure),
                   xfs_release(&file->fc); ptos_xfs_free(description));
    if (rc < 0)
        goto release;
    /* Open the writable file before applying attributes such as FA_RO. */
    if (change_attr) {
        rc = XFS_GUARD(xfs_try_set_attr(&file->fc, dos_attr, &_xfs_failure),
                       xfs_close_file(description));
        if (rc < 0) {
            xfs_close_file(description);
            return rc;
        }
    }
    file->pos = 0;
    *out = description;
    return E_OK;

release:
    xfs_release(&file->fc);
failed:
    ptos_xfs_free(description);
    return rc;
}

static LONG xfs_open_for(XFS_DIRREF *dir, const char *name, XFS_DIRREF *leaf, UWORD mode,
                         UWORD attr, BOOL create, UWORD access, XFS_FILE **out)
{
    const struct ptos_xfs_mount *mount = leaf->directory ? leaf->mount : dir->mount;
    fcookie *parent = ptos_xfs_dir_cookie(dir);
    fcookie *existing = leaf->directory ? ptos_xfs_dir_cookie(leaf) : NULL;
    UWORD policy = xfs_flags(mount);

    *out = NULL;
    if (create)
        mode = RW_MODE;
    if (existing && (mode & (XFS_CREAT | XFS_EXCL)) == (XFS_CREAT | XFS_EXCL))
        return EEXIST;
    if (policy & PTOS_XFS_NATIVE_OPEN) {
        UWORD share = mode & MODE_FSM;
        if ((mode & MODE_FAC) > RW_MODE || share > XFS_DENY_NONE) return EINVFN;
        if ((mode & XFS_TRUNC) && (mode & MODE_FAC) == RO_MODE) return EACCDN;
        mode &= MODE_FAC | MODE_FSM | XFS_APPEND | XFS_CREAT | XFS_TRUNC |
                ((policy & PTOS_XFS_STREAM_IO) ? GEMDOS_O_NDELAY : 0);
        if (!share) mode |= XFS_DENY_NONE;
    } else if (policy & (PTOS_XFS_LEGACY_OPEN | PTOS_XFS_DOS_OPEN_BITS)) {
        /* Native FAT already checks MiNT deny-share modes and supports
         * creation without truncation. Preserve the explicit open flags. */
        UWORD share = mode & MODE_FSM;
        if ((policy & PTOS_XFS_MINT_SHARE) && share && share <= XFS_DENY_NONE)
            mode &= MODE_FAC | MODE_FSM | XFS_CREAT;
        else
            mode &= VALID_FOPEN_BITS;
    } else if ((mode & ~(MODE_FAC | XFS_DENY_NONE)) || (mode & MODE_FAC) > RW_MODE)
        return EINVFN;
    if (create)
        mode |= XFS_CREAT | XFS_TRUNC;
    return xfs_open_file(mount, parent, name, existing, mode, attr, create, access, out);
}

LONG xfs_open(XFS_DIRREF *dir, const char *name, XFS_DIRREF *leaf, UWORD mode,
              UWORD attr, BOOL create, XFS_FILE **out)
{
    return xfs_open_for(dir, name, leaf, mode, attr, create, 0, out);
}

LONG xfs_open_executable(XFS_DIRREF *dir, const char *name, XFS_DIRREF *leaf, XFS_FILE **out)
{
    return xfs_open_for(dir, name, leaf, RO_MODE, 0, FALSE, XFS_ACCESS_EXEC, out);
}

static LONG xfs_transfer_result(FILEPTR *file, long result, LONG position, LONG len)
{
    LONG rc = result > len ? EGENRL : xfs_result(result);

    file->pos = rc > 0 ? position + rc : position;
    return rc;
}

BOOL xfs_has_backing_size(const XFS_FILE *description)
{
    const struct ptos_xfs_extensions *ext = description ? description->extensions : NULL;

    return XFS_HAS(ext, backing_size) && ext->backing_size;
}

LONG xfs_backing_size(const XFS_FILE *description, ULONG *size)
{
    const struct ptos_xfs_extensions *ext = description->extensions;

    if ((description->fp.flags & MODE_FAC) == WO_MODE)
        return EACCDN;
    if (!XFS_HAS(ext, read_at) || !ext->read_at || !xfs_has_backing_size(description))
        return EOPNOTSUPP;
    return xfs_result(ext->backing_size(&description->fp, size));
}

LONG xfs_read_at(const XFS_FILE *description, ULONG offset, void *buffer, LONG len)
{
    const struct ptos_xfs_extensions *ext = description->extensions;
    long result;

    if (len < 0 || (ULONG)len > UINT32_MAX - offset)
        return ERANGE;
    if (!XFS_HAS(ext, read_at) || !ext->read_at)
        return EOPNOTSUPP;
    result = ext->read_at(&description->fp, offset, buffer, len);
    return result > len ? EGENRL : xfs_result(result);
}

BOOL xfs_mount_has_backing_key(const struct ptos_xfs_mount *mount)
{
    const struct ptos_xfs_extensions *ext = mount ? mount->extensions : NULL;

    return XFS_HAS(ext, backing_key) && ext->backing_key;
}

void xfs_backing_key(const XFS_FILE *description, const void **identity, UQUAD *generation)
{
    const struct ptos_xfs_extensions *ext = description->extensions;

    *identity = NULL;
    *generation = 0;
    if (XFS_HAS(ext, backing_key) && ext->backing_key)
        ext->backing_key(&description->fp, identity, generation);
}

#if CONF_WITH_MMAP
BOOL xfs_shared_supported(const XFS_FILE *description)
{
    const struct ptos_xfs_extensions *ext = description->extensions;

    return XFS_HAS(ext, shared_page) && ext->shared_page && ext->shared_hold;
}

BOOL xfs_shared_writable(const XFS_FILE *description)
{
    return (description->fp.flags & MODE_FAC) == RW_MODE;
}

void xfs_shared_hold(const XFS_FILE *description, BOOL hold)
{
    description->extensions->shared_hold(&description->fp,hold);
}

LONG xfs_shared_page(const XFS_FILE *description, ULONG offset, BOOL write, PADDR *physical)
{
    return xfs_result(description->extensions->shared_page(&description->fp,offset,write,physical));
}

BOOL xfs_backing_hole(const XFS_FILE *description, ULONG offset, ULONG length)
{
    const struct ptos_xfs_extensions *ext = description->extensions;

    return XFS_HAS(ext, backing_hole) && ext->backing_hole &&
           ext->backing_hole(&description->fp,offset,length);
}
#endif

LONG xfs_read(XFS_FILE *description, LONG len, UBYTE *buf)
{
    FILEPTR *file = &description->fp;
    LONG pos = file->pos;
    LONG available;
    long result;

    if ((file->flags & MODE_FAC) == WO_MODE || !file->dev->read)
        return EACCDN;
    if (len < 0 || pos < 0)
        return ERANGE;
    if (xfs_stream_io(description))
    {
        result = file->dev->read(file,(char *)buf,len);
        file->pos = pos;
        return result > len ? EGENRL : xfs_result(result);
    }
    available = INT32_MAX - pos;
    if (len > available) {
        /* Keep the driver's cursor representable and report EOF at the limit. */
        if (!available) {
            XFS_DOS_ATTR attr;
            LONG rc = xfs_fstat(description, &attr);

            if (rc < 0)
                return rc;
            return attr.size <= (ULONG)pos ? 0 : ERANGE;
        }
        len = available;
    }
    result = file->dev->read(file, (char *)buf, len);
    return xfs_transfer_result(file, result, pos, len);
}

LONG xfs_write(XFS_FILE *description, LONG len, const UBYTE *buf)
{
    FILEPTR *file = &description->fp;
    LONG original = file->pos, pos = original, status;
    long result;

    if ((file->flags & MODE_FAC) == RO_MODE || !file->dev->write)
        return EACCDN;
    if (len < 0 || pos < 0)
        return ERANGE;
    if (xfs_stream_io(description))
    {
        result = file->dev->write(file,(const char *)buf,len);
        file->pos = pos;
        return result > len ? EGENRL : xfs_result(result);
    }
    /* A native append provider keeps size sampling and write cooperative. */
    if (len && (file->flags & XFS_APPEND) &&
        (xfs_extension_flags(description->extensions) & PTOS_XFS_NATIVE_OPEN)) {
        XFS_DOS_ATTR attr;
        status = xfs_fstat(description,&attr);
        if (status < 0) return status;
        if (attr.size > INT32_MAX) return ERANGE;
        pos = (LONG)attr.size;
    }
    if (len > INT32_MAX - pos)
        return ERANGE;
    file->pos = pos;
    result = file->dev->write(file, (const char *)buf, len);
    status = xfs_transfer_result(file, result, pos, len);
    if (status <= 0) file->pos = original;
    return status;
}

LONG xfs_seek(XFS_FILE *description, LONG offset, WORD whence)
{
    FILEPTR *file = &description->fp;
    LONG pos = file->pos;
    LONG rc;

    if (whence < 0 || whence > 2 || !file->dev->lseek)
        return EINVFN;
    rc = xfs_result(file->dev->lseek(file, offset, whence));
    file->pos = rc < 0 ? pos : rc;
    return rc;
}

LONG xfs_fstat(XFS_FILE *description, XFS_DOS_ATTR *out)
{
    return xfs_stat(&description->fp.fc, description->extensions, out);
}

LONG xfs_file_datime(XFS_FILE *file, UWORD *time, UWORD *date, WORD wrt)
{
    XFS_DOS_ATTR attr;
    LONG rc;

    if (file->fp.dev->datime) {
        UWORD stamp[2];

        if (wrt) {
            rc = xfs_cookie_access(file->extensions, &file->fp.fc, XFS_ACCESS_WRITE);
            if (rc < 0)
                return rc;
            stamp[0] = *time;
            stamp[1] = *date;
        }
        rc = xfs_result(file->fp.dev->datime(&file->fp, stamp, wrt));
        if (rc == E_OK && !wrt) {
            *time = stamp[0];
            *date = stamp[1];
        }
        return rc;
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

LONG xfs_ready(const XFS_FILE *description, UWORD events)
{
    const struct ptos_xfs_extensions *ext = description->extensions;
    const FILEPTR *file = &description->fp;
    LONG ready = 0;

    if (ext && ext->ready)
        return xfs_result(ext->ready(file, events));
    if (file->dev->read)
        ready |= FS_READY_READ;
    if (file->dev->write)
        ready |= FS_READY_WRITE;
    return events & ready;
}

LONG xfs_ioctl(XFS_FILE *description, UWORD command, void *buffer, ULONG size)
{
    const struct ptos_xfs_extensions *ext = description->extensions;
    long pos = description->fp.pos;
    LONG rc;

    if (!ext || !ext->ioctl)
        return EINVFN;
    rc = xfs_result(ext->ioctl(&description->fp, command, buffer, size));
    /* Public Fcntl extensions preserve the shared file offset. */
    description->fp.pos = pos;
    return rc;
}

LONG xfs_ready_at(const XFS_FILE *description, UWORD events, UQUAD *next_tick)
{
    const struct ptos_xfs_extensions *ext = description->extensions;

    if (XFS_HAS(ext, ready_at) && ext->ready_at) {
        UQUAD unused = 0;
        return xfs_result(ext->ready_at(&description->fp, events, next_tick ? next_tick : &unused));
    }
    return xfs_ready(description, events);
}

LONG xfs_ioctl_spec(const XFS_FILE *description, UWORD command, XFS_IOCTL_SPEC *spec)
{
    const struct ptos_xfs_extensions *ext = description->extensions;

    if (!ext || !ext->ioctl_spec || !ext->ioctl)
        return EINVFN;
    return xfs_result(ext->ioctl_spec(&description->fp, command, spec));
}

LONG xfs_mkdir(XFS_DIRREF *dir, const char *name)
{
    fcookie *fc = ptos_xfs_dir_cookie(dir);
    LONG rc = xfs_access(dir, XFS_ACCESS_WRITE | XFS_ACCESS_EXEC);

    if (rc < 0)
        return rc;
    return fc->fs->mkdir ? xfs_result(fc->fs->mkdir(fc, name, xfs_creation_mode(dir->mount, TRUE))) : EACCDN;
}

/* A sticky directory permits removal by its owner or the entry's owner.
 * Check the entry itself, even when it names a symbolic link. */
static LONG xfs_change_entry(XFS_DIRREF *dir, const char *name, BOOL destination)
{
    fcookie *parent = ptos_xfs_dir_cookie(dir), entry = {0};
    KPROC_CREDENTIALS credentials;
    XFS_PERMISSIONS attr;
    const struct ptos_xfs_extensions *ext = dir->mount->extensions;
    LONG rc;

    if (!(xfs_flags(dir->mount) & PTOS_XFS_MODE_PERMISSIONS) ||
        !kproc_credentials(run, &credentials) || !credentials.user.effective)
        return E_OK;
    rc = xfs_permissions(parent,ext,NULL,&attr);
    if (rc < 0)
        return rc;
    rc = xfs_mode_access(&attr, &credentials, XFS_ACCESS_WRITE | XFS_ACCESS_EXEC);
    if (rc < 0 || !(attr.mode & 01000) || credentials.user.effective == attr.uid)
        return rc;
    rc = xfs_lookup_component(parent, name, &entry);
    if (rc < 0)
        return rc == EFILNF && destination ? E_OK : rc;
    rc = XFS_GUARD(xfs_try_permissions(&entry,ext,NULL,&attr,&_xfs_failure), xfs_release(&entry));
    xfs_release(&entry);
    if (rc < 0)
        return rc;
    return credentials.user.effective == attr.uid ? E_OK : EACCDN;
}

LONG xfs_rmdir(XFS_DIRREF *dir, const char *name)
{
    fcookie *fc = ptos_xfs_dir_cookie(dir);
    LONG rc = xfs_change_entry(dir, name, FALSE);

    if (rc < 0)
        return rc;
    return fc->fs->rmdir ? xfs_result(fc->fs->rmdir(fc, name)) : EACCDN;
}

LONG xfs_remove(XFS_DIRREF *dir, const char *name)
{
    fcookie *fc = ptos_xfs_dir_cookie(dir);
    LONG rc = xfs_change_entry(dir, name, FALSE);

    if (rc < 0)
        return rc;
    return fc->fs->remove ? xfs_result(fc->fs->remove(fc, name)) : EACCDN;
}

LONG xfs_rename(XFS_DIRREF *from, char *oldname,
                       XFS_DIRREF *to, const char *newname)
{
    fcookie *old_dir = ptos_xfs_dir_cookie(from);
    fcookie *new_dir = ptos_xfs_dir_cookie(to);
    LONG rc;
    if (from->mount != to->mount || old_dir->dev != new_dir->dev)
        return ENSAME;
    if (!old_dir->fs->rename)
        return EACCDN;
    rc = xfs_change_entry(from, oldname, FALSE);
    if (rc >= 0)
        rc = xfs_change_entry(to, newname, TRUE);
    if (rc < 0)
        return rc;
    return xfs_result(old_dir->fs->rename(old_dir, oldname, new_dir, newname));
}

LONG xfs_chattr(XFS_DIRREF *dir, const char *name, const XFS_DIRREF *leaf,
                BOOL set, UWORD *flags)
{
    const struct ptos_xfs_mount *mount = leaf ? leaf->mount : dir->mount;
    const struct ptos_xfs_extensions *ext = mount->extensions;
    fcookie *parent = ptos_xfs_dir_cookie(dir);
    fcookie owned = {0};
    fcookie *fc = leaf ? ptos_xfs_dir_cookie(leaf) : &owned;
    XFS_DOS_ATTR attr;
    LONG rc;

    if (xfs_extension_flags(ext) & PTOS_XFS_NO_DOS_ATTRIB)
        return set ? EACCDN : EINVFN;
    if (!(set && (xfs_flags(mount) & PTOS_XFS_MODE_PERMISSIONS)) &&
        *name && XFS_HAS(ext, attrib_by_name) && ext->attrib_by_name &&
        (!leaf || (mount == dir->mount && fc->dev == parent->dev)))
        return xfs_result(ext->attrib_by_name(parent, name, set, flags));
    if (!leaf) {
        rc = xfs_lookup_component(parent, name, fc);
        if (rc < 0)
            return rc;
    }
    if (set && (xfs_flags(mount) & PTOS_XFS_MODE_PERMISSIONS)) {
        KPROC_CREDENTIALS credentials;
        XFS_PERMISSIONS owner;

        if (kproc_credentials(run, &credentials) && credentials.user.effective) {
            rc = XFS_GUARD(xfs_try_permissions(fc,ext,NULL,&owner,&_xfs_failure), xfs_release(&owned));
            if (rc >= 0 && credentials.user.effective != owner.uid)
                rc = (xfs_flags(mount) & PTOS_XFS_FIXED_MODE) ?
                     xfs_mode_access(&owner, &credentials, XFS_ACCESS_WRITE) : EACCDN;
            if (rc < 0) {
                xfs_release(&owned);
                return rc;
            }
        }
    }
    if (set)
        rc = fc->fs->chattr ? XFS_GUARD(xfs_try_set_attr(fc, *flags, &_xfs_failure),
                                        xfs_release(&owned)) : EACCDN;
    else {
        rc = XFS_GUARD(xfs_try_stat(fc, ext, &attr, &_xfs_failure), xfs_release(&owned));
        if (rc >= 0)
            *flags = attr.dos_attr;
    }
    xfs_release(&owned);
    return rc;
}

static LONG xfs_try_dfree(fcookie *directory, long counts[4], XFS_DISK_FAILURE *failure)
{
    return XFS_TRY(xfs_result(directory->fs->dfree(directory, counts)), failure);
}

LONG xfs_dfree(const struct ptos_xfs_mount *mount, WORD drive, ULONG out[4])
{
    FILESYS *driver = mount->driver;
    XFS_DIRREF root;
    long counts[4];
    LONG rc;
    int i;

    if (!driver->dfree)
        return EINVFN;
    if (xfs_flags(mount) & PTOS_XFS_DFREE_BY_DRIVE) {
        fcookie volume = { driver, drive, 0, 0 };

        rc = xfs_result(driver->dfree(&volume, counts));
    } else {
        rc = xfs_root(mount, drive, &root);
        if (rc < 0)
            return rc;
        rc = XFS_GUARD(xfs_try_dfree(ptos_xfs_dir_cookie(&root), counts, &_xfs_failure),
                       xfs_release_directory(&root));
        xfs_release_directory(&root);
    }
    if (rc >= 0) {
        for (i = 0; i < 4; i++) {
            if ((counts[i] < 0 && (sizeof(long) > sizeof(ULONG) ||
                                  !(xfs_flags(mount) & PTOS_XFS_UNSIGNED_DOS_FIELDS))) ||
                (ulong)counts[i] > UINT32_MAX) {
                rc = ERANGE;
                break;
            }
        }
        if (rc >= 0)
            for (i = 0; i < 4; i++)
                out[i] = (ULONG)counts[i];
    }
    return rc;
}

LONG ptos_xfs_prepare_mount(struct ptos_xfs_mount *mount, FILESYS *driver,
                            const struct ptos_xfs_extensions *ext)
{
    const long supported = FS_CASESENSITIVE | FS_NOXBIT | FS_LONGPATH | FS_DO_SYNC |
                           FS_REENTRANT_L1 | FS_REENTRANT_L2 | FS_EXT_1 | FS_EXT_2 | FS_EXT_3;
    UWORD flags;

    if (!mount || !driver)
        return EINVAL;
    if (mount->driver)
        return EACCDN;
    if (!driver->root || !driver->lookup || !driver->getxattr ||
        !driver->getdev ||
        ((driver->fsflags & FS_EXT_3) && !driver->stat64) ||
        ((driver->fsflags & FS_DO_SYNC) && !driver->sync) ||
        (driver->release && !driver->dupcookie) || (driver->fsflags & ~supported))
        return EINVFN;
    if (ext && (ext->version != PTOS_XFS_EXT_VERSION ||
                ext->size < offsetof(struct ptos_xfs_extensions, flags)))
        return EINVFN;
    flags = xfs_extension_flags(ext);
    if (flags & ~PTOS_XFS_EXT_FLAGS)
        return EINVFN;
    mount->driver = driver;
    mount->extensions = ext;
    return E_OK;
}

LONG ptos_xfs_mount_drive(WORD drive, struct ptos_xfs_mount *mount, FILESYS *driver,
                          const struct ptos_xfs_extensions *ext)
{
    LONG rc = ptos_xfs_prepare_mount(mount, driver, ext);

    if (rc < 0)
        return rc;
    rc = xfs_register_drive(drive, mount);
    if (rc < 0) {
        mount->driver = NULL;
        mount->extensions = NULL;
    }
    return rc;
}
