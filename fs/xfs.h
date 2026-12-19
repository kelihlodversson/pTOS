/* GPL version 2 or later. See doc/license.txt. */
#ifndef XFS_XFS_H
#define XFS_XFS_H

#include "xfs_namespace.h"
#include "ptos_xfs.h"
#include "hosted_runtime.h"
#if CONF_WITH_MMAP
#include <aspace_types.h>
#endif

#define PTOS_XFS_EXT_VERSION 1

#define XFS_IFMT      0170000
#define XFS_IFCHR     0020000
#define XFS_IFDIR     0040000
#define XFS_IFBLK     0060000
#define XFS_IFREG     0100000
#define XFS_IFLNK     0160000
#define XFS_IFIFO     0120000
#define XFS_IFSOCK    0010000
#define XFS_APPEND    0x0008
#define XFS_DENY_NONE 0x0040
#define XFS_CREAT     0x0200
#define XFS_TRUNC     0x0400
#define XFS_EXCL      0x0800

static inline UWORD xfs_mint_mode(UWORD mode)
{
    switch (mode & XFS_IFMT) {
    case 0120000: return (mode & ~XFS_IFMT) | XFS_IFLNK;
    case 0010000: return (mode & ~XFS_IFMT) | XFS_IFIFO;
    case 0140000: return (mode & ~XFS_IFMT) | XFS_IFSOCK;
    default: return mode;
    }
}

/* Optional GEMDOS compatibility policies for built-in drivers. */
#define PTOS_XFS_LEGACY_OPEN          0x0001
#define PTOS_XFS_UNSIGNED_DOS_FIELDS 0x0002
#define PTOS_XFS_NO_DOS_ATTRIB        0x0004
#define PTOS_XFS_DFREE_BY_DRIVE       0x0008 /* dfree consumes only fc.dev */
#define PTOS_XFS_STREAM_IO             0x0010 /* Read/write do not advance a file offset. */
#define PTOS_XFS_CONCURRENT_IO         0x0020 /* Independent I/O on a positionless stream. */
#define PTOS_XFS_DOS_OPEN_BITS        0x0040 /* Ignore high GEMDOS Fopen mode bits. */
#define PTOS_XFS_DIR_INDEX             0x0080 /* mode-0 readdir supplies a stable object ID */
#define PTOS_XFS_MINT_SHARE            0x0100 /* Enforce MiNT deny-share modes for regular files. */
#define PTOS_XFS_NATIVE_OPEN           0x0200 /* Native creat/excl/trunc/append and share modes. */
#define PTOS_XFS_POSIX_XATTR_MODE      0x0400 /* getxattr returns POSIX file types. */
#define PTOS_XFS_MODE_PERMISSIONS     0x0800 /* Provider reports authoritative Unix ownership and modes. */
#define PTOS_XFS_FIXED_MODE           0x1000 /* Ownership and mode come from mount-wide defaults. */
#define PTOS_XFS_STAT64_IDS           0x2000 /* Authorize using the provider's full-width IDs. */
#define PTOS_XFS_EXT_FLAGS            0x3fff

#define XFS_ACCESS_EXEC    1
#define XFS_ACCESS_WRITE   2
#define XFS_ACCESS_READ    4

/* Optional pTOS services outside the upstream vtables. A provider's
 * clone_dir gets a fresh owned fc in dst. On failure it must leave no
 * iterator state to close. ready is a nonblocking level query. */
