/* Internal definitions for the FreeMiNT FAT filesystem. GPL-2.0-or-later. */
#ifndef MINT_FAT_PORT_H
#define MINT_FAT_PORT_H
#include "emutos.h"
#include "mint_fat.h"
#include "xfs.h"
#include "ptos_xfs_bio.h"
#include "xfs_bio_disk.h"
#include "gemerror.h"
#include "pathconf.h"
#include "string.h"
#include "endian.h"
#include "vfs_encoding.h"
#include "bdosstub.h"
#include "biosext.h"
#define bio ptos_bio
#define INLINE static inline
#define ENABLE 1
#define DISABLE 0
#define NUM_DRIVES XFS_BIO_DEVICE_COUNT
typedef unsigned char uchar;
typedef struct lock LOCK;
#define timestamp current_time
#define datestamp current_date
#define mint_bzero(p,n) memset(p,0,n)
#define FORCE kprintf
#define ALERT kprintf
#define FATAL panic
#define DriveToLetter(d) ((d) < BLKDEVNUM ? 'A' + (d) : '?')
#define MAX_FAT12_CLUSTERS 4084
#define MAX_FAT16_CLUSTERS 65524
#define FATFS_VFAT 1
#define FATFS_VCASE 2
#define FATFS_SECURE 3
#define FATFS_DEBUG 100
#define FATFS_DEBUG_T 101
#define EBUSY -2L
#define EREAD EREADF
#define EMEDIUMTYPE EMEDIA
#define EACCES EACCDN
#define ENMEM ENSMEM
#define ENOMEM ENSMEM
#define ENAMETOOLONG ERANGE
#define EBADARG ERANGE
#define ENMFILES ENMFIL
#define ENOENT EFILNF
#define ENOSYS EINVFN
#define ENXIO EUNDEV
#define EROFS EWRPRO
#define EINTERNAL EINTRN
#define EMOUNT ENSAME
# define O_RDONLY   0x00000000  /* open for reading only */
# define O_WRONLY   0x00000001  /* open for writing only */
# define O_RDWR     0x00000002  /* open for reading and writing */
# define O_RWMODE   0x00000003  /* isolates file read/write mode */
# define O_EXEC     0x00000003  /* execute file; used by kernel only */
# define O_APPEND   0x00000008  /* all writes go to end of file */
# define O_SHMODE   0x00000070  /* isolates file sharing mode */
#  define O_DENYRW  0x00000010  /* deny both read and write access */
#  define O_DENYW   0x00000020  /* deny write access to others */
#  define O_DENYR   0x00000030  /* deny read access to others */
#  define O_DENYNONE    0x00000040  /* don't deny any access to others */
# define O_NDELAY   0x00000100  /* don't block for I/O on this file */
# define O_CREAT    0x00000200  /* create new file if needed */
# define O_TRUNC    0x00000400  /* truncate file to 0 bytes if it does exist */
# define S_IFMT     0170000     /* file type mask */
# define S_IFLNK    0160000     /* symbolic link */
# define S_IFMEM    0140000     /* memory region or process */
# define S_IFIFO    0120000     /* named pipe (fifo) */
# define S_IFREG    0100000     /* regular file */
# define S_IFBLK    0060000     /* block special file */
# define S_IFDIR    0040000     /* directory file */
# define S_IFCHR    0020000     /* character special file */
# define S_IFSOCK   0010000     /* socket file */
# define S_ISLNK(m) (((m) & S_IFMT) == S_IFLNK)
# define S_ISMEM(m) (((m) & S_IFMT) == S_IFMEM)
# define S_ISFIFO(m)    (((m) & S_IFMT) == S_IFIFO)
# define S_ISREG(m) (((m) & S_IFMT) == S_IFREG)
# define S_ISBLK(m) (((m) & S_IFMT) == S_IFBLK)
# define S_ISDIR(m) (((m) & S_IFMT) == S_IFDIR)
# define S_ISCHR(m) (((m) & S_IFMT) == S_IFCHR)
# define S_ISSOCK(m)    (((m) & S_IFMT) == S_IFSOCK)
# define S_ISUID    0004000     /* set user id on execution */
# define S_ISGID    0002000     /* set group id on execution */
# define S_ISVTX    0001000     /* sticky bit */
# define S_IRWXU    0000700     /* RWX mask for owner */
# define S_IRUSR    0000400     /* R for owner */
# define S_IWUSR    0000200     /* W for owner */
# define S_IXUSR    0000100     /* X for owner */
# define S_IRWXG    0000070     /* RWX mask for group */
# define S_IRGRP    0000040     /* R for group */
# define S_IWGRP    0000020     /* W for group */
# define S_IXGRP    0000010     /* X for group */
# define S_IRWXO    0000007     /* RWX mask for other */
# define S_IROTH    0000004     /* R for other */
# define S_IWOTH    0000002     /* W for other */
# define S_IXOTH    0000001     /* X for other */
# define S_IRUGO    (S_IRUSR | S_IRGRP | S_IROTH)
# define S_IWUGO    (S_IWUSR | S_IWGRP | S_IWOTH)
# define S_IXUGO    (S_IXUSR | S_IXGRP | S_IXOTH)
# define S_IRWXUGO  (S_IRWXU | S_IRWXG | S_IRWXO)
# define S_IALLUGO  (S_ISUID | S_ISGID | S_ISVTX | S_IRWXUGO)
#define FUNCTION __FILE__
#define EWRITE EWRITF
#define EERROR -1L
#define EISDIR -24L
#define EXDEV ENSAME
#define DEFAULT_DIRMODE 0755
#define GEMDOS 0
#define MSDOS 2
#define ASK -1
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
#define UNLIMITED DP_UNLIMITED
#include "vfat_name.h"
#include "vfs_path.h"
#include "xfs_buffer.h"
#define kmalloc(n) xfs_buffer_alloc(n)
#define kfree(p) xfs_buffer_free(p)
#define TOUPPER(c) toupper(c)
#define MIN(a,b) ((a) < (b) ? (a) : (b))
#define Debug(...) ((void)0)
#define DEBUG(x) ((void)0)
#define quickzero(p,n) memset(p,0,(n)*256UL)
#define quickmovb(dst,src,bytes) memcpy(dst,src,bytes)
#define strnicmp(a,b,n) strncasecmp(a,b,n)
#define strncpy_f(d,s,n) strlcpy(d,s,n)
static inline void strlwr(char *s)
{
    while (*s) {
        if (*s >= 'A' && *s <= 'Z') *s += 'a' - 'A';
        s++;
    }
}
static inline void unaligned_putl(char *destination, ULONG index)
{
    memcpy(destination, &index, sizeof(index));
}
static inline BOOL share_conflict(int mode, int access)
{
    if (access == O_EXEC) access = O_RDONLY;
    return mode == O_DENYRW || (mode == O_DENYW && access != O_RDONLY) ||
           (mode == O_DENYR && access != O_WRONLY);
}
static inline BOOL denyshare(const FILEPTR *list,const FILEPTR *file)
{
    for (; list; list = list->next)
        if (share_conflict(list->flags & O_SHMODE, file->flags & O_RWMODE) ||
            share_conflict(file->flags & O_SHMODE, list->flags & O_RWMODE))
            return TRUE;
    return FALSE;
}
#endif
