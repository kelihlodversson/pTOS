/* Portable services for the FreeMiNT ext2 driver. GPL-2.0-or-later. */
#ifndef PTOS_EXT2_PORT_H
#define PTOS_EXT2_PORT_H

#include "emutos.h"
#include "endian.h"
#include "string.h"
#include "gemerror.h"
#include "fs.h"
#include "kproc.h"
#include "bdosstub.h"
#include "kprint.h"
#include "pathconf.h"
#include "xfs.h"
#include "xfs_time.h"
#include "xfs_buffer.h"
#include "ptos_xfs_bio.h"
#include "xfs_bio_disk.h"

#define INLINE static inline
#define MIN(a,b) ((a) < (b) ? (a) : (b))
#define MAX(a,b) ((a) > (b) ? (a) : (b))
#define UNLIMITED DP_UNLIMITED
#define FA_RDONLY 0x01
#define FA_DIR 0x10
#define strncpy_f(d,s,n) strlcpy(d,s,n)
#define NUM_DRIVES XFS_BIO_DEVICE_COUNT
#define bio ptos_bio
#define kmalloc(n) xfs_buffer_alloc(n)
#define kfree(p,n) xfs_buffer_free(p)
#define DriveToLetter(d) ((d) < BLKDEVNUM ? 'A' + (d) : '?')
typedef UBYTE uchar, __u8;
typedef UWORD __u16;
typedef ULONG __u32;
typedef BYTE __s8;
typedef WORD __s16;
typedef LONG __s32;
typedef BOOL bool;

#define EACCES EACCDN
#define EBADARG ERANGE
#define EBUSY EACCDN
#define EIO EREADF
#define ENAMETOOLONG ERANGE
#define ENMFILES ENMFIL
#define ENOMEM ENSMEM
#define ENOENT EFILNF
#define ENOSYS EINVFN
#define ENOTDIR EPTHNF
#define EISDIR EACCDN
#define EMLINK EACCDN
#define EROFS EWRPRO
#define EXDEV ENSAME
#define EMOUNT ENSAME
#define EREAD EREADF
#define EWRITE EWRITF
#define EINTERNAL EINTRN
#define ENXIO EUNDEV
#define EERROR ERR
#define EMEDIUMTYPE EMEDIA
#define FATAL(...) KDEBUG((__VA_ARGS__))
#define ENABLE 1
#define TOUPPER(c) ((UBYTE)(c))
#define ABS(n) ((LONG)(n) < 0 ? -(LONG)(n) : (LONG)(n))
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
#define O_RDONLY 0
#define O_WRONLY 1
#define O_RDWR 2
#define O_EXEC 3
#define O_RWMODE 3
#define O_APPEND XFS_APPEND
#define O_TRUNC XFS_TRUNC
#define O_NOATIME 0
#define S_IFSOCK XFS_IFSOCK
#define S_IFLNK XFS_IFLNK
#define S_IFREG XFS_IFREG
#define S_IFBLK XFS_IFBLK
#define S_IFDIR XFS_IFDIR
#define S_IFCHR XFS_IFCHR
#define S_IFIFO XFS_IFIFO
#define S_IFMT XFS_IFMT
#define S_ISDIR(m) (((m) & S_IFMT) == S_IFDIR)
#define S_ISVTX 01000
#define S_ISGID 02000
#define S_ISUID 04000
#define S_IRWXUGO 0777
#define S_IALLUGO 07777
#define S_IWUGO 0222
#define S_IRUGO 0444
#define S_IXUGO 0111
#define p_geteuid() kproc_effective_uid(run)
INLINE UWORD p_getegid(void)
{
    KPROC_CREDENTIALS credentials;
    return kproc_credentials(run,&credentials) ? credentials.group.effective : 0;
}
#define unixtime(t,d) xfs_unix_time(d,t,0)

INLINE ULONG ext2_now(void)
{
    return (ULONG)xfs_unix_time(current_date,current_time,0);
}

#endif