struct ptos_xfs_extensions {
    UWORD version;
    UWORD size;
    long _cdecl (*clone_dir)(DIR *dst, const DIR *src);
    long _cdecl (*ready)(const FILEPTR *, UWORD events);
    long _cdecl (*ioctl)(FILEPTR *, UWORD command, void *buffer, ULONG size);
    long _cdecl (*ioctl_spec)(const FILEPTR *, UWORD command, XFS_IOCTL_SPEC *);
    UWORD flags;
    /* Reserved slots keep earlier extension tables layout-compatible. */
    long _cdecl (*reserved_open)(fcookie *, const char *, UWORD, UWORD, BOOL);
    long _cdecl (*attrib_by_name)(fcookie *, const char *, BOOL set, UWORD *);
    /* Reserved (formerly the whole-path FAT lookup). */
    long _cdecl (*reserved_lookup)(fcookie *, const char *, fcookie *);
    /* As ready(), also return FS_READY_RESAMPLE when supplying the next
     * sample's absolute Fpoll tick. The hook never blocks or consumes. */
    long _cdecl (*ready_at)(const FILEPTR *, UWORD events, UQUAD *next_tick);
    /* A stream which can sleep during I/O supplies a checked user transfer
     * alongside DEVDRV's kernel-buffer read/write. The SFT pin owns fp. */
    long _cdecl (*user_transfer)(FILEPTR *, BOOL write, ULONG address, LONG len);
    long _cdecl (*reserved_open_cookie)(fcookie *, UWORD, UWORD, BOOL);
    /* Positional I/O on the held open object. Neither callback changes fp->pos.
     * backing_size admits readable regular files and returns their current size. */
    long _cdecl (*backing_size)(const FILEPTR *, ULONG *);
    long _cdecl (*read_at)(const FILEPTR *, ULONG offset, void *, LONG length);
    /* A non-NULL identity is unique while the open object remains held.
     * The generation changes whenever cached contents can change. Use all
     * bits set while direct writes make a generation unsuitable for reuse,
     * and clear the identity if the key cannot be verified. */
    void _cdecl (*backing_key)(const FILEPTR *, const void **identity, UQUAD *generation);
    /* Given a resolved directory entry, return its UTF-8 component and
     * verified 8.3 alias (empty when unavailable). Buffers are VFS_NAME_MAX
     * and 13 bytes respectively. */
    long _cdecl (*component_names)(fcookie *parent, fcookie *child, const char *input,
                                   char *canonical, char *alias);
    /* One metadata sample from the held directory entry. Adds wide sizes
     * and UTC seconds to the ordinary getxattr result when available. */
    long _cdecl (*entry_stat)(fcookie *, XATTR *, STAT *);

#if CONF_WITH_MMAP
    /* Live, page-backed providers use a globally unique object pointer for
     * backing_key. These callbacks run synchronously in process context and
     * cannot sleep. Hold/drop bracket shared backing retention. A page lookup
     * returns a registered buffer page or BUFFER_PAGE_NONE for a read hole. */
    void _cdecl (*shared_hold)(const FILEPTR *, BOOL hold);
    long _cdecl (*shared_page)(const FILEPTR *, ULONG offset, BOOL write, PADDR *);
    BOOL _cdecl (*backing_hole)(const FILEPTR *, ULONG offset, ULONG length);
#endif
    /* FreeMiNT mode for an open device that has no filesystem cookie. */
    UWORD device_mode;
    /* Initial permission bits before applying the PROCESS creation mask. */
    UWORD _cdecl (*creation_mode)(BOOL directory);
};

/* Provider-owned metadata outlives every alias and open cookie. */
struct ptos_xfs_mount {
    FILESYS *driver;
    const struct ptos_xfs_extensions *extensions;
};

struct xfs_file {
    FILEPTR fp;
    BOOL io_busy;
    UWORD type;
    const struct ptos_xfs_extensions *extensions;
};

LONG xfs_register_drive(WORD drive, const struct ptos_xfs_mount *mount);
LONG xfs_rebind_drive(WORD alias, const struct ptos_xfs_mount *mount, WORD device);
LONG xfs_alias_drive(WORD alias, WORD source);
LONG xfs_unbind_drive(WORD alias);
const struct ptos_xfs_mount *xfs_block_mount(WORD device);
void xfs_invalidate_block_drive(const struct ptos_xfs_mount *mount, WORD drive);
void xfs_register_sync_driver(FILESYS *driver);
LONG xfs_sync_driver(FILESYS *driver);
UWORD xfs_flags(const struct ptos_xfs_mount *);
LONG xfs_root(const struct ptos_xfs_mount *, WORD, XFS_DIRREF *);
LONG xfs_retain_directory(const XFS_DIRREF *, XFS_DIRREF *);
LONG xfs_duplicate_directory(const XFS_DIRREF *, XFS_DIRREF *);
LONG xfs_lookup_node(const XFS_DIRREF *, const char *, XFS_DIRREF *, UWORD *);
LONG xfs_access(const XFS_DIRREF *, UWORD access);
LONG xfs_chmode(const XFS_DIRREF *, UWORD mode);
LONG xfs_chown(const XFS_DIRREF *, UWORD uid, UWORD gid);
LONG xfs_readlink(const XFS_DIRREF *, char *, int);
void xfs_release_directory(XFS_DIRREF *);
LONG xfs_close_directory(XFS_DIRREF *);
LONG xfs_opendir(XFS_DIRREF *, WORD);
LONG xfs_next_entry(XFS_DIRREF *, char *, int, fcookie *);
LONG xfs_entry_attributes(fcookie *, XATTR *);
LONG xfs_do_stat64(const char *, BOOL, GEMDOS_STAT64 *);
LONG xfs_do_hardlink(const char *, const char *);
LONG xfs_do_symlink(const char *, const char *);
LONG xfs_do_readlink(const char *, char *, WORD);
LONG xfs_fd_stat64(LONG, GEMDOS_STAT64 *);
LONG xfs_stat64(fcookie *, const struct ptos_xfs_extensions *, GEMDOS_STAT64 *);
LONG xfs_file_stat64(XFS_FILE *, GEMDOS_STAT64 *);
LONG xfs_dup_entry(fcookie *, fcookie *);
void xfs_drop_entry(fcookie *);
LONG xfs_rewinddir(XFS_DIRREF *);
LONG xfs_readdir(XFS_DIRREF *, char *, int, XFS_DOS_ATTR *);
BOOL xfs_directory_opened(const XFS_DIRREF *);
BOOL xfs_short_component(const char *name);
LONG xfs_clone_directory(const XFS_DIRREF *, XFS_DIRREF *);
LONG xfs_mkdir(XFS_DIRREF *, const char *);
LONG xfs_rmdir(XFS_DIRREF *, const char *);
LONG xfs_remove(XFS_DIRREF *, const char *);
LONG xfs_rename(XFS_DIRREF *, char *, XFS_DIRREF *, const char *);
/* A resolved leaf supplies the provider and cookie across mount boundaries. */
LONG xfs_chattr(XFS_DIRREF *, const char *, const XFS_DIRREF *, BOOL, UWORD *);
LONG xfs_dfree(const struct ptos_xfs_mount *, WORD, ULONG [4]);

