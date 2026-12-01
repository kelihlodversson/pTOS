/* GEMDOS namespace and native XFS file descriptions.
 * GPL version 2 or later. See doc/license.txt. */
#ifndef XFS_NAMESPACE_H
#define XFS_NAMESPACE_H

#include "portab.h"
#include "directory.h"
#include "bdosdefs.h"

struct ptos_xfs_mount;
struct xfs_directory;
struct fs_handle;
struct dta_info;

typedef struct {
    const struct ptos_xfs_mount *mount;
    struct xfs_directory *directory;
} XFS_DIRREF;
typedef struct xfs_file XFS_FILE;

/* GEMDOS-native file/directory attributes, as used by Fsfirst/Fsnext,
 * Fattrib and Dfree.
 */
typedef struct xfs_attr {
    ULONG size;
    UWORD dos_attr;     /* FA_RDONLY / FA_DIR / ... , see include/fatfs.h or similar */
    UWORD date;         /* GEMDOS packed date, as returned by Fsfirst */
    UWORD time;         /* GEMDOS packed time, as returned by Fsfirst */
} XFS_DOS_ATTR;

/* Fcntl command metadata supplied by the opened file's provider. The size
 * is zero for NONE and SCALAR. The sized ioctl receives NULL/0 for NONE,
 * a kernel ULONG for SCALAR, or a kernel buffer of the specified size. */
typedef struct {
    enum {
        XFS_IOCTL_NONE, XFS_IOCTL_SCALAR, XFS_IOCTL_IN, XFS_IOCTL_OUT,
        XFS_IOCTL_INOUT
    } kind;
    UWORD size;
} XFS_IOCTL_SPEC;

typedef struct {
    XFS_DIRREF directory;
    BOOL owned;
} XFS_ITERATOR;
#define XFS_ITERATOR_INIT { { NULL, NULL }, FALSE }
LONG xfs_iterator_clone(const XFS_ITERATOR *,XFS_ITERATOR *);
BOOL xfs_iterator_valid(const XFS_ITERATOR *);
LONG xfs_iterator_close(XFS_ITERATOR *);

#if CONF_WITH_PROCESS_FILES
struct kproc;
LONG xfs_search_snapshot_prepare(struct kproc *,struct kproc *,UQUAD,
                                 struct dta_info *const *,WORD,WORD *);
BOOL xfs_search_snapshot_valid(struct kproc *,UQUAD,WORD);
void xfs_search_snapshot_commit(struct kproc *,UQUAD,WORD);
void xfs_search_snapshot_abort(struct kproc *,UQUAD);
void xfs_search_close(struct kproc *,struct dta_info *);
#endif

LONG xfs_handle_read(const struct fs_handle *handle, LONG len, UBYTE *buf);
LONG xfs_handle_write(const struct fs_handle *handle, LONG len, const UBYTE *buf);
#if CONF_WITH_FPIPE
LONG xfs_handle_user_transfer(const struct fs_handle *, BOOL write, LONG len, void *buf);
LONG xfs_read_console_line(WORD descriptor, UBYTE *output, unsigned limit);
UWORD xfs_handle_status_flags(const struct fs_handle *);
#endif
#if CONF_WITH_USER_ASPACE
LONG xfs_handle_ioctl(const struct fs_handle *handle, UWORD command, void *arg, ULONG size);
LONG xfs_handle_user_ioctl(const struct fs_handle *handle, UWORD command, UQUAD arg);
#endif

/* Fseek on a pluggable handle: 'flg' 0/1/2 = from the start, the current
 * position, the end.  Returns the new position, ERANGE for one before
 * the start or past the end (as ixlseek() does for FAT), or EINVFN.
 */
LONG xfs_bounded_seek(LONG position, ULONG size, LONG offset, WORD whence);
LONG xfs_handle_seek(const struct fs_handle *handle, LONG n, WORD flg);

/* 1 at the end of the file, 0 before it, or a negative error code -
 * bdos/fsio.c's eof() for a pluggable handle.
 */
LONG xfs_handle_eof(const struct fs_handle *handle);

/* Fdatime on a pluggable handle, with the time and date in native byte
 * order.  Only getting them is supported (wrt = 0): wrt != 0 gives EACCDN.
 */
LONG xfs_handle_datime(const struct fs_handle *handle, UWORD *time, UWORD *date, WORD wrt);

/* Called from bdos/proc.c's ixterm() when process 'r' terminates: frees
 * any current-directory cookie and Fsfirst/Fsnext search slots (fs/xfs_namespace.c
 * internal tables - not sft[], which the caller already handles) 'r'
 * owned, so they don't leak.
 */
void xfs_proc_exit(PD *r);

/* Transactional inheritance: acquire all slots before publishing child CWD.
 * No driver callbacks or allocations. Failure leaves the child unchanged. */
#if CONF_WITH_X86_64_MEMTEST
ULONG xfs_cwd_reference_count(struct _pd *);
#endif
LONG xfs_cwd_inherit(PD *child, PD *parent);
/* Media change: invalidate durable FAT cookies before freeing their DND tree.
 * Referenced table slots remain reserved tombstones until their owners drop. */
void xfs_invalidate_fat_drive(WORD drive);

/* GEMDOS entry points for configurations with XFS enabled. */
LONG xfs_do_opendir(const char *, WORD);
LONG xfs_do_readdir(LONG, WORD, DIR_EMIT_ENTRY, void *, BOOL);
LONG xfs_do_rewinddir(LONG);
LONG xfs_do_closedir(LONG);
LONG xfs_do_label(const char *, char *, WORD, BOOL);
LONG xfs_do_pathconf(const char *path, WORD which);
LONG xfs_sync_providers(void);
LONG xfs_do_dfree(WORD drv, ULONG *buf);
LONG xfs_do_mkdir(const char *path);
LONG xfs_do_rmdir(const char *path);
LONG xfs_do_chdir(const char *path);
/* Trusted loader operation: resolve against the target PROCESS, select its
 * drive only on success, and never switch the calling PROCESS/global run. */
LONG xfs_set_process_directory(const char *path, PD *process);
LONG xfs_getcwd(char *buf, WORD drive, WORD size, BOOL short_names);
LONG xfs_do_getdir(char *buf, WORD drv);
LONG xfs_do_open(const char *path, WORD mode);
LONG xfs_do_create(const char *path, UWORD attr);
LONG xfs_do_unlink(const char *path);
LONG xfs_do_chmod(const char *path, WORD wrt, WORD mod);
LONG xfs_do_rename(const char *p1, const char *p2);
/* A successful volume-only search is terminal and owns no cursor. */
static inline BOOL xfs_label_only(WORD attr)
{ return (attr & (FA_VOL | FA_SUBDIR)) == FA_VOL; }
LONG xfs_do_sfirst_to(char *,WORD,struct dta_info *address,struct dta_info *output);
LONG xfs_do_snext_to(struct dta_info *address,struct dta_info *output);
LONG xfs_do_sfirst_at(char *path, WORD att, struct dta_info *dta);
LONG xfs_do_snext_at(struct dta_info *dta);

#endif /* XFS_NAMESPACE_H */