/* The resolver supplies its exclusively owned leaf, empty for a missing
 * entry. On success out owns one file description. */
LONG xfs_open(XFS_DIRREF *, const char *, XFS_DIRREF *, UWORD, UWORD, BOOL, XFS_FILE **);
LONG xfs_open_description(const char *, UWORD, UWORD, BOOL, XFS_FILE **);
LONG xfs_open_program(const char *, XFS_FILE **);
LONG xfs_open_executable(XFS_DIRREF *, const char *, XFS_DIRREF *, XFS_FILE **);
LONG xfs_open_socket_name(const char *, BOOL, XFS_FILE **);
BOOL xfs_mount_has_backing_key(const struct ptos_xfs_mount *);
BOOL xfs_hold_file(XFS_FILE *);
LONG xfs_close_file(XFS_FILE *);
/* Publish an already opened device into the current PROCESS. On failure
 * the caller still owns the description. This does not mount a drive. */
LONG xfs_publish_file(XFS_FILE *, BOOL process_private, UBYTE fd_flags, LONG max_fd);
LONG xfs_publish_private_device(XFS_FILE *);
LONG xfs_publish_private_device_flags(XFS_FILE *, UBYTE fd_flags);
struct kproc_user_copy;
LONG xfs_publish_device_pair(XFS_FILE *, XFS_FILE *, struct kproc_user_copy *, UBYTE, BOOL wide);
BOOL xfs_concurrent_io(const XFS_FILE *);
BOOL xfs_has_user_transfer(const XFS_FILE *);
LONG xfs_user_transfer(XFS_FILE *, BOOL write, const void *, LONG);
BOOL xfs_has_backing_size(const XFS_FILE *);
LONG xfs_backing_size(const XFS_FILE *, ULONG *);
void xfs_backing_key(const XFS_FILE *, const void **, UQUAD *);
#if CONF_WITH_MMAP
BOOL xfs_shared_supported(const XFS_FILE *);
BOOL xfs_shared_writable(const XFS_FILE *);
void xfs_shared_hold(const XFS_FILE *, BOOL hold);
LONG xfs_shared_page(const XFS_FILE *, ULONG offset, BOOL write, PADDR *);
BOOL xfs_backing_hole(const XFS_FILE *, ULONG offset, ULONG length);
#endif
LONG xfs_read_at(const XFS_FILE *, ULONG, void *, LONG);
LONG xfs_read(XFS_FILE *, LONG, UBYTE *);
LONG xfs_write(XFS_FILE *, LONG, const UBYTE *);
LONG xfs_seek(XFS_FILE *, LONG, WORD);
LONG xfs_fstat(XFS_FILE *, XFS_DOS_ATTR *);
LONG xfs_file_datime(XFS_FILE *, UWORD *, UWORD *, WORD);
LONG xfs_ready(const XFS_FILE *, UWORD);
LONG xfs_ready_at(const XFS_FILE *, UWORD, UQUAD *);
LONG xfs_ioctl(XFS_FILE *, UWORD, void *, ULONG);
LONG xfs_ioctl_spec(const XFS_FILE *, UWORD, XFS_IOCTL_SPEC *);

FILESYS *ptos_xfs_init_driver(PTOS_XFS_INIT);
void *ptos_xfs_kmalloc(ulong);
void ptos_xfs_kfree(void *);
void *ptos_xfs_alloc(ulong);
void ptos_xfs_free(void *);
fcookie *ptos_xfs_dir_cookie(const XFS_DIRREF *);
BOOL xfs_dir_short(const XFS_DIRREF *);
LONG ptos_xfs_prepare_mount(struct ptos_xfs_mount *, FILESYS *,
                            const struct ptos_xfs_extensions *);
LONG ptos_xfs_mount_drive(WORD, struct ptos_xfs_mount *, FILESYS *,
                          const struct ptos_xfs_extensions *);

#endif
