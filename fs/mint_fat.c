/*
 * This file belongs to FreeMiNT. It's not in the original MiNT 1.12
 * distribution. See the file CHANGES for a detailed log of changes.
 *
 *
 * Copyright 1998, 1999, 2000, 2001 Frank Naumann <fnaumann@freemint.de>
 * All rights reserved.
 *
 * This file is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2, or (at your option)
 * any later version.
 *
 * This file is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 *
 *
 * Author: Frank Naumann <fnaumann@freemint.de>
 * Started: 1998-02-01
 *
 * please send suggestions, patches or bug reports to me or
 * the MiNT mailing list
 *
 *
 */
/* pTOS port of sys/fatfs.c at FreeMiNT
 * 6f27d043a6940e0cc5d830a74856bb51c2c373f1. */
#include "mint_fat_port.h"

/*
 * internal version
 */

/*
 * compile time configurable options
 */

# define FATFS_SECURE_0                     \
      (S_IRUSR | S_IWUSR | S_IXUSR)             \
    | (S_IRGRP | S_IWGRP | S_IXGRP)             \
    | (S_IROTH | S_IWOTH | S_IXOTH)     /* -rwxrwxrwx */

# define FATFS_SECURE_1                     \
      (S_IRUSR | S_IWUSR | S_IXUSR)             \
    | (S_IRGRP | S_IWGRP | S_IXGRP)     /* -rwxrwx--- */

# define FATFS_SECURE_2                     \
      (S_IRUSR | S_IWUSR | S_IXUSR)     /* -rwx------ */

# define FATFS_DEFAULT_MODE FATFS_SECURE_0

# define EXTENSIVE_GETXATTR

# define FAST_FFREE32

# define FATFS_ACESS_CHECK_FAT

# define FATFS_ACESS_CHECK_DATA

/*
 * debugging stuff
 */

/****************************************************************************/
/* BEGIN tools */

# define COOKIE_EQUAL(c1, c2) \
    (((c1)->index == (c2)->index) && ((c1)->dev == (c2)->dev))

/*
 * wp???_intel(): read/write 16 bit byte swapped from/to odd addresses.
 */

INLINE ushort
WPEEK_INTEL (register uchar *ptr)
{
    register ushort c1 = *ptr++;
    register ushort c2 = *ptr;

    return ((c2 << 8) | (c1 & 0x00ff));
}

INLINE void
WPOKE_INTEL (register uchar *ptr, register ushort value)
{
    *ptr++ = (uchar) (value & 0x00ff);
    *ptr = value >> 8;
}

/* END tools */
/****************************************************************************/

/****************************************************************************/
/* BEGIN definition part */

/*
 * filesystem
 */

static long _cdecl fatfs_root   (int drv, fcookie *fc);

static long _cdecl fatfs_lookup (fcookie *dir, const char *name, fcookie *fc);
static DEVDRV * _cdecl fatfs_getdev (fcookie *fc, long *devsp);
static long _cdecl fatfs_getxattr   (fcookie *fc, XATTR *xattr);

static long _cdecl fatfs_chattr (fcookie *fc, int attrib);
static long _cdecl fatfs_chown  (fcookie *fc, int uid, int gid);
static long _cdecl fatfs_chmode (fcookie *fc, unsigned mode);

static long _cdecl fatfs_mkdir  (fcookie *dir, const char *name, unsigned mode);
static long _cdecl fatfs_rmdir  (fcookie *dir, const char *name);
static long _cdecl fatfs_creat  (fcookie *dir, const char *name, unsigned mode, int attrib, fcookie *fc);
static long _cdecl fatfs_remove (fcookie *dir, const char *name);
static long _cdecl fatfs_getname    (fcookie *root, fcookie *dir, char *pathname, int size);
static long _cdecl fatfs_rename (fcookie *olddir, char *oldname, fcookie *newdir, const char *newname);

static long _cdecl fatfs_opendir    (DIR *dirh, int flags);
static long _cdecl fatfs_readdir    (DIR *dirh, char *nm, int nmlen, fcookie *);
static long _cdecl fatfs_rewinddir  (DIR *dirh);
static long _cdecl fatfs_closedir   (DIR *dirh);

static long _cdecl fatfs_pathconf   (fcookie *dir, int which);
static long _cdecl fatfs_dfree  (fcookie *dir, long *buf);
static long _cdecl fatfs_writelabel (fcookie *dir, const char *name);
static long _cdecl fatfs_readlabel  (fcookie *dir, char *name, int namelen);

static long _cdecl fatfs_symlink    (fcookie *dir, const char *name, const char *to);
static long _cdecl fatfs_readlink   (fcookie *file, char *buf, int len);
static long _cdecl fatfs_dskchng    (int drv, int mode);

static long _cdecl fatfs_release    (fcookie *fc);
static long _cdecl fatfs_dupcookie  (fcookie *dst, fcookie *src);
static long _cdecl fatfs_sync   (void);
static long _cdecl fatfs_unmount    (int drv);

FILESYS fatfs_filesys =
{
    .next =         NULL,

    .fsflags =
    /*
     * FS_KNOPARSE      kernel shouldn't do parsing
     * FS_CASESENSITIVE preserve user spelling at the namespace boundary
     * FS_NOXBIT        if a file can be read, it can be executed
     * FS_LONGPATH      file system understands "size" argument to "getname"
     * FS_NO_C_CACHE    don't cache cookies for this filesystem
     * FS_DO_SYNC       file system has a sync function
     * FS_OWN_MEDIACHANGE   filesystem control self media change (dskchng)
     * FS_REENTRANT_L1  fs is level 1 reentrant
     * FS_REENTRANT_L2  fs is level 2 reentrant
     * FS_EXT_1     extensions level 1 - mknod & unmount
     * FS_EXT_2     extensions level 2 - additional place at the end
     * FS_EXT_3     extensions level 3 - stat & native UTC timestamps
     */
    FS_CASESENSITIVE    |
    FS_NOXBIT       |
    FS_LONGPATH     | FS_DO_SYNC |

    FS_EXT_1        |
    FS_EXT_2        ,

    .root =         fatfs_root,
    .lookup =           fatfs_lookup,
    .creat =            fatfs_creat,
    .getdev =           fatfs_getdev,
    .getxattr =     fatfs_getxattr,
    .chattr =           fatfs_chattr,
    .chown =            fatfs_chown,
    .chmode =           fatfs_chmode,
    .mkdir =            fatfs_mkdir,
    .rmdir =            fatfs_rmdir,
    .remove =           fatfs_remove,
    .getname =      fatfs_getname,
    .rename =           fatfs_rename,
    .opendir =      fatfs_opendir,
    .readdir =      fatfs_readdir,
    .rewinddir =        fatfs_rewinddir,
    .closedir =     fatfs_closedir,
    .pathconf =     fatfs_pathconf,
    .dfree =            fatfs_dfree,
    .writelabel =       fatfs_writelabel,
    .readlabel =        fatfs_readlabel,
    .symlink =      fatfs_symlink,
    .readlink =     fatfs_readlink,
    .hardlink =     NULL,
    .fscntl =           NULL,
    .dskchng =      fatfs_dskchng,
    .release =      fatfs_release,
    .dupcookie =        fatfs_dupcookie,
    .sync =         fatfs_sync,

    /* FS_EXT_1 */
    .mknod =            NULL,
    .unmount =      fatfs_unmount,

    /* FS_EXT_2
     */

    /* FS_EXT_3 */
    .stat64 =           NULL,
    .res1 =         0,
    .res2 =         0,
    .res3 =         0,

    .lock = 0, sleepers: 0,
    .block = NULL, deblock: NULL
};

/*
 * device driver
 */

static long _cdecl fatfs_open   (FILEPTR *f);
static long _cdecl fatfs_write  (FILEPTR *f, const char *buf, long bytes);
static long _cdecl fatfs_read   (FILEPTR *f, char *buf, long bytes);
static long _cdecl fatfs_lseek  (FILEPTR *f, long where, int whence);
static long _cdecl fatfs_datime (FILEPTR *f, ushort *time, int rwflag);
static long _cdecl fatfs_close  (FILEPTR *f, int pid);

static DEVDRV fatfs_device =
{
    .open =         fatfs_open,
    .write =            fatfs_write,
    .read =         fatfs_read,
    .lseek =            fatfs_lseek,
    .ioctl =            NULL,
    .datime =           fatfs_datime,
    .close =            fatfs_close,
    .select =           NULL,
    .unselect =     NULL,
    .writeb =           NULL,
    .readb =            NULL
};

/*
 * internal global data definitions
 */

/* FAT boot sector */
typedef struct
{
    uchar   boot_jump[3];   /* Boot strap short or near jump */
    char    system_id[8];   /* Name - can be used to special case partition manager volumes */

    uchar   sector_size[2]; /* bytes per logical sector */
    uchar   cluster_size;   /* sectors/cluster */
    ushort  reserved;   /* reserved sectors */
    uchar   fats;       /* number of FATs */
    uchar   dir_entries[2]; /* root directory entries */
    uchar   sectors[2]; /* number of sectors */
    uchar   media;      /* media code (unused) */
    ushort  fat_length; /* sectors/FAT */
    ushort  secs_track; /* sectors per track */
    ushort  heads;      /* number of heads */
    ULONG   hidden;     /* hidden sectors (unused) */
    ULONG   total_sect; /* number of sectors (if sectors == 0) */

} PACKED _F_BS;

/* FAT volume info */
typedef struct
{
    uchar   drive_number;   /* BIOS drive number */
    uchar   RESERVED;   /* Unused */
    uchar   ext_boot_sign;  /* 0x29 if fields below exist (DOS 3.3+) */

# define EXT_INFO       0x29

    uchar   vol_id[4];  /* Volume ID number */
    char    vol_label[11];  /* Volume label */
    char    fs_type[8]; /* Typically FAT12, FAT16, or FAT32 */

} PACKED _F_VI;

/* FAT32 boot sector */
typedef struct
{
    _F_BS   fbs;        /* normal FAT boot sector */

    ULONG   fat32_length;   /* sectors/FAT */
    ushort  flags;      /* bit 8: fat mirroring, low 4: active fat */

# define FAT32_ActiveFAT_Mask   0x0f
# define FAT32_NoFAT_Mirror 0x80

    ushort  version;    /* major, minor filesystem version */
    ULONG   root_cluster;   /* first cluster in root directory */
    ushort  info_sector;    /* filesystem info sector */
    ushort  backup_boot;    /* backup boot sector */

# define INVALID_SECTOR     0xffff

    ushort  RESERVED2[6];   /* Unused */

} PACKED _F32_BS;

/* FAT32 boot fsinfo */
typedef struct
{
    ULONG   reserved1;  /* Nothing as far as I can tell */
    ULONG   signature;  /* 0x61417272L */

# define FAT32_FSINFOSIG    0x61417272L

    ULONG   free_clusters;  /* Free cluster count.  -1 if unknown */
    ULONG   next_cluster;   /* Most recently allocated cluster. Unused under Linux. */
    ULONG   reserved2[4];

# define _FAT32_BFSINFO_OFF 480 /* offset from the beginning */

} PACKED _FAT32_BFSINFO;

/* fat entry structure */
typedef struct
{
    char    name[11];   /* short name */
    char    attr;       /* file attribut */
    uchar   lcase;      /* used by Windows NT and Linux */
    uchar   ctime_ms;   /* creation time milliseconds */
    ushort  ctime;      /* creation time */
    ushort  cdate;      /* creation date */
    ushort  adate;      /* last access date */
    ushort  stcl_fat32; /* the 12 upper bits for the stcl */
    ushort  time;       /* last modification time */
    ushort  date;       /* last modification date */
    ushort  stcl;       /* start cluster */
    ULONG   flen;       /* file len */

} PACKED _DIR; /* 32 byte */

/* vfat entry structure */
typedef struct
{
    uchar   head;       /* bit 0..4: number of slot, bit 6: endofname */
    uchar   name0_4[10];    /* 5 unicode character */
    char    attr;       /* attribut (0x0f) */
    uchar   unused;     /* not used, reserved, (= 0) */
    uchar   chksum;     /* checksum short name */
    uchar   name5_10[12];   /* 6 unicode character */
    ushort  stcl;       /* start cluster (must be 0) */
    uchar   name11_12[4];   /* 2 unicode character */

} PACKED LDIR; /* 32 byte */

/*
 * file attributes
 */

# define FA_RDONLY  0x01    /* write protected */
# define FA_HIDDEN  0x02    /* hidden */
# define FA_SYSTEM  0x04    /* system */
# define FA_LABEL   0x08    /* label */
# define FA_DIR     0x10    /* subdirectory */
# define FA_CHANGED 0x20    /* archiv bit */
# define FA_VFAT    0x0f    /* VFAT entry */
# define FA_SYMLINK 0x40    /* symbolic link (MagiC style) */

# define FA_TOSVALID    (FA_RDONLY | FA_HIDDEN | FA_SYSTEM | FA_DIR | FA_CHANGED)
# define FA_VALID   (FA_RDONLY | FA_HIDDEN | FA_SYSTEM | FA_DIR | FA_CHANGED | FA_SYMLINK)

# define FAT_PATHMAX    129 /* include '\0' */
# define FAT_NAMEMAX    13  /* include '.' and '\0' */

/* this informations are from Microsoft */
# define VFAT_PATHMAX   VFS_PATH_MAX /* include '\0' */
# define VFAT_NAMEMAX   VFS_NAME_MAX /* include '\0' */

typedef struct cookie COOKIE;

struct cookie
{
    COOKIE  *next;      /* internal usage */
    char    *name;      /* full pathname (own alloc) */
    ulong   links;      /* 'in use' counter */
    ULONG   inode;     /* the native-endian DP_INDEX value */
    UQUAD   generation;
    ulong   stat;       /* access statistic */
    ushort  dev;        /* the device on which is the file */
    ushort  rdev;       /* not used at the moment */
    long    dir;        /* the start cluster of the dir */
    long    offset;     /* the offset in the dir */
    long    stcl;       /* the start cluster */
    ulong   flen;       /* file len */
    _DIR    info;       /* the direntry */
    FILEPTR *open;      /* linked list of opened file ptr (kernel alloc) */
    LOCK    *locks;     /* linked list of locks on this file (own alloc) */
    char    *lastlookup;    /* last lookup fail cache, must be kmalloc'ed */
    long    nextslot;   /* next free slot in directories */
    ushort  slots;      /* number of VFAT slots */
    BOOL retired;               /* detached from its media incarnation */
    ushort  unlinked;   /* entry is unlinked */
};

/* Ordinary on-disk files use the physical SFN slot as their public index.
 * Only entries created or moved during this mount, and slots outside the
 * direct 31-bit range, need a translation. */
typedef struct fat_slot_id {
    struct fat_slot_id *next;
    UQUAD slot;
    ULONG inode;
} FAT_SLOT_ID;
#define FAT_ID_BUCKETS 32

/* internal eXtended bpb */
typedef struct
{
    ulong   recsiz;     /* bytes per sector */
    ulong   clsiz;      /* sectors per cluster */
    ulong   clsizb;     /* bytes per cluster */

    ulong   numcl;      /* total number of clusters */

    ulong   rdrec;      /* root directory rec or stcl if FAT32 */
    ulong   rdlen;      /* root directory size or 0 if FAT32 */
    ulong   datrec;     /* first data sector */

    ulong   fsiz;       /* size of a FAT */
    ulong   fatrec;     /* startsector of !*first*! FAT */
    ushort  fats;       /* number of additional FATs (0 = 1 FAT, 1 = 2 FATs, ...) */
    ushort  ftype;      /* type of FAT */

/* ftype: */
# define FAT_INVALID    0xffff
# define FAT_TYPE_12    2
# define FAT_TYPE_16    0
# define FAT_TYPE_32    1

    /* special for FAT32 */
    ushort  fflag;      /* FAT flag, contain mirror or active FAT status */
    ushort  info;       /* FAT32 info sector, 0 == doesn't exist */
    ushort  version;    /* major/minor version */
    ushort  res;        /* reserved */

} _x_BPB;

/* device info structure */
typedef struct
{
    DI  *di;        /* device identifikator for this drive */

    ushort  rdonly;     /* rdonly flag */
    ushort  clean;      /* volume was clean at mount */
    BOOL clean_pending; /* final clean-bit write still needs confirmation */
    BOOL modified;      /* this mount admitted a write */

    ulong   recsiz;     /* bytes per sector */
    ulong   clsiz;      /* sectors per cluster */
    ulong   clsizb;     /* bytes per cluster */
    ulong   fstart;     /* FAT start - first sector of FAT area */
    ulong   fend;       /* FAT end - last sector of FAT area */
    ulong   flen;       /* FAT len in sectors */
    ulong   rdstart;    /* root dir start */
    ulong   rdlen;      /* root dir len in sectors  */
    ulong   rdentrys;   /* root dir entry's */
    ulong   dstart;     /* 1st cluster sector number */
    ulong   doffset;    /* clusteroffset */
    ulong   numcl;      /* total number of clusters */
    ulong   maxcl;      /* highest valid clnumber */
    ulong   entrys;     /* number of dir entrys in a cluster */

    long    (*getcl)(long, const ushort, ulong);
    long    (*fixcl)(long, const ushort, long);
    long    (*newcl)(long, const ushort);
    long    (*ffree)(      const ushort);

    FAT_SLOT_ID *ids[FAT_ID_BUCKETS];
    ULONG serial;
    COOKIE  root;       /* the root COOKIE for this drive */
    ushort  ftype;      /* the type of the fat */
    ushort  fat2on;     /* is there an active second FAT? */
    long    lastcl;     /* the last allocated cluster */
    long    freecl;     /* free cluster counter, -1 if unknown */

    /* FAT32 extensions */
    ushort  fmirroring; /* status of fat mirroring (flag) */
    ULONG   current_fat;    /* active fat if fat mirroring is disabled */
    UNIT    *info_unit; /* unit descriptor for the info sector */
_FAT32_BFSINFO  *info;      /* info sector pointer */

} DEVINFO;

/* extended open directory descriptor */
typedef struct
{
    ushort  dev;        /* device */
    ushort  rdev;       /* not used at the moment */
    long    stcl;       /* start cluster */
    long    current;    /* current cluster (sector number) */
    long    cl;     /* cluster number */
    long    index;      /* logical index */
    long    real_index; /* index there normal & vfat point */
    UNIT    *u;     /* the locked UNIT */
    _DIR    *info;      /* points to the current _DIR */
} oDIR;

/* extended open file descriptor */
typedef struct
{
    long    mode;       /* the file I/O mode */
    long    current;    /* current cluster */
    long    cl;     /* number of the current cluster */
    long    error;      /* holds the last error */

} FILE;

/*
 * internal global functions
 */

/* help functions */

INLINE char *   fullname    (const COOKIE *c, const char *name);

/* cookie cache access */

INLINE ulong    c_hash_hash (const char *s);
INLINE COOKIE * c_hash_lookup   (register const char *s, register ushort dev);
INLINE void c_hash_install  (register COOKIE *c);
INLINE void c_hash_remove   (register COOKIE *c);

static COOKIE * c_get_cookie    (register char *s);
static void c_del_cookie    (register COOKIE *c);

/* FAT access functions */

static long getcl12     (long cluster, const ushort dev, ulong n);
static long getcl16     (long cluster, const ushort dev, ulong n);
static long getcl32     (long cluster, const ushort dev, ulong n);

static long fixcl12     (long cluster, const ushort dev, long next);
static long fixcl16     (long cluster, const ushort dev, long next);
static long fixcl32     (long cluster, const ushort dev, long next);

static long newcl12     (long cluster, const ushort dev);
static long newcl16     (long cluster, const ushort dev);
static long newcl32     (long cluster, const ushort dev);

static long ffree12     (const ushort dev);
static long ffree16     (const ushort dev);
static long ffree32     (const ushort dev);

/* FAT utility functions */

static long nextcl      (register long cluster, register const ushort dev);
static long del_chain   (long cluster, const ushort dev);

/* DIR help functions */

INLINE void dir2str     (register const char *src, register char *nm);
INLINE void str2dir     (register const char *src, register char *nm);
INLINE long is_exec     (register const char *src);
static int  is_short    (register const char *src, register const char *table);
INLINE long fat_trunc   (register char *dst, const char *src, register long len, COOKIE *dir);
INLINE long vfat_trunc  (register char *dst, const char *src, register long len, COOKIE *dir);
static long make_shortname  (COOKIE *dir, const char *src, char *dst, const COOKIE *original);

/* DIR low lewel access */

INLINE long __opendir   (register oDIR *dir, register const long cluster, register const ushort dev);
INLINE void __closedir  (register oDIR *dir);
INLINE void __updatedir (register oDIR *dir);
static long __seekdir   (register oDIR *dir, register long index);
INLINE long __SEEKDIR   (register oDIR *dir, register long index);
INLINE long __readvfat  (register oDIR *dir, char *lname, long size);
static long __nextdir   (register oDIR *dir, char *name, long size);

static long search_cookie   (COOKIE *dir, COOKIE **found, const char *name, int mode);
static long write_cookie    (COOKIE *c);
static void delete_cookie   (COOKIE *c);
static void rel_cookie  (COOKIE *c);
static long unlink_cookie   (COOKIE *c);
static long make_cookie (COOKIE *dir, COOKIE **new, const char *name, int attr);

/* device check and initialization */

INLINE long val_bpb     (_x_BPB *xbpb, ushort drv);
INLINE long get_bpb     (_x_BPB *xbpb, DI *di);
static DEVINFO *get_devinfo (const ushort drv, long *err);

/* special FAT32 extension */

INLINE void val_fat32info   (register const ushort dev);
INLINE void upd_fat32info   (register const ushort dev);

/* internal device driver functions */

static long __FIO       (FILEPTR *f, char *buf, long bytes, ushort mode);

/* mode values: */
# define    READ        0
# define    WRITE       1

/* debugging functions */

#  define FAT_ASSERT(x)
#  define FAT_FORCE(x)      { FORCE x; }
#  define FAT_ALERT(x)      { ALERT x; }
#  define FAT_DEBUG(x)
#  define FAT_DEBUG_PRINTDIR(x)
#  define FAT_DEBUG_COOKIE(x)
#  define FAT_DEBUG_HASH(x)

#  define FAT_DEBUG_ON
#  define FAT_DEBUG_OFF

/* END definition part */
/****************************************************************************/

/****************************************************************************/
/* BEGIN global data definition & access implementation */

/*
 * shortnames are returned in lower case
 * global flag
 */

# define LCASE(dev) (__lcase_flag)
static ushort __lcase_flag = 0;

/*
 * global device info array
 */

static struct
{
    DEVINFO *info;      /* device information */
    ushort  valid;      /* validation flag */

/* valid: */
# define INVALID        0
# define VALID          1

    ushort  __vfat;     /* VFAT configuration */
    ushort  __slnk;     /* symbolic link configuration */

    ushort  __new_mode; /* newname mode configuration */
const   char *  __table;    /* current character table */

    ushort  __uid;      /* root permissions */
    ushort  __gid;
    ushort  __mode;

    ushort  res;        /* reserved */

} devinfo[NUM_DRIVES];

/*
 * makros for easy access
 */

# define DEVINFO(dev)   (devinfo[(dev)])

# define BPB(dev)   (DEVINFO (dev).info)
# define BPBVALID(dev)  (DEVINFO (dev).valid)

# define VFAT(dev)  (DEVINFO (dev).__vfat)
# define SLNK(dev)  (DEVINFO (dev).__slnk)
# define NAME_MODE(dev) (DEVINFO (dev).__new_mode)
# define DEFAULT_T(dev) (DEVINFO (dev).__table)
# define ROOT_UID(dev)  (DEVINFO (dev).__uid)
# define ROOT_GID(dev)  (DEVINFO (dev).__gid)
# define ROOT_MODE(dev) (DEVINFO (dev).__mode)

# define DI(dev)    (BPB (dev)->di)
# define RCOOKIE(dev)   (&(BPB (dev)->root))

# define RDONLY(dev)    (BPB (dev)->rdonly)
# define CLEAN(dev) (BPB (dev)->clean)

# define SECSIZE(dev)   (BPB (dev)->recsiz)
# define CLUSTSIZE(dev) (BPB (dev)->clsizb)
# define CLSIZE(dev)    (BPB (dev)->clsiz)
# define CLUSTER(dev)   (BPB (dev)->numcl)
# define MINCL(dev) (2)
# define MAXCL(dev) (BPB (dev)->maxcl)
# define ROOT(dev)  (BPB (dev)->rdstart)
# define ROOTSIZE(dev)  (BPB (dev)->rdlen)
# define ROOTENTRYS(dev)(BPB (dev)->rdentrys)
# define CLFIRST(dev)   (BPB (dev)->dstart)
# define DOFFSET(dev)   (BPB (dev)->doffset)
# define FATSTART(dev)  (BPB (dev)->fstart)
# define FATEND(dev)    (BPB (dev)->fend)
# define FATSIZE(dev)   (BPB (dev)->flen)
# define FAT2ON(dev)    (BPB (dev)->fat2on)
# define ENTRYS(dev)    (BPB (dev)->entrys)

# define FAT_TYPE(dev)  (BPB (dev)->ftype)
# define LASTALLOC(dev) (BPB (dev)->lastcl)
# define FREECL(dev)    (BPB (dev)->freecl)
# define FAT32(dev) (FAT_TYPE (dev) == FAT_TYPE_32)

/* special for FAT32 */
# define FAT32mirr(dev) (BPB (dev)->fmirroring)
# define FAT32prim(dev) (BPB (dev)->current_fat)
# define FAT32infu(dev) (BPB (dev)->info_unit)
# define FAT32info(dev) (BPB (dev)->info)

/* avoid root dir fragmentation */
# define FAT32_ROFF 32

/*
 * makros for cluster to sector and sector to cluster calculation
 */

INLINE ulong
C2S (register long cluster, ushort dev)
{
    return ((cluster * CLSIZE (dev)) + DOFFSET (dev));
}
INLINE long
S2C (register ulong sector, ushort dev)
{
    return ((sector - DOFFSET (dev)) / CLSIZE (dev));
}

/*
 * low level access
 * the routines verify the correct position
 */

INLINE UNIT *
bio_boot_read (DI *di)
{
    return bio.read (di, 0, di->pssize);
}

INLINE UNIT *
bio_fat_getunit (const ushort dev, ulong sector, ulong blocksize)
{
    if ((sector >= FATSTART (dev)) && (sector <= FATEND (dev)))
        return bio.getunit (DI (dev), sector, blocksize);

    FAT_ALERT (("FATFS [%c]: bio_fat_getunit: out of range (%ld [%ld,%ld]), aborted",
            DriveToLetter(dev), sector, FATSTART (dev), FATEND (dev)));
    return NULL;
}

INLINE UNIT *
bio_fat_read (const ushort dev, ulong sector, ulong blocksize)
{
    if ((sector >= FATSTART (dev)) && (sector <= FATEND (dev)))
        return bio.read (DI (dev), sector, blocksize);

    FAT_ALERT (("FATFS [%c]: bio_fat_read: out of range (%ld [%ld,%ld]), aborted",
            DriveToLetter(dev), sector, FATSTART (dev), FATEND (dev)));
    return NULL;
}

INLINE long
bio_fat_l_read (const ushort dev, ulong sector, ulong blocks, ulong blocksize, void *buf)
{
    if ((sector >= FATSTART (dev)) && (sector + blocks - 1 <= FATEND (dev)))
        return bio.l_read (DI (dev), sector, blocks, blocksize, buf);

    FAT_ALERT (("FATFS [%c]: bio_fat_l_read: out of range (%ld+%ld [%ld,%ld]), aborted",
            DriveToLetter(dev), sector, blocks, FATSTART (dev), FATEND (dev)));
    return EREAD;
}

INLINE UNIT *
bio_root_read (const ushort dev, ulong sector)
{
    register const ulong blocksize = SECSIZE (dev);

    if (sector > FATEND (dev) && sector < CLFIRST (dev))
        return bio.read (DI (dev), sector, blocksize);

    FAT_ALERT (("FATFS [%c]: bio_root_read: out of range (%ld [%ld,%ld]), aborted",
            DriveToLetter(dev), sector, FATEND (dev), CLFIRST (dev)));
    return NULL;
}

INLINE UNIT *
bio_data_getunit (const ushort dev, long cluster)
{
    register const ulong sector = C2S (cluster, dev);
    register const ulong blocksize = CLUSTSIZE (dev);

    if (cluster >= MINCL (dev) && (ulong)cluster < MAXCL (dev)
        && sector >= CLFIRST (dev))
        return bio.getunit (DI (dev), sector, blocksize);

    FAT_ALERT (("FATFS [%c]: bio_data_getunit: out of range (%ld [%ld] %ld [%ld]), aborted",
            DriveToLetter(dev), cluster, MAXCL (dev), sector, CLFIRST (dev)));
    return NULL;
}

INLINE UNIT *
bio_data_read (const ushort dev, long cluster)
{
    register const ulong sector = C2S (cluster, dev);
    register const ulong blocksize = CLUSTSIZE (dev);

    if (cluster >= MINCL (dev) && (ulong)cluster < MAXCL (dev)
        && sector >= CLFIRST (dev))
        return bio.read (DI (dev), sector, blocksize);

    FAT_ALERT (("FATFS [%c]: bio_data_read: out of range (%ld [%ld] %ld [%ld]), aborted",
            DriveToLetter(dev), cluster, MAXCL (dev), sector, CLFIRST (dev)));
    return NULL;
}

INLINE long
bio_data_l_read (const ushort dev, long cluster, ulong blocks, void *buf)
{
    register const ulong sector = C2S (cluster, dev);
    register const ulong blocksize = CLUSTSIZE (dev);

    if (cluster >= MINCL (dev) && cluster+blocks <= MAXCL (dev)
        && sector >= CLFIRST (dev))
        return bio.l_read (DI (dev), sector, blocks, blocksize, buf);

    FAT_ALERT (("FATFS [%c]: bio_data_l_read: out of range (%ld,%ld [%ld] %ld [%ld]), aborted",
            DriveToLetter(dev), cluster, blocks, MAXCL (dev), sector, CLFIRST (dev)));
    return EREAD;
}

INLINE long
bio_data_l_write (const ushort dev, long cluster, ulong blocks, void *buf)
{
    register const ulong sector = C2S (cluster, dev);
    register const ulong blocksize = CLUSTSIZE (dev);

    if (cluster >= MINCL (dev) && cluster+blocks <= MAXCL (dev)
        && sector >= CLFIRST (dev))
        return bio.l_write (DI (dev), sector, blocks, blocksize, buf);

    FAT_ALERT (("FATFS [%c]: bio_data_l_write: out of range (%ld,%ld [%ld] %ld [%ld]), aborted",
            DriveToLetter(dev), cluster, blocks, MAXCL (dev), sector, CLFIRST (dev)));
    return EWRITE;
}

/*
 * FAT access help functions
 */

INLINE long
GETCL (register long cluster, register const ushort dev, register long offset)
{
    return (offset > 0) ? (*(BPB (dev)->getcl))(cluster, dev, offset) : cluster;
}

INLINE long
FIXCL (register long cluster, register const ushort dev, register long next)
{
    return (*(BPB (dev)->fixcl))(cluster, dev, next);
}

INLINE long
NEWCL (register long cluster, register const ushort dev)
{
    return (*(BPB (dev)->newcl))(cluster, dev);
}

INLINE long
NEXTCL (register long cluster, register const ushort dev, register const long mode)
{
    return (mode == READ) ? GETCL (cluster, dev, 1) : nextcl (cluster, dev);
}

INLINE long
DFREE (const fcookie *dir, ulong *buf)
{
    const ushort dev = dir->dev;

    if (FREECL (dev) < 0)
        FREECL (dev) = (*(BPB (dev)->ffree))(dev);

    *buf++ = FREECL (dev);
    *buf++ = CLUSTER (dev);
    *buf++ = SECSIZE (dev);
    *buf   = CLSIZE (dev);

    return E_OK;
}

/*
 * help functions
 */

INLINE char *
fullname (const COOKIE *c, const char *name)
{
    register long len = strlen (c->name);
    register char *full;

    full = kmalloc (len + strlen (name) + 2);
    if (full)
    {
        (void) strcpy (full, c->name);
        *(full + len) = '\\';
        (void) strcpy (full + len + 1, name);
    }
    else
    {
        FAT_ALERT (("FATFS: kmalloc failed on: fullname (%s, %s)", c->name, name));
    }

    return full;
}

static UQUAD physical_slot(ushort dev, const UNIT *unit, const _DIR *entry)
{
    return (UQUAD)unit->sector * (SECSIZE(dev) / sizeof(*entry)) +
           (entry - (const _DIR *)unit->data);
}

static FAT_SLOT_ID **slot_id(DEVINFO *volume, UQUAD slot)
{
    FAT_SLOT_ID **link = &volume->ids[(slot ^ (slot >> 13)) % FAT_ID_BUCKETS];
    while (*link && (*link)->slot != slot)
        link = &(*link)->next;
    return link;
}

static void forget_slot(DEVINFO *volume, UQUAD slot)
{
    FAT_SLOT_ID **link = slot_id(volume, slot);
    FAT_SLOT_ID *old = *link;
    if (old) {
        *link = old->next;
        kfree(old);
    }
}

static void forget_indices(DEVINFO *volume)
{
    unsigned i;
    for (i = 0; i < FAT_ID_BUCKETS; i++) {
        FAT_SLOT_ID *entry = volume->ids[i];
        while (entry) {
            FAT_SLOT_ID *next = entry->next;
            kfree(entry);
            entry = next;
        }
        volume->ids[i] = NULL;
    }
}

/* Reserve a new translation before publishing a directory mutation. An
 * open unlinked cookie keeps its inode even after another file takes its slot. */
static long assign_index(DEVINFO *volume, UQUAD slot, ULONG previous, BOOL new_file, ULONG *index)
{
    FAT_SLOT_ID **link = slot_id(volume, slot);
    FAT_SLOT_ID *id;
    if (*link) {
        if (previous || new_file)
            return EINTERNAL;
        *index = (*link)->inode;
        return E_OK;
    }
    if (!previous && !new_file && slot > 1 && slot <= INT32_MAX) {
        *index = (ULONG)slot;
        return E_OK;
    }
    if (!previous && volume->serial == INT32_MAX)
        return ERANGE;
    id = kmalloc(sizeof(*id));
    if (!id)
        return ENOMEM;
    id->slot = slot;
    id->inode = previous ? previous : (0x80000000UL | ++volume->serial);
    id->next = NULL;
    *link = id;
    *index = id->inode;
    return E_OK;
}

/*
 * cookie hash table
 */

# define COOKIE_HASHBITS    9
# define COOKIE_CACHE       (1UL << COOKIE_HASHBITS)
# define COOKIE_HASHMASK    (COOKIE_CACHE - 1)

static COOKIE cookies[COOKIE_CACHE];
static COOKIE *ctable[COOKIE_CACHE];

# define COOKIE_CACHE_HIT(dev)
# define COOKIE_CACHE_MISS(dev)

/* ?
 *  prevhash = (prevhash << 4) | (prevhash >> 28);
 *  return prevhash ^ TOUPPER (c);
 */

INLINE ulong
c_hash_hash (const char *s)
{
    register ulong hash = 0;

    while (*s)
    {
        hash = ((hash << 5) - hash) + vfat_fold_next(&s);
    }

    hash ^= (hash >> COOKIE_HASHBITS) ^ (hash >> (COOKIE_HASHBITS << 1));

    return hash & COOKIE_HASHMASK;
}

INLINE COOKIE *
c_hash_lookup (register const char *s, register ushort dev)
{
    register const ulong hashval = c_hash_hash (s);
    register COOKIE *c;

    for (c = ctable[hashval]; c != NULL; c = c->next)
    {
        if ((dev == c->dev) && vfat_equal(c->name, s))
        {

            COOKIE_CACHE_HIT (dev);
            return c;
        }
    }

    COOKIE_CACHE_MISS (dev);
    return NULL;
}

INLINE void
c_hash_install (register COOKIE *c)
{
    register const ulong hashval = c_hash_hash (c->name);

    c->next = ctable[hashval];
    ctable[hashval] = c;

}

INLINE void
c_hash_remove  (register COOKIE *c)
{
    register const ulong hashval = c_hash_hash (c->name);
    register COOKIE **temp = & ctable[hashval];

    while (*temp)
    {
        if (*temp == c)
        {
            *temp = c->next;
            break;
        }
        temp = &(*temp)->next;
    }
}

/*
 * Get new cookie from cookie cache by searching an unused cache entry.
 * If a cookie is found (normal case) it's initialized with the name
 * argument and installed in the hash table.
 *
 * NOTE: If the function succeed ownership of the argument is moved into the
 *       newly allocated cookie.
 */
static COOKIE *
c_get_cookie (register char *s)
{
    static long count = 0;
    register long i;

    for (i = 0; i < COOKIE_CACHE; i++)
    {
        count++; if (count == COOKIE_CACHE) count = 0;
        {
            register COOKIE *c = &(cookies[count]);
            if (c->links == 0)
            {
                if (c->name)
                    c_del_cookie (c);

                c->name = s;
                c->links = 1;

                c_hash_install (c);

                return c;
            }
        }
    }

    FAT_ALERT (("FATFS: c_get_cookie: no free COOKIE found for %s", s));

    return NULL;
}

static void
c_del_cookie (register COOKIE *c)
{

    c_hash_remove (c);

    if (c->open)
        FAT_ALERT (("FATFS [%c]: open FILEPTR detected in: c_del_cookie (%s)", DriveToLetter(c->dev), c->name));

    if (c->locks)
        FAT_ALERT (("FATFS [%c]: open LOCKS detected in: c_del_cookie (%s)", DriveToLetter(c->dev), c->name));

    if (c->lastlookup)
        kfree (c->lastlookup);

    kfree (c->name);
    mint_bzero (c, sizeof (*c));
}

void mint_fat_reclaim(void)
{
    unsigned i;
    for (i = 0; i < COOKIE_CACHE; i++) {
        COOKIE *c = &cookies[i];
        if (c->name && !c->links)
            c_del_cookie(c);
    }
}

/* END global data & access implementation */
/****************************************************************************/

/****************************************************************************/
/* BEGIN FAT access functions */

/*
 * makros for FAT validation
 */

# define FAT_VALID12(cl, dev)   (((cl) >= MINCL (dev)) && ((cl) < MAXCL (dev)))
# define FAT_VALID16(cl, dev)   (((cl) >= MINCL (dev)) && ((cl) < MAXCL (dev)))
# define FAT_VALID32(cl, dev)   (((cl) >= MINCL (dev)) && ((cl) < MAXCL (dev)))

# define FAT_LAST12(cl)     ((cl) > 0x00000ff7L)
# define FAT_LAST16(cl)     ((cl) > 0x0000fff7L)
# define FAT_LAST32(cl)     ((cl) > 0x0ffffff7L)

# define FAT_BAD12(cl)      (((cl) > 0x00000fefL) && ((cl) < 0x00000ff8L))
# define FAT_BAD16(cl)      (((cl) > 0x0000ffefL) && ((cl) < 0x0000fff8L))
# define FAT_BAD32(cl)      (((cl) > 0x0fffffefL) && ((cl) < 0x0ffffff8L))

# define FAT_FREE(cl)       ((cl) == 0)

/*
 * makros for FAT values
 */

# define CLLAST12       (0x00000fffL)
# define CLLAST16       (0x0000ffffL)
# define CLLAST32       (0x0fffffffL)

# define CLBAD12        (0x00000ff7L)
# define CLBAD16        (0x0000fff7L)
# define CLBAD32        (0x0ffffff7L)

# define CLEANFLAG16        (0x00008000L)
# define CLEANFLAG32        (0x08000000L)

/*
 * generic mapped macros
 */

# define CLFREE         ( 0L)
# define CLLAST         (-1L)
# define CLBAD          (-2L)
# define CLILLEGAL      (-3L)

/*
 * stlc (start cluster) access
 */

# define GET32_STCL(dir)    get32_stcl (dir)
# define PUT32_STCL(dir, cl)    put32_stcl (dir, cl)

INLINE long
get32_stcl (_DIR *dir)
{
    return (((ulong) (le2cpu16 (dir->stcl_fat32))) << 16) | le2cpu16 (dir->stcl);
}

INLINE void
put32_stcl (_DIR *dir, long cl)
{
    dir->stcl = cpu2le16 ((ushort) cl);
    dir->stcl_fat32 = cpu2le16 ((ushort) (cl >> 16));
}

INLINE long
GET_STCL (_DIR *dir, ushort dev)
{
    return FAT32 (dev) ? GET32_STCL (dir) : le2cpu16 (dir->stcl);
}

INLINE void
PUT_STCL (_DIR *dir, ushort dev, long cl)
{
    if (FAT32 (dev))
    {
        PUT32_STCL (dir, cl);
    }
    else
    {
        dir->stcl = cpu2le16 ((ushort) cl);
    }
}

/*
 * getcl??:
 * --------
 * get the contents of the fat entry 'cluster' [repeat n]
 *
 * return: cluster number to be linked or
 *         negative error number:
 *          CLFREE    ... free
 *          CLLAST    ... last in linked list
 *          CLBAD     ... bad cluster
 *          CLILLEGAL ... illegal value
 *          EREAD     ... read fail
 *
 * fixcl??:
 * --------
 * set the contents of the fat entry 'cluster'
 * to link to 'next';
 * next can be pos. value or CLFREE, CLLAST, CLBAD
 *
 * newcl??:
 * ------------
 * allocate a new cluster
 *
 * ffree??:
 * --------
 * fat free - return the number of free cluster
 *
 */

/*
 * get cluster
 */

static long
getcl12 (long cluster, const ushort dev, ulong n)
{

    /* input validation */
    if (!FAT_VALID12 (cluster, dev))
    {
        return CLILLEGAL;
    }

    {
        register const ulong entrys = SECSIZE (dev) << 1; /* we read 3 sectors */
        register ulong old_sector = 0; /* always invalid for FAT start */
        UNIT *u = NULL;

        do {
            register const ulong sector = FATSTART (dev) + ((cluster / entrys) * 3);
            register const ulong offset = ((cluster % entrys) * 12) / 8;
            register long newcl;
            long prevcluster = cluster;

            if (sector != old_sector)
            {
                register long sectors;

                sectors = FATSIZE (dev) - (sector - FATSTART (dev));
                sectors = MIN (3, sectors);

                old_sector = sector;
                u = bio_fat_read (dev, sector, SECSIZE (dev) * sectors);
                if (!u)
                {
                    return EREAD;
                }
            }

            /* copy the entry */
            newcl = WPEEK_INTEL (u->data + offset);

            /* mask out the 12 bits */
            if (cluster & 1)
                cluster = newcl >> 4;
            else
                cluster = newcl & 0x0fff;

            /* entry valid? */
            if (!FAT_VALID12 (cluster, dev))
            {
                register long ret;

                FAT_FREE (cluster) ? (ret = CLFREE) :
                FAT_LAST12 (cluster) ? (ret = CLLAST) :
                FAT_BAD12  (cluster) ? (ret = CLBAD) :
                ({
                    ret = CLILLEGAL;
                    FAT_ALERT (("FATFS [%c]: FAT corrupted, illegal successor %lu for cluster %lu!", DriveToLetter(dev), cluster, prevcluster));
                });

                return ret;
            }
        }
        while (--n);
    }

    return cluster;
}

static long
getcl16 (long cluster, const ushort dev, ulong n)
{

    /* input validation */
    if (!FAT_VALID16 (cluster, dev))
    {
        return CLILLEGAL;
    }

    {
        register const ulong entrys = SECSIZE (dev) >> 1;
        register ulong old_sector = 0; /* always invalid for FAT start */
        UNIT *u = NULL;

        do {
            register const ulong sector = FATSTART (dev) + cluster / entrys;
            register const ulong offset = cluster % entrys;
            long prevcluster = cluster;

            if (sector != old_sector)
            {
                old_sector = sector;
                u = bio_fat_read (dev, sector, SECSIZE (dev));
                if (!u)
                {
                    return EREAD;
                }
            }

            /* copy the entry */
            cluster = le2cpu16 (*(((ushort *) u->data) + offset));

            /* entry valid? */
            if (!FAT_VALID16 (cluster, dev))
            {
                register long ret;

                FAT_FREE (cluster) ? (ret = CLFREE) :
                FAT_LAST16 (cluster) ? (ret = CLLAST) :
                FAT_BAD16  (cluster) ? (ret = CLBAD) :
                ({
                    ret = CLILLEGAL;
                    FAT_ALERT (("FATFS [%c]: FAT corrupted, illegal successor %lu for cluster %lu!", DriveToLetter(dev), cluster, prevcluster));
                });

                return ret;
            }
        }
        while (--n);
    }

    return cluster;
}

static long
getcl32 (long cluster, const ushort dev, ulong n)
{

    /* input validation */
    if (!FAT_VALID32 (cluster, dev))
    {
        return CLILLEGAL;
    }

    {
        register const ulong entrys = SECSIZE (dev) >> 2;
        register ulong old_sector = 0; /* always invalid for FAT start */
        UNIT *u = NULL;

        do {
            register const ulong sector = FAT32prim (dev) + cluster / entrys;
            register const ulong offset = cluster % entrys;
            long prevcluster = cluster;

            if (sector != old_sector)
            {
                old_sector = sector;
                u = bio_fat_read (dev, sector, SECSIZE (dev));
                if (!u)
                {
                    return EREAD;
                }
            }

            /* copy the entry */
            cluster = le2cpu32 (*(((ULONG *) u->data) + offset));

            /* the highest 4 Bits are reserved, mask out */
            cluster &= 0x0fffffffL;

            /* entry valid? */
            if (!FAT_VALID32 (cluster, dev))
            {
                register long ret;

                FAT_FREE (cluster) ? (ret = CLFREE) :
                FAT_LAST32 (cluster) ? (ret = CLLAST) :
                FAT_BAD32  (cluster) ? (ret = CLBAD) :
                ({
                    ret = CLILLEGAL;
                    FAT_ALERT (("FATFS [%c]: FAT corrupted, illegal successor %lu for cluster %lu!", DriveToLetter(dev), cluster, prevcluster));
                });

                return ret;
            }
        }
        while (--n);
    }

    return cluster;
}

/*
 * fix cluster
 */

/* A mutation acquires every participating FAT copy before modifying any.
 * Preserve the adjacent FAT12 nibble and FAT32 reserved bits in each copy. */
static long change_fat_entry(ushort dev, ulong sector, ulong bytes, ulong offset,
                             unsigned width, ULONG mask, ULONG value, BOOL mirrored)
{
    UNIT *copies[2];
    unsigned count = mirrored ? FAT2ON(dev) + 1 : 1;
    unsigned i;

    if (!count || count > 2 || width > bytes || offset > bytes - width)
        return EREAD;
    for (i = 0; i < count; ++i) {
        copies[i] = bio_fat_read(dev, sector + i * FATSIZE(dev), bytes);
        if (!copies[i]) {
            while (i)
                bio.unlock(copies[--i]);
            return EREAD;
        }
        bio.lock(copies[i]);
    }
    for (i = 0; i < count; ++i) {
        UBYTE *p = copies[i]->data + offset;
        ULONG old = WPEEK_INTEL(p);
        if (width == 4)
            old |= (ULONG)WPEEK_INTEL(p + 2) << 16;
        old = (old & ~mask) | (value & mask);
        WPOKE_INTEL(p, (UWORD)old);
        if (width == 4)
            WPOKE_INTEL(p + 2, (UWORD)(old >> 16));
        bio_MARK_MODIFIED((&bio), copies[i]);
        bio.unlock(copies[i]);
    }
    return E_OK;
}

static long
fixcl12(long cluster, const ushort dev, long next)
{
    ulong entries = SECSIZE(dev) * 2;
    ulong group, offset, sectors;
    unsigned shift;

    if (!FAT_VALID12(cluster, dev))
        return CLILLEGAL;
    group = (cluster / entries) * 3;
    offset = ((cluster % entries) * 3) / 2;
    sectors = MIN(3UL, FATSIZE(dev) - group);
    shift = (cluster & 1) ? 4 : 0;
    if (next == CLLAST) next = CLLAST12;
    if (next == CLBAD) next = CLBAD12;
    return change_fat_entry(dev, FATSTART(dev) + group, sectors * SECSIZE(dev),
                            offset, 2, 0xfffUL << shift, (ULONG)next << shift, TRUE);
}

static long
fixcl16(long cluster, const ushort dev, long next)
{
    ulong entries = SECSIZE(dev) / 2;

    if (!FAT_VALID16(cluster, dev))
        return CLILLEGAL;
    if (next == CLLAST) next = CLLAST16;
    if (next == CLBAD) next = CLBAD16;
    return change_fat_entry(dev, FATSTART(dev) + cluster / entries, SECSIZE(dev),
                            2 * (cluster % entries), 2, 0xffff, (ULONG)next, TRUE);
}

static long
fixcl32(long cluster, const ushort dev, long next)
{
    ulong entries = SECSIZE(dev) / 4;

    if (!FAT_VALID32(cluster, dev))
        return CLILLEGAL;
    if (next == CLLAST) next = CLLAST32;
    if (next == CLBAD) next = CLBAD32;
    return change_fat_entry(dev, FAT32prim(dev) + cluster / entries, SECSIZE(dev),
                            4 * (cluster % entries), 4, 0x0fffffffUL, (ULONG)next,
                            FAT32mirr(dev));
}

/*
 * new cluster
 */

static long
newcl12 (register long cluster, register const ushort dev)
{
    register const long min = MINCL (dev);
    register const long max = MAXCL (dev);
    register long i;

    if (cluster == 0)
    {
        cluster = LASTALLOC (dev);
    }

    /* search free cluster */
    for (i = 2; i < max; i++)
    {
        /* out of range? */
        long value;
        if (cluster < min || cluster >= max)
        {
            cluster = 2;
        }
        value = getcl12(cluster, dev, 1);
        if (value == EREAD)
            return value;
        if (value != CLFREE)
        {
            cluster++;
        }
        else
        {
            /* yes, found a free cluster */
            LASTALLOC (dev) = cluster;

            return cluster;
        }
    }

    /* disk full */
    return EACCES;
}

static long
newcl16 (register long cluster, register const ushort dev)
{
    long entrys = SECSIZE (dev) >> 1;
    long todo = FATSIZE (dev) + 1;
    long sector;
    register long i;

    if (cluster == 0)
    {
        cluster = LASTALLOC (dev);
    }

    sector = FATSTART (dev) + cluster / entrys;
    i = cluster % entrys;
    cluster -= i;

    do {
        UNIT *u;

        u = bio_fat_read (dev, sector, SECSIZE (dev));
        if (u)
        {
            /* recalc entrys if overflow */
            if ((cluster + entrys) > MAXCL (dev))
            {
                entrys = MAXCL (dev) - cluster;
            }

            /* search a free cluster */
            {
                register ushort *value = (ushort *) u->data;
                while (i < entrys)
                {
                    if (!*(value + i))
                    {
                        cluster += i;
                        LASTALLOC (dev) = cluster;

                        return cluster;
                    }
                    i++;
                }
            }

            cluster += entrys;
            sector++;
            i = 0;
            if (sector >= (FATSTART (dev) + FATSIZE (dev)))
            {
                cluster = 0;
                entrys = SECSIZE (dev) >> 1;
                sector = FATSTART (dev);
                i = 2;
            }
        }
    }
    while (--todo);

    /* disk full */
    return EACCES;
}

static long
newcl32 (register long cluster, register const ushort dev)
{
    long entrys = SECSIZE (dev) >> 2;
    long todo = FATSIZE (dev) + 1;
    long sector;
    register long i;

    if (cluster == 0)
    {
        cluster = LASTALLOC (dev);
    }

    sector = FAT32prim (dev) + cluster / entrys;
    i = cluster % entrys;
    cluster -= i;

    do {
        UNIT *u;

        u = bio_fat_read (dev, sector, SECSIZE (dev));
        if (u)
        {
            /* recalc entrys if overflow */
            if ((cluster + entrys) > MAXCL (dev))
            {
                entrys = MAXCL (dev) - cluster;
            }

            /* search a free cluster */
            {
                register ULONG *value = (ULONG *) u->data;
                while (i < entrys)
                {
                    /* the highest 4 bits are reserved
                     * -> the lower 4 bits (in the unswapped value)
                     *    are reserved
                     */
                    if ((le2cpu32(value[i]) & 0x0fffffffUL) == 0)
                    {
                        cluster += i;
                        LASTALLOC (dev) = cluster;

                        return cluster;
                    }

                    i++;
                }
            }

            cluster += entrys;
            sector++;
            i = 0;
            if (sector >= (FAT32prim (dev) + FATSIZE (dev)))
            {
                cluster = 0;
                entrys = SECSIZE (dev) >> 2;
                sector = FAT32prim (dev);
                i = 2;
            }
        }
    }
    while (--todo);

    /* disk full */
    return EACCES;
}

/*
 * fat free
 */

static long
ffree12 (const ushort dev)
{
    register long count = 0;
    /*
     * use GETCL (slow)
     */
    {
        register long i;
        for (i = 2; i <= MAXCL (dev); i++)
            if (!getcl12 (i, dev, 1))
                count++;
    }

    return count;
}

static long
ffree16 (const ushort dev)
{
    register long count = 0;
    /*
     * read fat direct
     */
    {   long entrys = SECSIZE (dev) >> 1;   /* FAT entrys per sector */
        long sector = FATSTART (dev);       /* the final startsector to read */
        long todo = FATSIZE (dev);      /* number of sectors to read */
        long cluster = 0;

        do {
            UNIT *u;

            u = bio_fat_read (dev, sector, SECSIZE (dev));
            if (u)
            {
                /* recalc max if overflow */
                if ((cluster + entrys) > MAXCL (dev))
                {
                    entrys = MAXCL (dev) - cluster;
                }

                /* count the free cluster */
                {
                    register ushort *value = (ushort *) u->data;
                    register long i = 0;
                    if (cluster == 0)
                    {
                        value++; value++;
                        i = 2;
                    }
                    for (; i < entrys; i++)
                    {
                        if (!*value++)
                            count++;
                    }
                }
                cluster += entrys;
                sector++;
            }
        }
        while (--todo);
    }

    return count;
}

static long
ffree32 (const ushort dev)
{
    register long count = 0;
    /*
     * read fat direct
     */
    {   long entrys = SECSIZE (dev) >> 2;   /* FAT entrys per sector */
        long sector = FAT32prim (dev);      /* the final startsector to read */
        long todo = FATSIZE (dev);      /* number of sectors to read */

        ulong *fat;

        fat = kmalloc (SECSIZE (dev) * todo);
        if (fat)
        {
            if (bio_fat_l_read (dev, sector, todo, SECSIZE (dev), fat))
            {

                kfree (fat);
                fat = NULL;
            }
        }
        else
        {
        }

        if (fat)
        {
            register ulong *value = fat + 2;
            register long i;

            for (i = MAXCL (dev); i > 2; i--)
            {
                /* the highest 4 bits are reserved
                 * -> the lower 4 bits (in the unswapped value)
                 *    are reserved
                 */
                if ((*value++ & ~0xf0) == 0)
                    count++;
            }

            kfree (fat);
        }
        else
        {
            long cluster = 0;

            do {
                UNIT *u;

                u = bio_fat_read (dev, sector, SECSIZE (dev));
                if (u)
                {
                    /* recalc max if overflow */
                    if ((cluster + entrys) > MAXCL (dev))
                    {
                        entrys = MAXCL (dev) - cluster;
                    }

                    /* count the free cluster */
                    {
                        register ULONG *value = (ULONG *) u->data;
                        register long i = 0;
                        if (cluster == 0)
                        {
                            value++; value++;
                            i = 2;
                        }
                        for (; i < entrys; i++)
                        {
                            /* the highest 4 bits are reserved
                             * -> the lower 4 bits (in the unswapped value)
                             *    are reserved
                             */
                            if ((*value++ & ~0xf0) == 0)
                                count++;
                        }
                    }
                    cluster += entrys;
                    sector++;
                }
            }
            while (--todo);
        }
    }

    return count;
}

/* END FAT access functions */
/****************************************************************************/

/****************************************************************************/
/* BEGIN FAT utility functions */

/*
 * nextcl:
 * -------
 * get the next cluster; at the end of the cluster chain is
 * a new cluster is allocated
 *
 * del_chain:
 * ----------
 * delete the cluster chain started at cluster
 */

static long
nextcl (register long cluster, register const ushort dev)
{
    register long content =
        (cluster == 0) ? CLLAST : GETCL (cluster, dev, 1);

    if (content == 0)
    {
        FAT_ALERT (("fatfs.c: nextcl: content = 0!"));
    }

    if (content == CLLAST)
    {
        /* last, alloc a new cluster */

        content = NEWCL (cluster, dev);
        if (content > 0)
        {
            register long r;

            r = FIXCL (content, dev, CLLAST);
            if (r) return r;

            /* decrease free cluster counter */
            if (!(FREECL (dev) < 0))
            {
                FREECL (dev)--;
            }

            if (cluster)
            {
                r = FIXCL (cluster, dev, content);
                if (r) {
                    if (FIXCL(content, dev, 0) == E_OK && FREECL(dev) >= 0)
                        FREECL(dev)++;
                    return r;
                }
            }
        }
    }

    return content;
}

static long
del_chain (long cluster, const ushort dev)
{
    register long next;

    next = GETCL (cluster, dev, 1);
    while (next > 0)
    {
        register long r;

        r = FIXCL (cluster, dev, 0);
        if (r == 0)
        {
            /* increase free cluster counter */
            if (!(FREECL (dev) < 0))
            {
                FREECL (dev)++;
            }

            cluster = next;
            next = GETCL (cluster, dev, 1);
        }
        else
        {
            return r;
        }
    }

    if (next == CLLAST)
    {
        register long r;

        r = FIXCL (cluster, dev, 0);
        if (r == 0)
        {
            /* increase free cluster counter */
            if (!(FREECL (dev) < 0))
            {
                FREECL (dev)++;
            }
        }

        return r;
    }

    return EERROR;
}

/* END FAT utility functions */
/****************************************************************************/

/****************************************************************************/
/* BEGIN DIR part */

INLINE void
dir2str (register const char *src, register char *nm)
{
    unsigned i;
    for (i = 0; i < 8 && src[i] != ' '; i++)
        *nm++ = (i == 0 && (UBYTE)src[i] == 5) ? (char)0xe5 : src[i];
    if (src[8] != ' ') {
        *nm++ = '.';
        for (i = 8; i < 11 && src[i] != ' '; i++)
            *nm++ = src[i];
    }
    *nm = 0;
}

INLINE void
str2dir (register const char *src, register char *nm)
{
    register long i;

    if (strlen(src) == 1 && *src == '.') {
        *nm++ = *src++;
        i = 10;
        while (i--)
            *nm++ = ' ';
        return;
    }

    if (strlen(src) == 2 && src[0] == '.' && src[1] == '.') {
        *nm++ = *src++;
        *nm++ = *src++;
        i = 9;
        while (i--)
            *nm++ = ' ';
        return;
    }

    i = 8;
    if ((UBYTE)*src == 0xe5) {
        *nm++ = 5;
        src++;
        i--;
    }
    while (i--)
    {
        if (*src && *src != '.')
            *nm++ = *src++;
        else
            *nm++ = ' ';
    }

    if (*src == '.') src++;
    i = 3;
    while (i--)
    {
        if (*src)
            *nm++ = *src++;
        else
            *nm++ = ' ';
    }

}

static int
is_special_name(const char *name)
{
    if (name[0] == '.')
        if (name[1] == '\0' || (name[1] == '.' && name[2] == '\0'))
            return 1;

    return 0;
}

INLINE long
is_exec (register const char *src)
{
    ULONG i = ((ULONG)(UBYTE)src[0] << 24) | ((ULONG)(UBYTE)src[1] << 16) |
              ((ULONG)(UBYTE)src[2] << 8);
    /* force uppercase */
    i &= 0xdfdfdf00;

    /* 0x544f5300L = TOS, 0x54545000L = TTP, 0x50524700L = PRG
     * 0x41505000L = APP, 0x47545000L = GTP, 0x41434300L = ACC
     * 0x534c4200L = SLB
     */

    return (i == 0x544f5300L || i == 0x54545000L || i == 0x50524700L ||
        i == 0x41505000L || i == 0x47545000L || i == 0x41434300L ||
        i == 0x534c4200L);
}

/*
 * MS-DOS: A..Z0..9!#$%&'()-@^_`{}~ und grosse Umlaute
 * What about the French and Skandinavian local characters???
 */

# define MSDOS_TABLE        (msdos_table)
static const char msdos_table[256] =
{
/* 000   */ 0,
/* 001   */ 0,  /* 002   */ 0,  /* 003   */ 0,  /* 004   */ 0,  /* 005   */ 0,
/* 006   */ 0,  /* 007   */ 0,  /* 008   */ 0,  /* 009   */ 0,  /* 010   */ 0,
/* 011   */ 0,  /* 012   */ 0,  /* 013   */ 0,  /* 014   */ 0,  /* 015   */ 0,
/* 016   */ 0,  /* 017   */ 0,  /* 018   */ 0,  /* 019   */ 0,  /* 020   */ 0,
/* 021   */ 0,  /* 022   */ 0,  /* 023   */ 0,  /* 024   */ 0,  /* 025   */ 0,
/* 026   */ 0,  /* 027   */ 0,  /* 028   */ 0,  /* 029   */ 0,  /* 030   */ 0,
/* 031   */ 0,  /* 032   */ 0,  /* 033 ! */ 1,  /* 034 " */ 0,  /* 035 # */ 1,
/* 036 $ */ 1,  /* 037 % */ 1,  /* 038 & */ 1,  /* 039 ' */ 1,  /* 040 ( */ 1,
/* 041 ) */ 1,  /* 042 * */ 0,  /* 043 + */ 0,  /* 044 , */ 0,  /* 045 - */ 1,
/* 046 . */ 0,  /* 047 / */ 0,  /* 048 0 */ 1,  /* 049 1 */ 1,  /* 050 2 */ 1,
/* 051 3 */ 1,  /* 052 4 */ 1,  /* 053 5 */ 1,  /* 054 6 */ 1,  /* 055 7 */ 1,
/* 056 8 */ 1,  /* 057 9 */ 1,  /* 058 : */ 0,  /* 059 ; */ 0,  /* 060 < */ 0,
/* 061 = */ 0,  /* 062 > */ 0,  /* 063 ? */ 0,  /* 064 @ */ 1,  /* 065 A */ 1,
/* 066 B */ 1,  /* 067 C */ 1,  /* 068 D */ 1,  /* 069 E */ 1,  /* 070 F */ 1,
/* 071 G */ 1,  /* 072 H */ 1,  /* 073 I */ 1,  /* 074 J */ 1,  /* 075 K */ 1,
/* 076 L */ 1,  /* 077 M */ 1,  /* 078 N */ 1,  /* 079 O */ 1,  /* 080 P */ 1,
/* 081 Q */ 1,  /* 082 R */ 1,  /* 083 S */ 1,  /* 084 T */ 1,  /* 085 U */ 1,
/* 086 V */ 1,  /* 087 W */ 1,  /* 088 X */ 1,  /* 089 Y */ 1,  /* 090 Z */ 1,
/* 091 [ */ 0,  /* 092 \ */ 0,  /* 093 ] */ 0,  /* 094 ^ */ 1,  /* 095 _ */ 1,
/* 096 ` */ 1,  /* 097 a */ 1,  /* 098 b */ 1,  /* 099 c */ 1,  /* 100 d */ 1,
/* 101 e */ 1,  /* 102 f */ 1,  /* 103 g */ 1,  /* 104 h */ 1,  /* 105 i */ 1,
/* 106 j */ 1,  /* 107 k */ 1,  /* 108 l */ 1,  /* 109 m */ 1,  /* 110 n */ 1,
/* 111 o */ 1,  /* 112 p */ 1,  /* 113 q */ 1,  /* 114 r */ 1,  /* 115 s */ 1,
/* 116 t */ 1,  /* 117 u */ 1,  /* 118 v */ 1,  /* 119 w */ 1,  /* 120 x */ 1,
/* 121 y */ 1,  /* 122 z */ 1,  /* 123 { */ 1,  /* 124 | */ 0,  /* 125 } */ 1,
/* 126 ~ */ 1,  /* 127   */ 0,  /* 128   */ 0,  /* 129  */ 0,   /* 130   */ 0,
/* 131   */ 0,  /* 132  */ 0,   /* 133   */ 0,  /* 134   */ 0,  /* 135   */ 0,
/* 136   */ 0,  /* 137   */ 0,  /* 138   */ 0,  /* 139   */ 0,  /* 140   */ 0,
/* 141   */ 0,  /* 142  */ 1,   /* 143   */ 0,  /* 144   */ 0,  /* 145   */ 0,
/* 146   */ 0,  /* 147   */ 0,  /* 148  */ 0,   /* 149   */ 0,  /* 150   */ 0,
/* 151   */ 0,  /* 152   */ 0,  /* 153  */ 1,   /* 154  */ 1,   /* 155   */ 0,
/* 156   */ 0,  /* 157   */ 0,  /* 158   */ 0,  /* 159   */ 0,  /* 160   */ 0,
/* 161   */ 0,  /* 162   */ 0,  /* 163   */ 0,  /* 164   */ 0,  /* 165   */ 0,
/* 166   */ 0,  /* 167   */ 0,  /* 168   */ 0,  /* 169   */ 0,  /* 170   */ 0,
/* 171   */ 0,  /* 172   */ 0,  /* 173   */ 0,  /* 174   */ 0,  /* 175   */ 0,
/* 176   */ 0,  /* 177   */ 0,  /* 178   */ 0,  /* 179   */ 0,  /* 180   */ 0,
/* 181   */ 0,  /* 182   */ 0,  /* 183   */ 0,  /* 184   */ 0,  /* 185   */ 0,
/* 186   */ 0,  /* 187   */ 0,  /* 188   */ 0,  /* 189   */ 0,  /* 190   */ 0,
/* 191   */ 0,  /* 192   */ 0,  /* 193   */ 0,  /* 194   */ 0,  /* 195   */ 0,
/* 196   */ 0,  /* 197   */ 0,  /* 198   */ 0,  /* 199   */ 0,  /* 200   */ 0
/* 201 - 255 automatically set to 0 */
};

/*
 * GEMDOS: A..Z0..9!#$%&'()-@^_`{}~"+,;<=>[]| und grosse Umlaute
 * What about the French and Skandinavian local characters???
 */

# define GEMDOS_TABLE       (gemdos_table)
static const char gemdos_table[256] =
{
/* 000   */ 0,
/* 001   */ 0,  /* 002   */ 0,  /* 003   */ 0,  /* 004   */ 0,  /* 005   */ 0,
/* 006   */ 0,  /* 007   */ 0,  /* 008   */ 0,  /* 009   */ 0,  /* 010   */ 0,
/* 011   */ 0,  /* 012   */ 0,  /* 013   */ 0,  /* 014   */ 0,  /* 015   */ 0,
/* 016   */ 0,  /* 017   */ 0,  /* 018   */ 0,  /* 019   */ 0,  /* 020   */ 0,
/* 021   */ 0,  /* 022   */ 0,  /* 023   */ 0,  /* 024   */ 0,  /* 025   */ 0,
/* 026   */ 0,  /* 027   */ 0,  /* 028   */ 0,  /* 029   */ 0,  /* 030   */ 0,
/* 031   */ 0,  /* 032   */ 0,  /* 033 ! */ 1,  /* 034 " */ 0,  /* 035 # */ 1,
/* 036 $ */ 1,  /* 037 % */ 1,  /* 038 & */ 1,  /* 039 ' */ 1,  /* 040 ( */ 1,
/* 041 ) */ 1,  /* 042 * */ 0,  /* 043 + */ 1,  /* 044 , */ 1,  /* 045 - */ 1,
/* 046 . */ 0,  /* 047 / */ 0,  /* 048 0 */ 1,  /* 049 1 */ 1,  /* 050 2 */ 1,
/* 051 3 */ 1,  /* 052 4 */ 1,  /* 053 5 */ 1,  /* 054 6 */ 1,  /* 055 7 */ 1,
/* 056 8 */ 1,  /* 057 9 */ 1,  /* 058 : */ 0,  /* 059 ; */ 1,  /* 060 < */ 1,
/* 061 = */ 1,  /* 062 > */ 1,  /* 063 ? */ 0,  /* 064 @ */ 1,  /* 065 A */ 1,
/* 066 B */ 1,  /* 067 C */ 1,  /* 068 D */ 1,  /* 069 E */ 1,  /* 070 F */ 1,
/* 071 G */ 1,  /* 072 H */ 1,  /* 073 I */ 1,  /* 074 J */ 1,  /* 075 K */ 1,
/* 076 L */ 1,  /* 077 M */ 1,  /* 078 N */ 1,  /* 079 O */ 1,  /* 080 P */ 1,
/* 081 Q */ 1,  /* 082 R */ 1,  /* 083 S */ 1,  /* 084 T */ 1,  /* 085 U */ 1,
/* 086 V */ 1,  /* 087 W */ 1,  /* 088 X */ 1,  /* 089 Y */ 1,  /* 090 Z */ 1,
/* 091 [ */ 1,  /* 092 \ */ 0,  /* 093 ] */ 1,  /* 094 ^ */ 1,  /* 095 _ */ 1,
/* 096 ` */ 1,  /* 097 a */ 1,  /* 098 b */ 1,  /* 099 c */ 1,  /* 100 d */ 1,
/* 101 e */ 1,  /* 102 f */ 1,  /* 103 g */ 1,  /* 104 h */ 1,  /* 105 i */ 1,
/* 106 j */ 1,  /* 107 k */ 1,  /* 108 l */ 1,  /* 109 m */ 1,  /* 110 n */ 1,
/* 111 o */ 1,  /* 112 p */ 1,  /* 113 q */ 1,  /* 114 r */ 1,  /* 115 s */ 1,
/* 116 t */ 1,  /* 117 u */ 1,  /* 118 v */ 1,  /* 119 w */ 1,  /* 120 x */ 1,
/* 121 y */ 1,  /* 122 z */ 1,  /* 123 { */ 1,  /* 124 | */ 1,  /* 125 } */ 1,
/* 126 ~ */ 1,  /* 127   */ 0,  /* 128   */ 0,  /* 129  */ 0,   /* 130   */ 0,
/* 131   */ 0,  /* 132  */ 0,   /* 133   */ 0,  /* 134   */ 0,  /* 135   */ 0,
/* 136   */ 0,  /* 137   */ 0,  /* 138   */ 0,  /* 139   */ 0,  /* 140   */ 0,
/* 141   */ 0,  /* 142  */ 1,   /* 143   */ 0,  /* 144   */ 0,  /* 145   */ 0,
/* 146   */ 0,  /* 147   */ 0,  /* 148  */ 0,   /* 149   */ 0,  /* 150   */ 0,
/* 151   */ 0,  /* 152   */ 0,  /* 153  */ 1,   /* 154  */ 1,   /* 155   */ 0,
/* 156   */ 0,  /* 157   */ 0,  /* 158   */ 0,  /* 159   */ 0,  /* 160   */ 0,
/* 161   */ 0,  /* 162   */ 0,  /* 163   */ 0,  /* 164   */ 0,  /* 165   */ 0,
/* 166   */ 0,  /* 167   */ 0,  /* 168   */ 0,  /* 169   */ 0,  /* 170   */ 0,
/* 171   */ 0,  /* 172   */ 0,  /* 173   */ 0,  /* 174   */ 0,  /* 175   */ 0,
/* 176   */ 0,  /* 177   */ 0,  /* 178   */ 0,  /* 179   */ 0,  /* 180   */ 0,
/* 181   */ 0,  /* 182   */ 0,  /* 183   */ 0,  /* 184   */ 0,  /* 185   */ 0,
/* 186   */ 0,  /* 187   */ 0,  /* 188   */ 0,  /* 189   */ 0,  /* 190   */ 0,
/* 191   */ 0,  /* 192   */ 0,  /* 193   */ 0,  /* 194   */ 0,  /* 195   */ 0,
/* 196   */ 0,  /* 197   */ 0,  /* 198   */ 0,  /* 199   */ 0,  /* 200   */ 0
/* 201 - 255 automatically set to 0 */
};

/*
 * ISO: A..Z0..9_
 */


static int
is_short (register const char *src, register const char *table)
{
    register long i = strlen (src);

    /* . == current directory */
    if (i == 1 && src[0] == '.') {
        return TOS_SEARCH;
    }

    /* .. == previous directory */
    if (i == 2 && src[0] == '.' && src[1] == '.') {
        return TOS_SEARCH;
    }

    /* verify length */
    if (i > 12)
    {
        return 0;
    }

    /* verify base name */
    i = 8;
    while (i-- && *src && *src != '.')
    {
        register uchar index = *src;

        if (!table[index])
        {
            return 0;
        }

        src++;
    }

    /* verify extension */
    if (*src == '.')
    {
        src++;

        if (!*src)
        {
            return 0;
        }

        i = 3;
        while (i-- && *src && *src != '.')
        {
            register uchar index = *src;

            if (!table[index])
            {
                return 0;
            }
            src++;
        }
    }

    /* anything left? */
    if (*src)
    {
        return 0;
    }

    return TOS_SEARCH; /* shortname */
}

INLINE void
ftrunc(register char *dst, const char *src, register long len, COOKIE *dir)
{
    /* truncate name to 8+3 and verify that the name
     * doesn't exist in this dir
     *
     * 1: select the first eight characters
     *
     * 2: if there is an extension, select its first three
     *    characters
     *
     * 3: convert letters to uppercase.
     *
     * 4: convert to underscore any character
     *    that are illegal
     *
     */

    register const char *table = DEFAULT_T (dir->dev);
    register const char *s;
    register char *d;
    register long i;

    /* step 1 - 4 */

    s = src;
    d = dst;

    /* remove leading '.' and ' ' */
    while (*s == '.' || *s == ' ')
        s++;

    i = 8;
    while (i-- && *s && *s != '.')
    {
        register int c = (int)*s & 0xff;
        register int upper = TOUPPER(c);

        *d++ = table[upper] ? upper : '_';
        s++;
    }

    /* search first occurrence of '.' from the end of the
     * remaining filename
     */
    {
        register const char *s1;

        s1 = src + len; s1--;
        while (s1 > s && *s1 != '.')
            s1--;

        s = s1;
    }

    /* copy over extension
     * but only if there is really something after the '.'
     * if not we skip this as this is otherwise not a valid
     * 8+3 name
     */
    if (*s == '.' && *(s+1))
    {
        *d++ = *s++;

        i = 3;
        while (i-- && *s)
        {
            register int c = (int)*s & 0xff;
            register int upper = TOUPPER(c);

            *d++ = table[upper] ? upper : '_';
            s++;
        }
    }

    /* terminate string */
    *d = '\0';
}

INLINE long
fat_trunc (register char *dst, const char *src, register long len, COOKIE *dir)
{
    /* truncate name to 8+3 and verify that the name
     * doesn't exist in this dir
     *
     * Steps 1 - 4 in ftrunc()
     *
     * 1: select the first eight characters
     *
     * 2: if there is an extension, select its first three
     *    characters
     *
     * 3: convert letters to uppercase.
     *
     * 4: convert to underscore any character
     *    that are illegal
     *
     * 5: check for existing filename
     */
    register long i;

    ftrunc(dst, src, len, dir);

    /* step 5 */
    i = search_cookie (dir, NULL, dst, TOS_SEARCH);

    if (i == E_OK)
    {
        /* file exist */
        return EACCES;
    }

    /* file doesn't exist */
    return E_OK;
}

/* Keep the OEM alias independent of the UTF-8 spelling. A scalar which
 * cannot be represented in the short-name code page occupies one '_'. */
static void alias_part(const char *src, const char *end, char *out, unsigned max)
{
    while (src < end && max) {
        char scalar[5], oem[2];
        unsigned n = 1;
        UBYTE first = (UBYTE)*src;
        if (first >= 0x80)
            n = first < 0xe0 ? 2 : first < 0xf0 ? 3 : 4;
        if ((size_t)(end - src) < n)
            break;
        memcpy(scalar, src, n);
        scalar[n] = 0;
        src += n;
        if (first == ' ' || first == '.')
            continue;
        if (vfs_utf8_to_atari(scalar, oem, sizeof(oem)) > 0) {
            unsigned byte = TOUPPER((UBYTE)oem[0]);
            *out++ = MSDOS_TABLE[byte] ? byte : '_';
        } else
            *out++ = '_';
        max--;
    }
    *out = 0;
}

INLINE long
vfat_trunc(char *dst, const char *src, long len, COOKIE *dir)
{
    char stem[9], ext[4];
    const char *end = src + len, *dot;
    unsigned long serial;

    while (src < end && (*src == '.' || *src == ' '))
        src++;
    if (src == end)
        return EACCES;
    dot = strrchr(src, '.');
    alias_part(src, dot ? dot : end, stem, 8);
    if (!stem[0])
        strcpy(stem, "_");
    alias_part(dot ? dot + 1 : end, end, ext, 3);
    for (serial = 1; serial <= 9999999; serial++) {
        char digits[8], *p = digits + sizeof(digits);
        unsigned long value = serial;
        size_t used, suffix;
        long rc;

        do {
            *--p = '0' + value % 10;
            value /= 10;
        } while (value);
        suffix = digits + sizeof(digits) - p;
        used = MIN(strlen(stem), 7 - suffix);
        memcpy(dst, stem, used);
        dst[used++] = '~';
        memcpy(dst + used, p, suffix);
        used += suffix;
        if (ext[0]) {
            dst[used++] = '.';
            strcpy(dst + used, ext);
        } else
            dst[used] = 0;
        rc = search_cookie(dir, NULL, dst, TOS_SEARCH);
        if (rc == ENOENT) return E_OK;
        if (rc < 0) return rc;
    }
    return EACCES;
}

static long
make_shortname (COOKIE *dir, const char *src, char *dst, const COOKIE *original)
{
    register const long len = strlen (src);
    int sflag;
    const char *scan;
    if (!len || src[len-1] == '.' || src[len-1] == ' ' ||
        !vfs_valid_utf8((const UBYTE *)src, len))
        return EACCES;
    if (original && original->slots) {
        char utf8[3 * FAT_NAMEMAX];
        const char *leaf = strrchr(original->name, '\\');

        dir2str(original->info.name, dst);
        /* A case-only LFN may name exactly the SFN. Renaming that file
         * must still remove its old pathname. A distinct alias can travel. */
        if (leaf && is_short(dst, DEFAULT_T(dir->dev)) &&
            vfs_atari_to_utf8(dst, utf8, sizeof(utf8)) >= 0 && !vfat_equal(leaf + 1, utf8)) {
            long rc = original->dir == dir->stcl ? ENOENT : search_cookie(dir, NULL, dst, TOS_SEARCH);
            if (rc == ENOENT)
                return strcmp(src, dst) ? len : 0;
            if (rc != E_OK)
                return rc;
        }
    }
    sflag = is_short(src, DEFAULT_T(dir->dev));
    for (scan = src; *scan; scan++)
        if ((UBYTE)*scan >= 128)
            sflag = 0;

    if (!sflag)
    {
        long r;

        if (VFAT (dir->dev))
            r = vfat_trunc (dst, src, len, dir);
        else
            r = fat_trunc (dst, src, len, dir);

        if (r) return r;
    }
    else
    {
        /* copy the name (it's in correct 8+3 format) */

        register const uchar *s = (const unsigned char *)src;
        while (*s)
        {
            *dst++ = TOUPPER ((int)*s & 0xff);
            s++;
        }
        *dst ='\0';
    }

    if (VFAT (dir->dev))
    {
        if (!sflag)
        {
            /* a really longname */

            return len;
        }

        /* casesensitive check */
        if (LCASE (dir->dev))
        {
            /* create always VFAT names
             * to avoid problems with wrong upper/lowercase
             * under MagiC/Windows
             */
            return len;
        }
        else
        {
            register const char *s = src;
            while (*s)
            {
                if (*s >= 'a' && *s <= 'z')
                {
                    return len;
                }
                else
                    s++;
            }
        }

        /* name is in 8+3 and correct upper/lower case */
    }

    /* else { truncated, copied and verifed before } */

    return 0;
}

INLINE long
__opendir (register oDIR *dir, register const long cluster, register const ushort dev)
{
    dir->dev = dev;
    dir->rdev = dev;
    dir->stcl = cluster;
    dir->current = 0;
    dir->cl = -1;
    dir->index = -1;
    dir->real_index = -1;
    dir->u = NULL;

    return E_OK;
}

INLINE void
__closedir (register oDIR *dir)
{
    if (dir->u)
        bio.unlock(dir->u);
    dir->u = NULL;
    dir->info = NULL;
    dir->cl = -1;
}

INLINE void
__updatedir (register oDIR *dir)
{
    bio_MARK_MODIFIED (&(bio), dir->u);

}

static long
__seekdir (register oDIR *dir, register long index)
{
    register const ushort dev = dir->dev;
    register long offset;

    if (dir->stcl == 1)
    {
        /* ROOT DIR */

        if (index >= ROOTENTRYS (dev))
        {
            /* no more in root dir */

            return ENMFILES;
        }
        else
        {
            /* calculate the offset */

            register const long entrys = ENTRYS (dev) / CLSIZE (dev);
            register const long sector = index / entrys;

            offset = index % entrys;

            if (sector != dir->cl)
            {
                /* read the right unit */

                if (dir->u)
                    bio.unlock (dir->u);

                dir->current = sector;
                dir->cl = sector;
                dir->u = bio_root_read (dev, ROOT (dev) + sector);

                if (!dir->u)
                {
                    dir->cl = -1;
                    dir->info = NULL;

                    return EREAD;
                }

                bio.lock (dir->u);
            }
        }
    }
    else
    {
        /* SUB DIR */

        register const long entrys = ENTRYS (dev);
        register const long cluster = index / entrys;

        offset = index % entrys;

        if (cluster != dir->cl)
        {
            /* read the right cluster */

            register long current = GETCL (dir->stcl, dev, cluster);
            if (current == CLLAST)
                return ENMFILES;
            if (current <= 0)
                return EREAD;

            if (dir->u)
                bio.unlock (dir->u);

            dir->current = current;
            dir->cl = cluster;
            dir->u = bio_data_read (dev, current);

            if (!dir->u)
            {
                dir->cl = -1;
                dir->info = NULL;

                return EREAD;
            }

            bio.lock (dir->u);
        }
    }

    dir->index = dir->real_index = index;
    dir->info = ((_DIR *) dir->u->data) + offset;

    return E_OK;
}

INLINE long
__SEEKDIR (register oDIR *dir, register long index)
{
    register const long entrys = (dir->stcl > 1) ?
        ENTRYS (dir->dev) :
        ENTRYS (dir->dev) / CLSIZE (dir->dev);

    if ((index / entrys) == dir->cl)
    {
        dir->index = dir->real_index = index;
        dir->info = ((_DIR *) dir->u->data) + (index % entrys);

        return E_OK;
    }

    return __seekdir (dir, index);
}

INLINE long
__readvfat(oDIR *dir, char *lname, long size)
{
    VFAT_NAME *entry;
    long r, start = dir->real_index;
    char *scratch = NULL;
    if (!(((UBYTE *)dir->info)[0] & 0x40))
        return E_OK;
    entry = kmalloc(sizeof(*entry));
    if (!entry)
        return ENOMEM;
    entry->slots = entry->next = 0;
    while (dir->info->attr == FA_VFAT) {
        if ((dir->real_index != start && ((UBYTE *)dir->info)[0] & 0x40) ||
            !vfat_read_slot(entry, (const UBYTE *)dir->info))
            goto orphan;
        r = __SEEKDIR(dir, dir->real_index + 1);
        if (r < 0)
            goto done;
    }
    if (!dir->info->name[0] || dir->info->name[0] == (char)0xe5 ||
        (dir->info->attr & FA_LABEL))
        goto orphan;
    if (!lname) {
        scratch = kmalloc(VFAT_NAMEMAX);
        if (!scratch) {
            r = ENOMEM;
            goto done;
        }
        lname = scratch;
        size = VFAT_NAMEMAX;
    }
    r = vfat_read_name(entry, (UBYTE *)dir->info->name, lname, size);
    if (r == EFILNF)
        goto orphan;
    if (!r)
        r = entry->slots;
    goto done;
orphan:
    /* Resume after the first slot. A following valid chain or SFN is
     * processed by the ordinary directory scan. */
    r = __SEEKDIR(dir, start);
done:
    kfree(scratch);
    kfree(entry);
    return r;
}

static long
__nextdir (register oDIR *dir, char *name, long size)
{
    for (;;)
    {
        register long index = dir->real_index + 1;
        register long r;

        r = __SEEKDIR (dir, index);
        if (r) return r;

        if (dir->info->name[0] == '\0')
        {
            /* never used */

            return ENMFILES;
        }
        else if (dir->info->name[0] == (char)0xe5)
        {
            /* a deleted entry */

            /* skip */
        }
        else if (dir->info->attr == FA_VFAT)
        {
            /* a vfat entry */

            r = __readvfat (dir, name, size);
            if (r > 0)
            {
                dir->index = index;
                return r;
            }

            if (r < 0)
            {
                return r;
            }

            /* failure, skip */
        }
        else if ((dir->info->attr & ~FA_VALID) == 0)
        {
            /* a valid entry */

            if (name) {
                char alias[FAT_NAMEMAX], *part;
                UBYTE flags = dir->info->lcase;
                BOOL lower = flags & 8;
                dir2str(dir->info->name, alias);
                for (part = alias; *part; part++) {
                    if (*part == '.') lower = flags & 16;
                    if (lower && *part >= 'A' && *part <= 'Z')
                        *part += 'a' - 'A';
                }
                if (size <= 0 || vfs_atari_to_utf8(alias, name, size) < 0)
                    return ERANGE;
            }
            return E_OK;
        }
        else
        {
            /* an invalid entry */

            /* skip */
        }
    }

    return ENMFILES;
}

static long hold_dir_entry(COOKIE *parent, const oDIR *dir, const char *longname, int slots, COOKIE **out)
{
    char *path = fullname(parent, longname);
    COOKIE *entry;
    ULONG index;
    long rc;
    if (!path)
        return ENOMEM;
    entry = c_hash_lookup(path, dir->dev);
    if (entry) {
        kfree(path);
        entry->links++;
        *out = entry;
        return E_OK;
    }
    rc = assign_index(BPB(dir->dev), physical_slot(dir->dev, dir->u, dir->info), 0, FALSE, &index);
    if (rc < 0) {
        kfree(path);
        return rc;
    }
    entry = c_get_cookie(path);
    if (!entry) {
        kfree(path);
        return ENOMEM;
    }
    entry->dev = entry->rdev = dir->dev;
    entry->dir = parent->stcl;
    entry->offset = dir->index;
    entry->stcl = GET_STCL(dir->info, dir->dev);
    entry->flen = le2cpu32(dir->info->flen);
    entry->info = *dir->info;
    entry->slots = slots;
    entry->inode = index;
    *out = entry;
    return E_OK;
}

/* Both spellings refer to the same entry in the cookie cache. A disk
 * error during an alias collision check must abort the mutation. */
static long search_cookie(COOKIE *parent, COOKIE **found, const char *name, int mode)
{
    oDIR dir;
    long slots, rc;
    char alias[FAT_NAMEMAX], alias_utf8[3 * FAT_NAMEMAX], input_utf8[3 * FAT_NAMEMAX];
    char *longname = kmalloc(VFAT_NAMEMAX);
    if (!longname)
        return ENOMEM;
    if (mode == TOS_SEARCH) {
        rc = vfs_atari_to_utf8(name, input_utf8, sizeof(input_utf8));
        if (rc < 0) {
            kfree(longname);
            return rc;
        }
        name = input_utf8;
    }
    __opendir(&dir, parent->stcl, parent->dev);
    while ((slots = __nextdir(&dir, longname, VFAT_NAMEMAX)) >= 0) {
        dir2str(dir.info->name, alias);
        vfs_atari_to_utf8(alias, alias_utf8, sizeof(alias_utf8));
        if (!vfat_equal(name, longname) && !vfat_equal(name, alias_utf8))
            continue;
        rc = E_OK;
        if (found)
            rc = hold_dir_entry(parent, &dir, longname, slots, found);
        goto out;
    }
    rc = slots == ENMFIL ? ENOENT : slots;
out:
    __closedir(&dir);
    kfree(longname);
    return rc;
}

static long
write_cookie (COOKIE *c)
{
    oDIR dir;
    register long r;

    if (c->dir == 0)
    {
        /* ROOT */

        return EACCES;
    }

    if (c->unlinked)
    {
        /* entry unlinked but until now it's in use */

        return E_OK;
    }

    /* open the dir */
    r = __opendir (&dir, c->dir, c->dev);

    r = __seekdir (&dir, c->offset + c->slots);
    if (r < E_OK)
    {
        __closedir (&dir);

        return r;
    }

    /* copy the dirstruct */
    *dir.info = c->info;

    __updatedir (&dir);
    __closedir (&dir);

    return E_OK;
}

static void
delete_cookie (COOKIE *c)
{
    if (c->dir == 0)
        FAT_ALERT (("delete_cookie: leave failure (root)"));

    if (c->links > 1)
        FAT_ALERT (("delete_cookie: leave failure (cookie in use)"));

    /* delete the cluster-chain */
    if (c->stcl)
        del_chain (c->stcl, c->dev);

    c_del_cookie (c);

}

void
rel_cookie(COOKIE *c)
{
    if (--c->links)
        return;
    if (c->retired) {
        if (c->dir)
            c_del_cookie(c);
        else {
            kfree(c->lastlookup);
            kfree((char *)c - offsetof(DEVINFO, root));
        }
    } else if (c->unlinked)
        delete_cookie(c);
}

/* Retired cookies can still have open file and directory owners. Only
 * release is valid for those objects, even after the drive is remounted. */
LONG mint_fat_check(const fcookie *fc)
{
    COOKIE *c = (COOKIE *)fc->index;
    if (c->retired || !BPBVALID(fc->dev))
        return E_CHNG;
    return xfs_bio_check_media(fc->dev);
}

#define REQUIRE_MEDIA(fc) do {              \
    long media = mint_fat_check(fc);         \
    if (media < 0) return media;             \
} while (0)

/* Keep the exact directory units held until publication finishes. No I/O
 * or allocation occurs between publishing a destination and deleting its source. */
typedef struct {
    UNIT *unit[VFAT_SLOT_LIMIT + 1];
    _DIR *entry[VFAT_SLOT_LIMIT + 1];
    unsigned count;
} FAT_SLOTS;

static void release_slots(FAT_SLOTS *slots)
{
    while (slots->count)
        bio.unlock(slots->unit[--slots->count]);
}

static long pin_slots(oDIR *dir, long pos, unsigned count, FAT_SLOTS *slots)
{
    long rc;
    unsigned i;
    for (i = 0; i < count; i++) {
        rc = __SEEKDIR(dir, pos + i);
        if (rc < 0)
            return rc;
        slots->unit[i] = dir->u;
        slots->entry[i] = dir->info;
        bio.lock(dir->u);
        slots->count++;
    }
    return E_OK;
}

static long pin_source(COOKIE *c, FAT_SLOTS *slots)
{
    unsigned i;
    oDIR dir;
    long rc;
    UBYTE checksum = vfat_checksum((const UBYTE *)c->info.name);
    if (!c->dir || c->unlinked || c->slots > VFAT_SLOT_LIMIT)
        return EACCES;
    __opendir(&dir, c->dir, c->dev);
    rc = pin_slots(&dir, c->offset, c->slots + 1, slots);
    __closedir(&dir);
    if (rc < 0)
        return rc;
    if (memcmp(slots->entry[c->slots]->name, c->info.name, 11) ||
        GET_STCL(slots->entry[c->slots], c->dev) != c->stcl)
        return E_CHNG;
    for (i = 0; i < c->slots; i++) {
        const UBYTE *p = (const UBYTE *)slots->entry[i];
        if (p[0] != ((c->slots - i) | (i ? 0 : 0x40)) || p[11] != FA_VFAT ||
            p[12] || p[13] != checksum || p[26] || p[27])
            return E_CHNG;
    }
    return E_OK;
}

static void delete_slots(FAT_SLOTS *slots)
{
    unsigned i = slots->count;
    /* Remove the visible short entry first. */
    while (i--) {
        slots->entry[i]->name[0] = (char)0xe5;
        bio_MARK_MODIFIED((&bio), slots->unit[i]);
    }
}

static long unlink_cookie(COOKIE *c)
{
    FAT_SLOTS slots = {0};
    long rc = pin_source(c, &slots);
    if (rc == E_OK) {
        forget_slot(BPB(c->dev), physical_slot(c->dev, slots.unit[c->slots], slots.entry[c->slots]));
        delete_slots(&slots);
        c_hash_remove(c);
        c->unlinked = 1;
    }
    release_slots(&slots);
    return rc;
}

/* Keep the first appended cluster until the new short entry is published.
 * Unlink the extension before returning its clusters to the free pool. */
typedef struct {
    long tail, first;
} FAT_DIR_GROWTH;

static long extend_directory(oDIR *dir, FAT_DIR_GROWTH *growth)
{
    long cluster, rc, tail = dir->current;
    UNIT *u;

    if (GETCL(tail, dir->dev, 1) != CLLAST)
        return EREAD;
    cluster = nextcl(0, dir->dev);
    if (cluster <= 0)
        return cluster ? cluster : EREAD;
    u = bio_data_getunit(dir->dev, cluster);
    if (u) {
        quickzero(u->data, CLUSTSIZE(dir->dev) >> 8);
        bio_MARK_MODIFIED((&bio), u);
        rc = FIXCL(tail, dir->dev, cluster);
    } else
        rc = ENOMEM;
    if (rc < 0) {
        del_chain(cluster, dir->dev);
        return rc;
    }
    if (!growth->first) {
        growth->first = cluster;
        growth->tail = tail;
    }
    return E_OK;
}

INLINE long
search_free (oDIR *dir, long *pos, long slots, FAT_DIR_GROWTH *growth)
{
    long run = 0, index = *pos, rc;
    for (;;) {
        rc = __SEEKDIR(dir, index);
        if (rc == ENMFILES && dir->stcl != 1) {
            rc = extend_directory(dir, growth);
            if (rc == E_OK)
                rc = __SEEKDIR(dir, index);
        }
        if (rc < 0)
            return rc;
        if (!dir->info->name[0] || dir->info->name[0] == (char)0xe5) {
            if (!run)
                *pos = index;
            if (++run == slots)
                return __SEEKDIR(dir, *pos);
        } else
            run = 0;
        index++;
    }
}

static long make_cookie(COOKIE *parent, COOKIE **out, const char *name, int attr)
{
    COOKIE *entry = *out;
    char alias[FAT_NAMEMAX], disk_alias[11];
    char *full = NULL;
    VFAT_NAME *encoded = NULL;
    FAT_SLOTS dest = {0}, source = {0};
    FAT_DIR_GROWTH growth = {0};
    oDIR dir;
    _DIR info = {0};
    ULONG index;
    unsigned i, nlong = 0;
    long pos = 0, rc;

    rc = make_shortname(parent, name, alias, entry);
    if (rc < 0)
        return rc;
    str2dir(alias, disk_alias);
    if (rc) {
        encoded = kmalloc(sizeof(*encoded));
        if (!encoded)
            return ENOMEM;
        rc = vfat_prepare_name(encoded, name, (const UBYTE *)disk_alias);
        if (rc < 0)
            goto done;
        nlong = encoded->slots;
    }
    full = fullname(parent, nlong ? name : alias);
    if (!full) {
        rc = ENOMEM;
        goto done;
    }
    if (entry) {
        rc = pin_source(entry, &source);
        if (rc < 0)
            goto done;
        info = entry->info;
    } else {
        rc = search_cookie(parent, NULL, name, 0);
        if (rc != ENOENT) {
            if (rc == E_OK)
                rc = EACCES;
            goto done;
        }
        info.attr = attr;
        info.ctime = info.time = cpu2le16(timestamp);
        info.cdate = info.date = info.adate = cpu2le16(datestamp);
    }
    memcpy(info.name, disk_alias, 11);
    info.lcase = 0;
    __opendir(&dir, parent->stcl, parent->dev);
    rc = search_free(&dir, &pos, nlong + 1, &growth);
    if (rc == E_OK)
        rc = pin_slots(&dir, pos, nlong + 1, &dest);
    __closedir(&dir);
    if (rc < 0)
        goto done;

    if (!entry) {
        entry = c_get_cookie(full);
        if (!entry) {
            rc = ENOMEM;
            goto done;
        }
        full = NULL;
    }
    rc = assign_index(BPB(parent->dev), physical_slot(parent->dev, dest.unit[nlong], dest.entry[nlong]),
                      entry->inode, !*out, &index);
    if (rc < 0) {
        if (!*out)
            c_del_cookie(entry);
        goto done;
    }
    for (i = 0; i < nlong; i++) {
        vfat_write_slot(encoded, nlong - i, (UBYTE *)dest.entry[i]);
        bio_MARK_MODIFIED((&bio), dest.unit[i]);
    }
    *dest.entry[nlong] = info;
    bio_MARK_MODIFIED((&bio), dest.unit[nlong]);
    if (*out) {
        forget_slot(BPB(parent->dev), physical_slot(entry->dev, source.unit[entry->slots],
                                                    source.entry[entry->slots]));
        delete_slots(&source);
        c_hash_remove(entry);
        kfree(entry->name);
        entry->name = full;
        full = NULL;
        entry->links++;
        c_hash_install(entry);
    }
    entry->dev = entry->rdev = parent->dev;
    entry->dir = parent->stcl;
    entry->inode = index;
    entry->offset = pos;
    entry->slots = nlong;
    entry->info = info;
    *out = entry;
done:
    release_slots(&dest);
    release_slots(&source);
    if (rc < 0 && growth.first && FIXCL(growth.tail, parent->dev, CLLAST) == E_OK)
        del_chain(growth.first, parent->dev);
    kfree(full);
    kfree(encoded);
    return rc;
}

/* END DIR part */
/****************************************************************************/

/****************************************************************************/
/* BEGIN init & configuration part */

void
fatfs_init (void)
{
    long i;

    static BOOL initialized;

    if (initialized) return;
    initialized = TRUE;

    /* binary check */
    if (sizeof (_DIR) != 32 || sizeof (LDIR) != 32)
    {
        FATAL (__FILE__ ": "
            "Internal error! "
            "Compiler problem (sizeof (_DIR) != 32).");
    }

    /* internal init */
    for (i = 0; i < NUM_DRIVES; i++)
    {
        /* zero devinfo */
        BPB (i) = NULL;
        BPBVALID (i) = INVALID;

        /* Expose VFAT names on the XFS mount. */
        VFAT (i) = ENABLE;

        /* symbolic link configuration default on */
        SLNK (i) = ENABLE;

        /* new name mode configuration default to GEMDOS */
        NAME_MODE (i) = GEMDOS;
        DEFAULT_T (i) = GEMDOS_TABLE;

        /* default root permissions */
        ROOT_UID (i) = 0;           /* user  0 */
        ROOT_GID (i) = 0;           /* group 0 */
        ROOT_MODE (i) = FATFS_DEFAULT_MODE;

    }
}

/* END init & configuration part */
/****************************************************************************/

/****************************************************************************/
/* BEGIN special FAT32 extension */

INLINE void
val_fat32info (register const ushort dev)
{
    if (FAT32info (dev))
    {
        FREECL (dev) = le2cpu32 (FAT32info (dev)->free_clusters);
        LASTALLOC (dev) = le2cpu32 (FAT32info (dev)->next_cluster);

        /* validation of FREECL */
        if (FREECL (dev) > CLUSTER (dev))
        {
            /* set it to -1;
             * that means FREECL isn't known
             */
            FREECL (dev) = -1;
        }

        /* validation of LASTALLOC */
        if (LASTALLOC (dev) < FAT32_ROFF || LASTALLOC (dev) >= MAXCL (dev))
        {
            /* set to first cluster after reserved
             * root dir cluster
             */
            LASTALLOC (dev) = FAT32_ROFF;
        }
    }
}

INLINE void
upd_fat32info (register const ushort dev)
{
    if (RDONLY (dev))
        return;

    if (FAT32info (dev))
    {
        register long i = cpu2le32 (FREECL (dev));
        register long j = cpu2le32 (LASTALLOC (dev));

        if (i != FAT32info (dev)->free_clusters
            || j != FAT32info (dev)->next_cluster)
        {
            FAT32info (dev)->free_clusters = i;
            FAT32info (dev)->next_cluster = j;

            bio_MARK_MODIFIED ((&bio), FAT32infu (dev));
        }
    }
}

# define CLEANFLAG_READ     0
# define CLEANFLAG_CLEAR    1
# define CLEANFLAG_SET      2

static long clean_flag(ushort dev, unsigned action)
{
    BOOL fat32 = FAT32(dev);
    unsigned width = fat32 ? 4 : 2;
    ULONG mask = fat32 ? CLEANFLAG32 : CLEANFLAG16;
    ulong sector = fat32 ? FAT32prim(dev) : FATSTART(dev);

    if (FAT_TYPE(dev) == FAT_TYPE_12)
        return E_OK;
    if (action == CLEANFLAG_READ) {
        UNIT *u = bio_fat_read(dev, sector, SECSIZE(dev));
        if (!u)
            return EREAD;
        return fat32 ? (WPEEK_INTEL(u->data + 6) & (mask >> 16)) != 0 :
                       (WPEEK_INTEL(u->data + 2) & mask) != 0;
    }
    return change_fat_entry(dev, sector, SECSIZE(dev), width, width, mask,
                            action == CLEANFLAG_SET ? mask : 0, !fat32 || FAT32mirr(dev));
}

/* A read-only session must leave even a writable volume byte-identical.
 * Persist the dirty bit before admitting the first mutation. */
static long begin_write(ushort drive)
{
    DEVINFO *volume = BPB(drive);
    long rc;

    if (volume->rdonly || BIO_WP_CHECK(volume->di))
        return EROFS;
    if (!volume->modified || volume->clean_pending) {
        if (volume->clean) {
            rc = clean_flag(drive, CLEANFLAG_CLEAR);
            if (rc < 0)
                return rc;
            rc = xfs_bio_flush(drive);
            if (rc < 0)
                return rc;
        }
        volume->clean_pending = FALSE;
        volume->modified = TRUE;
    }
    return E_OK;
}

#define REQUIRE_WRITABLE(dev) do {          \
    long rc_ = begin_write(dev);            \
    if (rc_ < 0) return rc_;                \
} while (0)

static long finish_writes(ushort drive)
{
    DEVINFO *volume = BPB(drive);
    long rc;
    if (!volume->modified)
        return E_OK;
    if (FAT32(drive))
        upd_fat32info(drive);
    rc = xfs_bio_flush(drive);
    if (rc == E_OK && volume->clean) {
        volume->clean_pending = TRUE;
        rc = clean_flag(drive, CLEANFLAG_SET);
        if (rc == E_OK)
            rc = xfs_bio_flush(drive);
    }
    if (rc == E_OK) {
        volume->clean_pending = FALSE;
        volume->modified = FALSE;
    }
    return rc;
}

LONG mint_fat_sync_all(void)
{
    WORD drive;
    LONG first = E_OK;
    for (drive = 0; drive < NUM_DRIVES; drive++) {
        if (BPBVALID(drive)) {
            long rc = finish_writes(drive);
            if (first == E_OK && rc < 0)
                first = rc;
        }
    }
    return first;
}

/* END special FAT32 extension */
/****************************************************************************/

/****************************************************************************/
/* BEGIN device info */

/* val_bpb and get_bpb are only used in one place
 * so we can inline to save two extra functions
 */

INLINE long
val_bpb (_x_BPB *xbpb, ushort drv)
{
    /* ask every time -> dynamic reconfiguration */
    long max = bio.config (0, BIO_MAX_BLOCK, 0);

    if (xbpb->clsizb > max)
    {
        FAT_ALERT (("FATFS [%c]: unitsize (%li) too small (clsizb = %li)!", DriveToLetter(drv), max, xbpb->clsizb));
        FAT_ALERT (("FATFS [%c]: medium access denied", DriveToLetter(drv)));
        return ENXIO;
    }

    /*
     * other checks:
     */

    /* fat type */
    if (xbpb->ftype != FAT_TYPE_12
        && xbpb->ftype != FAT_TYPE_16
        && xbpb->ftype != FAT_TYPE_32)
    {
        FAT_ALERT (("FATFS [%c]: unknown FAT type (ftype = %i)!", DriveToLetter(drv), xbpb->ftype));
        FAT_ALERT (("FATFS [%c]: medium access denied", DriveToLetter(drv)));
        return EMEDIUMTYPE;
    }

    /* vital values */
    if (xbpb->recsiz & (512 - 1)
        || xbpb->recsiz == 0
        || xbpb->numcl  == 0)
    {
        FAT_ALERT (("FATFS [%c]: vital data illegal (recsiz = %li, numcl = %li)", DriveToLetter(drv), xbpb->recsiz, xbpb->numcl));
        FAT_ALERT (("FATFS [%c]: medium access denied", DriveToLetter(drv)));
        return EMEDIUMTYPE;
    }

    /* root directory size */
    if (xbpb->ftype == FAT_TYPE_32)
    {
        if (xbpb->rdlen != 0
            || xbpb->rdrec < 2
            || xbpb->rdrec > xbpb->numcl + 1)
        {
            FAT_ALERT (("FATFS [%c]: illegal root directory cluster (rdlen = %ld, rdstart = %ld)", DriveToLetter(drv), xbpb->rdlen, xbpb->rdrec));
            FAT_ALERT (("FATFS [%c]: medium access denied", DriveToLetter(drv)));
            return EMEDIUMTYPE;
        }
    }
    else
    {
        if (xbpb->rdlen == 0)
        {
            FAT_ALERT (("FATFS [%c]: illegal root directory len (rdlen = %li)", DriveToLetter(drv), xbpb->rdlen));
            FAT_ALERT (("FATFS [%c]: medium access denied", DriveToLetter(drv)));
            return EMEDIUMTYPE;
        }
    }

    /* number of clusters */
    if ((xbpb->ftype == FAT_TYPE_12 && xbpb->numcl >= 0x0000fefL)
        || (xbpb->ftype == FAT_TYPE_16 && xbpb->numcl >= 0x000ffefL)
        || (xbpb->ftype == FAT_TYPE_32 && xbpb->numcl >= 0xfffffefL))
    {
        FAT_ALERT (("FATFS [%c]: illegal number of clusters (%li - %s-bit FAT)", DriveToLetter(drv), xbpb->numcl,
                (xbpb->ftype == FAT_TYPE_12) ? "12" :
                    (xbpb->ftype == FAT_TYPE_16) ? "16" : "32"
        ));
        FAT_ALERT (("FATFS [%c]: medium access denied", DriveToLetter(drv)));
        return EMEDIUMTYPE;
    }

    /* size of FAT */
    {
        UQUAD minfat = xbpb->numcl + 2; /* size in cluster */

        switch (xbpb->ftype)
        {
            case FAT_TYPE_12:   minfat *= 12;   /* in bits */
                        break;
            case FAT_TYPE_16:   minfat <<= 4;   /* in bits */
                        break;
            case FAT_TYPE_32:   minfat <<= 5;   /* in bits */
                        break;
        }
        minfat = (minfat + 7) >> 3; /* in bytes */

        minfat += xbpb->recsiz - 1L;
        minfat /= xbpb->recsiz;

        if (minfat > xbpb->fsiz)
        {
            FAT_ALERT (("FATFS [%c]: FAT too small (FAT size = %li, minfat = %li)", DriveToLetter(drv), xbpb->fsiz, (long)minfat));
            FAT_ALERT (("FATFS [%c]: medium access denied", DriveToLetter(drv)));
            return EMEDIUMTYPE;
        }
    }

    /* special FAT32 checks */
    if (xbpb->ftype == FAT_TYPE_32)
    {
        /* anyone has a good idea?
         */
    }

    /* device ok */
    return E_OK;
}

INLINE long
get_bpb (_x_BPB *xbpb, DI *di)
{
    _F_BS *fbs;
    _F32_BS *f32bs;
    _F_VI *fvi;

    UNIT *u;
    long r;

    ushort xhdi_ftype;
    int xhdi_explicit;

    /* read boot sector */
    u = bio_boot_read (di);
    if (!u)
    {
        return EBUSY;
    }

    fbs = (void *) u->data;
    f32bs = (void *) u->data;

    xbpb->ftype = FAT_INVALID;

    /*
     * step 1: check for GEM/BGM partition
     */

    if ((di->id[0] == 'B' && di->id[1] == 'G' && di->id[2] == 'M')
        || (di->id[0] == 'G' && di->id[1] == 'E' && di->id[2] == 'M'))
    {

        xbpb->ftype = FAT_TYPE_16;
    }
    else

    /*
     * step 2: check for F32 partition
     */

    if (di->id[0] == 'F' && di->id[1] == '3' && di->id[2] == '2')
    {

        xbpb->ftype = FAT_TYPE_32;
    }
    else

    /*
     * step 3: check for dos medium (supported signs: 0x01, 0x04, 0x06, 0x0b, 0x0c, 0x0e)
     */

    if (di->id[0] == '\0' && di->id[1] == 'D')
    {

        switch (di->id[2])
        {
            case 0x01:
            {
                xbpb->ftype = FAT_TYPE_12;
                break;
            }
            case 0x04:
            case 0x06:
            case 0x0e: /* FAT16, partially or completely above sector 16,450,559 (DOS-limit for CHS access) */
            {
                xbpb->ftype = FAT_TYPE_16;
                break;
            }
            case 0x0b:
            case 0x0c: /* FAT32, partially or completely above sector 16,450,559 (DOS-limit for CHS access) */
            {
                xbpb->ftype = FAT_TYPE_32;
                break;
            }
            default:
            {
                return EMEDIUMTYPE;
            }
        }

        if (xbpb->ftype == FAT_TYPE_12)
        {
            /* FAT12 (floppy): valid descriptors are 0xF0 and 0xF8–0xFF */
            if (fbs->media != 0xf0 && fbs->media < 0xf8)
                FAT_ALERT(("fatfs.c: get_bpb: unknown media descriptor (%x) on %c (ID = %x)",
                       (int) fbs->media, DriveToLetter(di->drv), (int) (di->id[2])));
        }
        else
        {
            /* FAT16/FAT32 (hard disk): must be 0xF8 */
            if (fbs->media != 0xf8)
                FAT_ALERT(("fatfs.c: get_bpb: unknown media descriptor (%x) on %c (ID = %x)",
                       (int) fbs->media, DriveToLetter(di->drv), (int) (di->id[2])));
        }
    }
    else

    /*
     * step 4: check for NULL partition (A, B or other BIOS device)
     */

    if (di->id[0] == '\0' && di->id[1] == '\0' && di->id[2] == '\0')
    {

        if (di->drv == 0 || di->drv == 1)
        {
            /* assume FAT12 disk medium through BIOS ??? */
            xbpb->ftype = FAT_TYPE_12;

        }
        else
        {
            /* assume FAT16 TOS partition through BIOS */
            xbpb->ftype = FAT_TYPE_16;

        }
    }
    else

    /*
     * this can't be a FAT partition
     */
        return EMEDIUMTYPE;

    /* Remember the XHDI-derived FAT type and whether the partition has
     * an explicit XHDI ID; used below to warn when the BPB disagrees with
     * the ID written by the user's partition tool.
     */
    xhdi_ftype = xbpb->ftype;
    xhdi_explicit = !(di->id[0] == '\0' && di->id[1] == '\0' && di->id[2] == '\0');

    /* Don't trust only the partition ID to identify the FAT's type,
     * "Logical sectors per FAT" field in the BPB (0x0B offset) must be
     * 0 in a FAT32 partition. We check for 0 so endiannes doesn't matter.
     */
    if (fbs->fat_length == 0)
    {
        /* This must be in fact a FAT32 */
        xbpb->ftype = FAT_TYPE_32;
        fvi = (void *) (u->data + sizeof (*f32bs));
    }
    else
    {
        /* FAT12 or FAT16 we'll confirm it later checking the number of clusters.*/
    }

    if (le2cpu16(fbs->reserved) >= di->size) return EMEDIUMTYPE;
    xbpb->recsiz = WPEEK_INTEL (fbs->sector_size);
    xbpb->clsiz = fbs->cluster_size;
    xbpb->clsizb = (ULONG)xbpb->recsiz * xbpb->clsiz;

    if (xbpb->recsiz < di->pssize || xbpb->recsiz > 32768 || (xbpb->recsiz & (xbpb->recsiz - 1)) ||
        !xbpb->clsiz || (xbpb->clsiz & (xbpb->clsiz - 1)) || xbpb->clsizb > 65536 ||
        !fbs->reserved || fbs->fats < 1 || fbs->fats > 2)
        return EMEDIUMTYPE;
    xbpb->rdlen = (WPEEK_INTEL (fbs->dir_entries) * 32L + xbpb->recsiz - 1) / xbpb->recsiz;

    xbpb->fatrec = le2cpu16 (fbs->reserved);
    xbpb->fats = fbs->fats;

    switch (xbpb->ftype)
    {
        case FAT_TYPE_12:
        case FAT_TYPE_16:
        {
            xbpb->fsiz = le2cpu16 (fbs->fat_length);

            xbpb->rdrec = xbpb->fatrec + xbpb->fsiz * xbpb->fats;
            xbpb->datrec = xbpb->rdrec + xbpb->rdlen;

            break;
        }
        case FAT_TYPE_32:
        {
            xbpb->fsiz = le2cpu32 (f32bs->fat32_length);

            if (!xbpb->fsiz || xbpb->fsiz > (di->size - xbpb->fatrec) / xbpb->fats)
                return EMEDIUMTYPE;
            xbpb->rdrec = le2cpu32 (f32bs->root_cluster);
            xbpb->datrec = xbpb->fatrec + xbpb->fsiz * xbpb->fats;

            break;
        }
        default:
        {
            xbpb->fsiz =0;
            xbpb->datrec = 0;
            xbpb->rdrec = 0;
            break;
        }
    }

    if (WPEEK_INTEL (fbs->sectors))
    {
        xbpb->numcl = WPEEK_INTEL (fbs->sectors);
    }
    else
    {
        xbpb->numcl = le2cpu32 (fbs->total_sect);
    }

    if (xbpb->datrec >= xbpb->numcl || (ulong)xbpb->numcl > di->size / (xbpb->recsiz / di->pssize))
        return EMEDIUMTYPE;
    xbpb->numcl -= xbpb->datrec;
    xbpb->numcl /= xbpb->clsiz;

    /* Now that we know the number of clusters, we can confirm that we've
     * identified the correct partition's FAT type. Microsoft documentation
     * sets the limits between a FAT12, FAT16 and FAT32 partitions.
     * To mimic Windows and Linux behaviour we allow FAT32 with less than
     * MAX_FAT32_CLUSTERS.
     */
    if (xbpb->numcl <= MAX_FAT12_CLUSTERS && fbs->fat_length)
    {
        xbpb->ftype = FAT_TYPE_12;
        fvi = (void *) (u->data + sizeof (*fbs));
    }
    else if (xbpb->numcl <= MAX_FAT16_CLUSTERS && fbs->fat_length)
    {
        xbpb->ftype = FAT_TYPE_16;
        fvi = (void *) (u->data + sizeof (*fbs));
    }

    /* If the partition ID and the BPB disagree on the FAT type, the
     * user's partition tool wrote inconsistent metadata. We trust the
     * BPB (matches Windows/Linux) but warn so the mismatch is visible.
     */
    if (xhdi_explicit && xbpb->ftype != xhdi_ftype)
    {
        const char *id_name = xhdi_ftype == FAT_TYPE_32 ? "FAT32" :
                              xhdi_ftype == FAT_TYPE_12 ? "FAT12" : "FAT16";
        const char *bpb_name = xbpb->ftype == FAT_TYPE_32 ? "FAT32" :
                               xbpb->ftype == FAT_TYPE_12 ? "FAT12" : "FAT16";

        if (di->id[0] == '\0' && di->id[1] == 'D')
        {
            FAT_ALERT (("FATFS [%c]: partition ID (DOS 0x%02x) implies %s but BPB says %s; using BPB",
                DriveToLetter(di->drv),
                (unsigned char) di->id[2],
                id_name, bpb_name));
        }
        else
        {
            FAT_ALERT (("FATFS [%c]: partition ID (%c%c%c) implies %s but BPB says %s; using BPB",
                DriveToLetter(di->drv),
                di->id[0], di->id[1], di->id[2],
                id_name, bpb_name));
        }
    }

    if (xbpb->ftype == FAT_TYPE_32)
    {
        xbpb->fflag = le2cpu16 (f32bs->flags);
        xbpb->info = le2cpu16 (f32bs->info_sector);
        xbpb->version = le2cpu16 (f32bs->version);

        if (xbpb->version || ((xbpb->fflag & FAT32_NoFAT_Mirror) &&
            (xbpb->fflag & FAT32_ActiveFAT_Mask) >= xbpb->fats))
            return EMEDIUMTYPE;
        if (xbpb->info >= le2cpu16 (fbs->reserved))
        {
            xbpb->info = 0;
        }
    }
    else
    {
        xbpb->info = 0;
        xbpb->fflag = 0;
    }

    xbpb->fats--;

    /* validate device informations */
    r = val_bpb (xbpb, di->drv);

    if (r == E_OK)
    {
        /* update logical sectorsize for block_IO wrapper */
        bio.set_lshift (di, xbpb->recsiz);
    }

    UNUSED (fvi);

    return r;
}

static DEVINFO *
get_devinfo (const ushort drv, long *err)
{
    DI *di;

    _x_BPB xbpb;
    _x_BPB *t = &xbpb;

    mint_bzero(&xbpb, sizeof(xbpb));

    if (BPBVALID (drv) == VALID)
    {
        *err = E_OK;

        return BPB (drv);
    }

    di = bio.get_di (drv);
    if (!di)
    {
        *err = EBUSY;

        return NULL;
    }

    BPB (drv) = kmalloc (sizeof (*BPB (drv)));
    if (!BPB (drv))
    {
        bio.free_di (di);
        *err = ENOMEM;

        FAT_ALERT (("fatfs.c: kmalloc failed in: get_devinfo for BPB (%i)", drv));
        return NULL;
    }

    /* initialize the complete area with 0 */
    mint_bzero (BPB (drv), sizeof (*BPB (drv)));

    *err = get_bpb (t, di);
    if (*err == E_OK)
    {
        DEVINFO *d = BPB (drv);

        d->di       = di;

        d->rdonly   = BIO_WP_CHECK (di);
        d->clean    = 0;

        d->recsiz   = t->recsiz;
        d->clsiz    = t->clsiz;
        d->clsizb   = t->clsizb;
        d->fstart   = t->fatrec;
        d->fend     = t->fatrec + t->fsiz * (t->fats + 1) - 1;
        d->flen     = t->fsiz;
        d->rdstart  = t->rdrec;
        d->rdlen    = t->rdlen;
        d->rdentrys = t->rdlen * (t->recsiz >> 5); /* (t->recsiz / 32); */
        d->dstart   = t->datrec;
        d->doffset  = t->datrec - 2 * t->clsiz; /* the first cluster has the number 2 */
        d->numcl    = t->numcl;
        d->maxcl    = t->numcl + 2;
        d->entrys   = t->clsizb >> 5; /* t->clsizb / 32 */;

        /* initialize root cookie
         * (all values are here NULL from previous zero)
         */
        d->root.dev = drv;
        d->root.name = "";
        d->root.inode = 1;
        d->root.rdev = drv;
        d->root.stcl = 1;
        d->root.info.attr = FA_DIR;
        d->root.info.time = cpu2le16 (timestamp);
        d->root.info.date = cpu2le16 (datestamp);

        d->freecl   = -1; /* unknown */
        d->fat2on   = t->fats;

        switch (t->ftype)
        {
            case FAT_TYPE_12:
            {
                d->ftype    = FAT_TYPE_12;

                d->getcl    = getcl12;
                d->fixcl    = fixcl12;
                d->newcl    = newcl12;
                d->ffree    = ffree12;
                d->lastcl   = 2;

                break;
            }
            case FAT_TYPE_16:
            {
                d->ftype    = FAT_TYPE_16;

                d->getcl    = getcl16;
                d->fixcl    = fixcl16;
                d->newcl    = newcl16;
                d->ffree    = ffree16;
                d->lastcl   = 2;

                break;
            }
            case FAT_TYPE_32:
            {
                d->ftype    = FAT_TYPE_32;

                d->getcl    = getcl32;
                d->fixcl    = fixcl32;
                d->newcl    = newcl32;
                d->ffree    = ffree32;
                d->lastcl   = FAT32_ROFF;

                d->root.stcl    = t->rdrec;
                PUT32_STCL (&(d->root.info), t->rdrec);

                /* FAT stuff
                 */
                d->fmirroring = !(t->fflag & FAT32_NoFAT_Mirror);
                d->current_fat = d->fstart;
                if (!d->fmirroring)
                    d->current_fat += (t->fflag & FAT32_ActiveFAT_Mask) * d->flen;

                /* info sector stuff
                 */
                if (!t->info)
                {
                    d->info_unit = NULL;
                    d->info = NULL;
                }
                else
                {
                    d->info_unit = bio.get_resident (di, t->info, d->recsiz);
                    if (d->info_unit)
                    {
                        d->info = (_FAT32_BFSINFO *) (d->info_unit->data + _FAT32_BFSINFO_OFF);
                        if (memcmp(d->info_unit->data, "RRaA", 4) ||
                            d->info->signature != cpu2le32(FAT32_FSINFOSIG) ||
                            memcmp(d->info_unit->data + 508, "\0\0\x55\xaa", 4))
                            d->info = NULL;
                    }
                    else
                        d->info = NULL;
                }

                val_fat32info (drv);

                break;
            }
        }

        *err = clean_flag(drv, CLEANFLAG_READ);
        if (*err >= 0) {
            CLEAN(drv) = (ushort)*err;
            *err = E_OK;
            BPBVALID(drv) = VALID;
            return d;
        }
        if (FAT32infu(drv))
            bio.rel_resident(FAT32infu(drv));
    }

    bio.free_di (di);
    BPBVALID (drv) = INVALID;
    kfree (BPB (drv)); BPB (drv) = NULL;

    return NULL;
}

/* END device info part */
/****************************************************************************/

/****************************************************************************/
/* BEGIN filesystem */

static long _cdecl
fatfs_root (int drv, fcookie *fc)
{
    long rc;
    if (drv < 0 || drv >= NUM_DRIVES)
        return EDRIVE;
    if (BPBVALID(drv)) {
        rc = xfs_bio_check_media(drv);
        if (rc == E_CHNG)
            mint_fat_retire(drv);
        else if (rc < 0)
            return rc;
    }
    if (!get_devinfo(drv, &rc))
        return rc;
    fc->fs = &fatfs_filesys;
    fc->dev = drv;
    fc->aux = 0;
    fc->index = (long)RCOOKIE(drv);
    RCOOKIE(drv)->links++;
    return E_OK;
}

static long _cdecl
fatfs_lookup (fcookie *dir, const char *name, fcookie *fc)
{
    COOKIE *c = (COOKIE *) dir->index;

    REQUIRE_MEDIA(dir);
    /* 1 - itself */
    if (!*name || (name[0] == '.' && name[1] == '\0'))
    {
        c->links++;
        *fc = *dir;

        return E_OK;
    }

    /* 2 - parent dir */
    if (name[0] == '.' && name[1] == '.' && name[2] == '\0')
    {
        char *temp = NULL;

        if (c->dir == 0)
        {
            /* special case: no parent, ROOT itself */

            *fc = *dir;

            return EMOUNT;
        }

        if (c->dir == RCOOKIE (c->dev)->stcl)
        {
            /* special case: parent is ROOT DIR */

            fc->fs = &fatfs_filesys;
            fc->dev = c->dev;
            fc->aux = 0;
            fc->index = (long) RCOOKIE (c->dev); RCOOKIE (c->dev)->links++;

            return E_OK;
        }

        /* normal case: parent is a SUB DIR */

        {   /* calculate parent path */

            register long i = strlen (c->name);

            i--;
            while (i--)
            {
                if (c->name[i] == '\\')
                {
                    temp = kmalloc (i + 1);
                    if (!temp)
                    {
                        return ENOMEM;
                    }

                    strncpy_f (temp, c->name, i + 1);

                    break;
                }
            }

        }

        {   /* 1. search in INODE cache */

            COOKIE *search;

            search = c_hash_lookup (temp, c->dev);
            if (search)
            {
                kfree (temp);

                fc->fs = &fatfs_filesys;
                fc->dev = c->dev;
                fc->aux = 0;
                fc->index = (long) search;

                search->links++;

                return E_OK;
            }
        }

        {   /* 2. search on disk */

            oDIR odir;
            long stcl = 0;
            long r;

            r = __opendir (&odir, c->dir, c->dev);
            if (r == E_OK)
            {
                r = __seekdir (&odir, 1);
                if (r == E_OK)
                {
                    if (strncmp (odir.info->name, "..         ", 11) == 0)
                    {
                        stcl = GET_STCL (odir.info, odir.dev);
                        if (stcl == 0)
                            stcl = 1;
                    }
                    else
                    {
                        r = ENOENT;
                    }
                }

                __closedir (&odir);
            }

            if (r == E_OK)
            {
                r = __opendir (&odir, stcl, c->dev);
                if (r == E_OK)
                {
                    char buf[VFAT_NAMEMAX];

                    while ((r = __nextdir (&odir, buf, VFAT_NAMEMAX)) >= 0)
                    {
                        if (GET_STCL (odir.info, c->dev) == c->dir)
                        {
                            COOKIE *found;

                            ULONG index;
                            long rc = assign_index(BPB(c->dev), physical_slot(c->dev, odir.u, odir.info),
                                                   0, FALSE, &index);
                            if (rc < 0) {
                                r = rc;
                                break;
                            }
                            found = c_get_cookie (temp);
                            if (!found)
                            {
                                r = ENOMEM;
                                break;
                            }

                            temp = NULL;

                            found->dev = c->dev;
                            found->rdev = c->dev;
                            found->inode = index;
                            found->dir = stcl;
                            found->offset = odir.index;
                            found->stcl = GET_STCL (odir.info, c->dev);
                            found->flen = le2cpu32 (odir.info->flen);
                            found->info = *(odir.info);
                            found->slots = r;

                            fc->fs = &fatfs_filesys;
                            fc->dev = c->dev;
                            fc->aux = 0;
                            fc->index = (long) found;

                            r = E_OK;
                            break;
                        }
                    }

                    __closedir (&odir);
                }
            }

            if (temp) kfree (temp);

            return r;
        }
    }

    /* 3 - normal name */
    {
        COOKIE *search;
        register long r;

        r = search_cookie (c, &search, name, 0);
        if (r == E_OK)
        {
            fc->fs = &fatfs_filesys;
            fc->dev = c->dev;
            fc->aux = 0;
            fc->index = (long) search;
        }

        return r;
    }
}

static DEVDRV * _cdecl
fatfs_getdev (fcookie *fc, long *devsp)
{

    if (fc->fs == &fatfs_filesys) return &fatfs_device;

    *devsp = ENOSYS;
    return NULL;
}

static long _cdecl
fatfs_getxattr (fcookie *fc, XATTR *xattr)
{
    COOKIE *c = (COOKIE *) fc->index;

    REQUIRE_MEDIA(fc);
    xattr->index    = c->inode;
    xattr->dev  = c->dev;
    xattr->rdev = c->rdev;

    xattr->uid  = ROOT_UID (c->dev);
    xattr->gid  = ROOT_GID (c->dev);

    xattr->blksize  = CLUSTSIZE (c->dev);
    xattr->nlink    = 1;

    if (c->info.attr & FA_DIR)
    {
        xattr->mode = S_IFDIR;

        if (c->stcl == 1)
        {
            /* rootdir have fixed values */
            xattr->blksize  = SECSIZE (c->dev);
            xattr->nblocks  = ROOTSIZE (c->dev);
        }
        else
        {
            register long cluster = c->stcl;

            xattr->nblocks  = 0;
            do {
                xattr->nblocks++;
            }
            while ((cluster = GETCL (cluster, c->dev, 1)) > 0);
            xattr->nlink    = 2; /* subdirs have 2 links */
        }

        xattr->size = xattr->blksize * xattr->nblocks;
    }
    else
    {
        xattr->mode = S_IFREG;

        xattr->size = c->flen;
        xattr->nblocks  = (xattr->size + xattr->blksize - 1) / xattr->blksize;
    }

    xattr->mode |= (ROOT_MODE (c->dev) & DEFAULT_DIRMODE);

    if (!(c->info.attr & FA_DIR))
    {
        if (!is_exec (c->info.name + 8))
        {
            xattr->mode &= ~(S_IXUSR | S_IXGRP | S_IXOTH);
        }
    }

    if (c->info.attr & FA_RDONLY)
    {
        xattr->mode &= ~(S_IWUSR | S_IWGRP | S_IWOTH);
    }

    if (c->info.attr == FA_SYMLINK)
    {
        xattr->mode = S_IFLNK | 0777;
    }

    xattr->mtime    = le2cpu16 (c->info.time);
    xattr->mdate    = le2cpu16 (c->info.date);
    xattr->atime    = xattr->mtime;
    xattr->adate    = c->info.adate ? le2cpu16 (c->info.adate) : xattr->mdate;
    xattr->ctime    = c->info.ctime ? le2cpu16 (c->info.ctime) : xattr->mtime;
    xattr->cdate    = c->info.cdate ? le2cpu16 (c->info.cdate) : xattr->mdate;
    xattr->attr = c->info.attr & FA_TOSVALID;

    return E_OK;
}

static long _cdecl
fatfs_chattr (fcookie *fc, int attrib)
{
    COOKIE *c = (COOKIE *) fc->index;
    long r = EACCES;

    REQUIRE_MEDIA(fc);
    REQUIRE_WRITABLE(c->dev);

    if (c->dir)
    {
        /* only the lowest 8 bits are used */
        c->info.attr = attrib & FA_TOSVALID;

        r = write_cookie (c);
        if (r)
        {
        }
        else
        {
            if (c->dev == 0 || c->dev == 1)
            {
                bio_SYNC_DRV ((&bio), DI (c->dev));
            }

            r = E_OK;
        }
    }

    return r;
}

static long _cdecl
fatfs_chown (fcookie *fc, int uid, int gid)
{
    COOKIE *c = (COOKIE *) fc->index;

    REQUIRE_MEDIA(fc);
    REQUIRE_WRITABLE(c->dev);

    if (c->dir == 0)
    {
        ROOT_UID (c->dev) = uid;
        ROOT_GID (c->dev) = gid;
    }

    /* temporary: always return E_OK to make Unix programs happy
     *            this will be removed if MiNT-Lib automatically do this
     */

    return E_OK;
}

static long _cdecl
fatfs_chmode (fcookie *fc, unsigned mode)
{
    COOKIE *c = (COOKIE *) fc->index;

    REQUIRE_MEDIA(fc);
    REQUIRE_WRITABLE(c->dev);

    if (c->dir == 0)
    {
        ROOT_MODE (c->dev) = mode;
    }
    else
    {
        char new;

        if (!(mode & S_IWUSR))
        {
            new = c->info.attr | FA_RDONLY;
        }
        else
        {
            new = c->info.attr & ~FA_RDONLY;
        }

        if (c->info.attr & FA_DIR)
        {
            if (mode & S_ISUID)
            {
                /* hidden directory */
                new |= FA_HIDDEN;
            }
            else
            {
                new &= ~FA_HIDDEN;
            }
        }

        if (new != c->info.attr)
        {
            long r;

            c->info.attr = new;
            r = write_cookie (c);
            if (r)
            {
                return r;
            }

            if (c->dev == 0 || c->dev == 1)
            {
                bio_SYNC_DRV ((&bio), DI (c->dev));
            }
        }
    }

    return E_OK;
}

static long _cdecl
fatfs_mkdir (fcookie *dir, const char *name, unsigned mode)
{
    COOKIE *c = (COOKIE *) dir->index;
    COOKIE *new = NULL;
    long r;

    REQUIRE_MEDIA(dir);
    UNUSED (mode);

    REQUIRE_WRITABLE(c->dev);

    /* check if dir exist */
    r = search_cookie (c, NULL, name, 0);
    if (r == E_OK)
    {
        return EACCES;
    }

    r = make_cookie (c, &new, name, FA_DIR);
    if (r == E_OK)
    {
        long stcl;

        stcl = r = nextcl (0, c->dev);
        if (r > 0)
        {
            PUT_STCL (&(new->info), c->dev, stcl);
            new->stcl = stcl;

            r = write_cookie (new);
            if (r == E_OK)
            {
                UNIT *u;

                u = bio_data_getunit (c->dev, stcl);
                if (u)
                {
                    register const ushort date = cpu2le16 (datestamp);
                    register const ushort time = cpu2le16 (timestamp);
                    register _DIR *info = (_DIR *) u->data;
                    register long j;

                    quickzero ((char *)u->data, CLUSTSIZE (c->dev) >> 8);

                    info->name[0] = '.';
                    for (j = 1; j < 11; j++) info->name[j] = ' ';
                    info->attr = FA_DIR;
                    info->date = date;
                    info->time = time;
                    PUT_STCL (info, c->dev, stcl);

                    info++;
                    info->name[0] = info->name[1] = '.';
                    for (j = 2; j < 11; j++) info->name[j] = ' ';
                    info->attr = FA_DIR;
                    info->date = date;
                    info->time = time;
                    if ((new->dir > 1) && (new->dir != RCOOKIE (c->dev)->stcl))
                    {
                        PUT_STCL (info, c->dev, new->dir);
                    }

                    bio_MARK_MODIFIED ((&bio), u);
                    bio_SYNC_DRV ((&bio), DI (c->dev));

                    rel_cookie (new);

                    return E_OK;

                }
                else /* if (ptr) */
                {
                    r = EREAD;
                }

            }
            else /* if (r == E_OK) */
            {
            }

        }
        else /* if (r > 0) */
        {
        }

        unlink_cookie (new);
        rel_cookie (new);
    }
    else /* if (r == E_OK) */
    {
    }

    return r;
}

static long _cdecl
fatfs_rmdir (fcookie *dir, const char *name)
{
    COOKIE *c;
    oDIR cursor;
    long rc;

    REQUIRE_MEDIA(dir);
    REQUIRE_WRITABLE(dir->dev);
    if (!*name || is_special_name(name))
        return EACCES;
    rc = search_cookie((COOKIE *)dir->index, &c, name, 0);
    if (rc < 0)
        return rc;
    if (!(c->info.attr & FA_DIR) || c == RCOOKIE(dir->dev) || c->links > 1) {
        rc = EACCES;
    } else {
        __opendir(&cursor, c->stcl, c->dev);
        while ((rc = __nextdir(&cursor, NULL, 0)) >= 0) {
            /* Only the two structural short entries are exempt. */
            if (rc || !(cursor.info->attr & FA_DIR) ||
                (memcmp(cursor.info->name, ".          ", 11) &&
                 memcmp(cursor.info->name, "..         ", 11))) {
                rc = EACCES;
                break;
            }
        }
        __closedir(&cursor);
        if (rc == ENMFILES)
            rc = unlink_cookie(c);
    }
    rel_cookie(c);
    return rc;
}

static long _cdecl
fatfs_creat (fcookie *dir, const char *name, unsigned mode, int attrib, fcookie *fc)
{
    COOKIE *c = (COOKIE *) dir->index;
    COOKIE *new = NULL;
    long r;

    REQUIRE_MEDIA(dir);
    UNUSED (mode);

    REQUIRE_WRITABLE(c->dev);

    r = make_cookie (c, &new, name, attrib);

    fc->fs = &fatfs_filesys;
    fc->dev = c->dev;
    fc->aux = 0;
    fc->index = (long) new;

    bio_SYNC_DRV ((&bio), DI (c->dev));

    return r;
}

static long _cdecl
fatfs_remove (fcookie *dir, const char *name)
{
    COOKIE *c;
    long rc;

    REQUIRE_MEDIA(dir);
    REQUIRE_WRITABLE(dir->dev);
    if (!*name || is_special_name(name))
        return EACCES;
    rc = search_cookie((COOKIE *)dir->index, &c, name, 0);
    if (rc < 0)
        return rc;
    rc = (c->info.attr & FA_DIR) ? EACCES : unlink_cookie(c);
    rel_cookie(c);
    return rc;
}

static long _cdecl
fatfs_getname (fcookie *root, fcookie *dir, char *pathname, int size)
{
    const char *r = ((COOKIE *) root->index)->name;
    const char *d = ((COOKIE *) dir->index)->name;
    long i, j;

    REQUIRE_MEDIA(dir);
    if (size <= 0)
    {
        return EBADARG;
    }

    *pathname = '\0';

    if (COOKIE_EQUAL (root, dir))
    {
        return E_OK;
    }

    i = strlen (r);
    j = strlen (d);
    if (j > i)
    {
        if ((j - i) < size)
        {
            strcpy (pathname, d + i);

            return E_OK;
        }

        return EBADARG;
    }

    return EINTERNAL;
}

/*
 * recursivly clean inode cache for all cached entries
 * of a moved directory
 *
 * XXX this is only neccessary for cached childs of
 *     the moved directory I think (now the complete
 *     hierachy is cleaned) -> todo
 *
 * XXX most likely it's also enough to just correct the
 *     c->dir back pointer to the parent directory;
 *     but I'm not sure about the side effects
 *
 * btw. the inode cache design is wrong :-/
 */
static long
clean_cache_hierachy (COOKIE *parent)
{
    int i;

    for (i = 0; i < COOKIE_CACHE; i++)
    {
        COOKIE *c = &(cookies[i]);

        if (c->name)
        {
            if (!c->retired && c->dev == parent->dev && c->dir == parent->stcl)
            {
                if (c->links)
                    return EACCES;

                if (c->info.attr & FA_DIR)
                {
                    char *s;

                    s = strrchr(c->name, '\\');
                    if (s) s++;
                    else s = c->name;

                    if (!is_special_name(s))
                    {

                        if (clean_cache_hierachy (c))
                            return EACCES;
                    }
                }

                c_del_cookie (c);
            }
        }
    }

    return 0;
}

static long _cdecl
fatfs_rename (fcookie *olddir, char *oldname, fcookie *newdir, const char *newname)
{
    COOKIE *oldd = (COOKIE *) olddir->index;
    COOKIE *newd = (COOKIE *) newdir->index;
    COOKIE *old;
    long r;

    REQUIRE_MEDIA(olddir);
    REQUIRE_MEDIA(newdir);
    REQUIRE_WRITABLE(oldd->dev);

    /* on same device? */
    if (oldd->dev != newd->dev)
    {
        return EXDEV;
    }

    /* search_cookie doesn't find '.' or '..' in the root directory
     * so we verify here that newname does not match '.' or '..'
     */
    if (newd->dir == 0)
    {
        /* newdir is root directory */

        if (is_special_name(newname))
        {
            return EACCES;
        }
    }

    r = search_cookie (oldd, &old, oldname, 0);
    if (r)
    {
        return r;
    }

    /* Lookup both spellings through the filesystem. Case changes and
     * replacing the LFN by this entry's own SFN refer to the same cookie. */
    {
        COOKIE *destination;
        r = search_cookie(newd, &destination, newname, 0);
        if (r == E_OK) {
            r = destination == old ? E_OK : EACCES;
            rel_cookie(destination);
        }
        if (r && r != ENOENT) {
            rel_cookie(old);
            return r;
        }
    }

#define RENAME_IN_USE 1

    if (old->info.attr & FA_DIR)
    {
        /* check if directory move violate the
         * directory hierachy
         *
         * we need todo this only if the new directory is not
         * the root directory (there can't be a violation against
         * the root directory :-))
         */
        if (newd->dir != 0)
        {
            COOKIE *traverse;

            traverse = newd;
            traverse->links++;

            for (;;)
            {
                COOKIE *check;

                if (traverse->stcl == old->stcl)
                {
                    rel_cookie (traverse);
                    rel_cookie (old);

                    return EINVAL;
                }

                /* stcl is 0 if <path>/.. point to the root directory
                 * root directory is our termination condition for
                 * no found violation
                 */
                if (traverse->stcl == 0)
                {
                    rel_cookie (traverse);
                    break;
                }

                /* clear the negative lookup cache */
                if (traverse->lastlookup)
                {
                    kfree (traverse->lastlookup);
                    traverse->lastlookup = NULL;
                }

                r = search_cookie (traverse, &check, "..", 0);
                if (r)
                {
                    rel_cookie (traverse);
                    rel_cookie (old);

                    return r;
                }

                rel_cookie (traverse);
                traverse = check;
            }
        }

        /* clean inode cache on directory move
         * inode cache is designed in the wrong way :-(
         */
        r = clean_cache_hierachy (old);
        if (r)
        {
            rel_cookie (old);

            return r;
        }
    }

    if (!old->slots && !VFAT (old->dev) && COOKIE_EQUAL (olddir, newdir))
    {
        /* special case for non VFAT drives -> position save renaming
         *
         * requirenments:
         *
         * 1. the file is in the same directory [COOKIE_EQUAL]
         * 2. the old filename has no VFAT entries [!old->slots]
         * 3. the new filename is a 8+3 name [!VFAT (dev)]
         *    the new 8+3 name is verified later but !VFAT
         *    guarantees that the validated name is 8+3 if
         *    make_shortname returns successfully
         *
         * side effect: the '..' in directories must not be
         *              updated
         */

        char shortname[FAT_NAMEMAX];

        /* verify new name */
        r = make_shortname (oldd, newname, shortname, NULL);
        if (r)
        {
            rel_cookie (old);
            return r;
        }

        /* update directory entry */
        str2dir (shortname, old->info.name);

        /* here we must update the inode cache self
         */
        {
            register char *name;

            name = fullname (oldd, shortname);
            if (!name)
            {
                rel_cookie (old);

                return ENOMEM;
            }

            c_hash_remove (old);
            {
                kfree (old->name);
                old->name = name;
            }
            c_hash_install (old);
        }

        /* invalidate negative lookup cache
         */
        if (oldd->lastlookup)
        {
            kfree (oldd->lastlookup);
            oldd->lastlookup = NULL;
        }

        /* update data on disk */
        r = write_cookie (old);

        rel_cookie (old);
        bio_SYNC_DRV ((&bio), DI (oldd->dev));
    }
    else
    {
        /* normal renaming
         *
         * if a directory is moved the '..' entry must be
         * updated
         */

        UNIT *parents = NULL;
        _DIR *dotdot = NULL;
        if ((old->info.attr & FA_DIR) && !COOKIE_EQUAL(olddir, newdir)) {
            parents = bio_data_read(old->dev, old->stcl);
            if (!parents) {
                rel_cookie(old);
                return EREAD;
            }
            dotdot = ((_DIR *)parents->data) + 1;
            if (!(dotdot->attr & FA_DIR) || memcmp(dotdot->name, "..         ", 11)) {
                rel_cookie(old);
                return EREAD;
            }
            bio.lock(parents);
        }
        r = make_cookie(newd, &old, newname, old->info.attr);
        if (r == E_OK) {
            if (dotdot) {
                PUT_STCL(dotdot, old->dev, newd->dir ? newd->stcl : 0);
                bio_MARK_MODIFIED((&bio), parents);
            }
            rel_cookie(old);
        }
        if (parents)
            bio.unlock(parents);
        rel_cookie(old);
        if (r < 0)
            return r;
        bio_SYNC_DRV ((&bio), DI (oldd->dev));
    }

    return r;
}

static long _cdecl
fatfs_opendir (DIR *dirh, int flags)
{
    COOKIE *c = (COOKIE *) dirh->fc.index;
    oDIR *dir;
    long r;

    UNUSED(flags);
    REQUIRE_MEDIA(&dirh->fc);
    dir = kmalloc(sizeof(*dir));
    if (!dir)
        return ENOMEM;
    r = __opendir(dir, c->stcl, c->dev);
    if (r < 0) {
        kfree(dir);
        return r;
    }
    dirh->index = 0;
    c->links++;
    memcpy(dirh->fsstuff, &dir, sizeof(dir));
    return r;
}

static long _cdecl
fatfs_readdir (DIR *dirh, char *nm, int nmlen, fcookie *fc)
{
    oDIR *dir;
    COOKIE *parent = (COOKIE *)dirh->fc.index;
    COOKIE *entry;
    BOOL short_mode = dirh->flags == TOS_SEARCH;
    unsigned prefix = short_mode ? 0 : sizeof(ULONG);
    char alias[FAT_NAMEMAX];
    char *longname, *display;
    long slots, rc = E_OK, before_index, before_real;

    REQUIRE_MEDIA(&dirh->fc);
    if (nmlen <= (int)prefix)
        return ERANGE;
    longname = kmalloc(VFAT_NAMEMAX);
    if (!longname)
        return ENOMEM;
    memcpy(&dir, dirh->fsstuff, sizeof(dir));
    before_index = dir->index;
    before_real = dir->real_index;
    slots = __nextdir(dir, longname, VFAT_NAMEMAX);
    if (slots < 0) {
        rc = slots;
        goto out;
    }
    display = longname;
    if (short_mode) {
        dir2str(dir->info->name, alias);
        display = alias;
    }
    if (strlen(display) >= (size_t)nmlen - prefix) {
        rc = ERANGE;
        goto out;
    }
    if (is_special_name(longname)) {
        rc = fatfs_lookup(&dirh->fc, longname, fc);
        if (rc < 0)
            goto out;
        entry = (COOKIE *)fc->index;
    } else {
        rc = hold_dir_entry(parent, dir, longname, slots, &entry);
        if (rc < 0)
            goto out;
    }
    fc->fs = &fatfs_filesys;
    fc->dev = dir->dev;
    fc->aux = 0;
    fc->index = (long)entry;
    dirh->index = dir->index;
    if (!short_mode)
        unaligned_putl(nm, entry->inode);
    strcpy(nm + prefix, display);
out:
    __closedir(dir);
    if (rc < 0) {
        dir->index = before_index;
        dir->real_index = before_real;
    }
    kfree(longname);
    return rc;
}

static long _cdecl
fatfs_rewinddir (DIR *dirh)
{
    COOKIE *c = (COOKIE *)dirh->fc.index;
    oDIR *dir;

    REQUIRE_MEDIA(&dirh->fc);
    memcpy(&dir, dirh->fsstuff, sizeof(dir));
    __closedir(dir);
    dirh->index = 0;
    return __opendir(dir, c->stcl, c->dev);
}

static long _cdecl
fatfs_closedir (DIR *dirh)
{
    COOKIE *c = (COOKIE *) dirh->fc.index;

    oDIR *dir;
    memcpy(&dir, dirh->fsstuff, sizeof(dir));
    __closedir(dir);
    kfree(dir);
    memset(dirh->fsstuff, 0, sizeof(dir));
    rel_cookie (c);

    return E_OK;
}

static long _cdecl
fatfs_pathconf (fcookie *dir, int which)
{

    REQUIRE_MEDIA(dir);
    switch (which)
    {
        case DP_INQUIRE:    return DP_VOLNAMEMAX;
        case DP_IOPEN:      return UNLIMITED;
        case DP_MAXLINKS:   return 1;
        case DP_PATHMAX:    return VFAT (dir->dev) ? VFAT_PATHMAX - 1 : FAT_PATHMAX - 1;
        case DP_NAMEMAX:    return VFAT (dir->dev) ? VFAT_NAMEMAX - 1 : FAT_NAMEMAX - 1;
        case DP_ATOMIC:     return CLUSTSIZE (dir->dev);
        case DP_TRUNC:      return VFAT (dir->dev) ? DP_NOTRUNC : DP_DOSTRUNC;
        case DP_CASE:       return VFAT (dir->dev) ? DP_CASEINSENS : DP_CASECONV;
        case DP_MODEATTR:   return (FA_TOSVALID
                        | DP_FT_DIR
                        | DP_FT_REG
                        | (SLNK (dir->dev) ? DP_FT_LNK : 0)
                    );
        case DP_XATTRFIELDS:    return (DP_INDEX
                        | DP_DEV
                        | DP_BLKSIZE
                        | DP_SIZE
                        | DP_NBLOCKS
                        | DP_MTIME
                        | (VFAT (dir->dev) ? (DP_ATIME | DP_CTIME) : 0)
                    );
        case DP_VOLNAMEMAX: return FAT_NAMEMAX - 2; /* . and \0 */
    }

    return ENOSYS;
}

static long _cdecl
fatfs_dfree (fcookie *dir, long *buf)
{
    REQUIRE_MEDIA(dir);
    return DFREE (dir, (unsigned long *)buf);
}

static long _cdecl
fatfs_writelabel (fcookie *dir, const char *name)
{
    oDIR odir;
    long index = 0;
    long r;

    REQUIRE_MEDIA(dir);
    REQUIRE_WRITABLE(dir->dev);

    r = __opendir (&odir, RCOOKIE (dir->dev)->stcl, dir->dev);
    if (r < 0) return r;
    while ((r = __SEEKDIR (&odir, index++)) == E_OK)
    {
        if (odir.info->name[0] && odir.info->name[0] != (char) 0xe5)
        {
            if (!(((odir.info->attr & (FA_DIR | FA_LABEL)) != FA_LABEL)
                || (odir.info->attr == FA_VFAT)))
            {
                break;
            }
        }
    }

    if (r == ENMFILES)
    {
        /* no label found, search free entry */

        index = 0;

        while ((r = __SEEKDIR (&odir, index++)) == E_OK)
        {
            if (odir.info->name[0] == (char) 0xe5)
                /* deleted entry */
                break;
            if (odir.info->name[0] == '\0')
                /* never used */
                break;
        }
    }

    if (r == E_OK)
    {
        register union { const char *cc; const unsigned char *c; } nameptr;
        register const char *table = DEFAULT_T (dir->dev);
        register const uchar *src;
        register char *dst = odir.info->name;
        register long i;

        nameptr.cc = name;
        src = nameptr.c;

        for (i = 0; i < 11 && *src; i++)
        {
            register int upper = TOUPPER ((int)*src & 0xff);

            if (!table[upper])
                *dst++ = (*src == ' ') ? ' ' : '_';
            else
                *dst++ = upper;

            src++;
        }

        /* fill out with spaces */
        for (; i < 11; i++)
            *dst++ = ' ';

        /* set up entry */
        odir.info->attr = FA_LABEL;
        odir.info->lcase = 0;
        odir.info->ctime_ms = 0;
        odir.info->ctime = 0;
        odir.info->cdate = 0;
        odir.info->adate = 0;
        odir.info->stcl_fat32 = 0;
        odir.info->time = cpu2le16 (timestamp);
        odir.info->date = cpu2le16 (datestamp);
        odir.info->stcl = 0;
        odir.info->flen = 0;

        __updatedir (&odir);

        bio_SYNC_DRV ((&bio), DI (dir->dev));
    }

    __closedir (&odir);

    return r;
}

static long _cdecl
fatfs_readlabel (fcookie *dir, char *name, int namelen)
{
    oDIR odir;
    long index = 0;
    long r;

    /* set up empty label */
    *name = '\0';

    REQUIRE_MEDIA(dir);
    r = __opendir (&odir, RCOOKIE (dir->dev)->stcl, dir->dev);
    if (r < 0) return r;
    while ((r = __SEEKDIR (&odir, index++)) == E_OK)
    {
        if (odir.info->name[0] && odir.info->name[0] != (char) 0xe5)
        {
            if (!(((odir.info->attr & (FA_DIR | FA_LABEL)) != FA_LABEL)
                || (odir.info->attr == FA_VFAT)))
            {
                break;
            }
        }
    }

    if (r == E_OK)
    {
        register long space = 0;
        register long i;

        for (i = 0; namelen && i < 11; namelen--, i++)
        {
            name[i] = odir.info->name[i];
            if (odir.info->name[i] == ' ') space++;
            else space = 0;
        }

        if (namelen == 0)
        {
            r = EBADARG;
        }
        else
        {
            i -= space;
            name[i] = '\0';
            r = E_OK;
        }
    }
    else if (r == ENMFILES)
    {
        r = ENOENT;
    }

    __closedir (&odir);

    return r;
}

static long _cdecl
fatfs_symlink (fcookie *dir, const char *name, const char *to)
{
    FILEPTR f;
    ushort linklen;
    long r;

    REQUIRE_MEDIA(dir);
    if (!SLNK (dir->dev))
        return ENOSYS;

    REQUIRE_WRITABLE(dir->dev);

    /* check if file exist */
    r = search_cookie ((COOKIE *) dir->index, NULL, name, 0);
    if (r == E_OK)
    {
        return EACCES;
    }

    r = fatfs_creat (dir, name, 0, FA_SYMLINK, &(f.fc));
    if (r)
    {
        return r;
    }

    f.flags = O_TRUNC | O_WRONLY;
    f.links = 0;

    r = fatfs_open (&f);
    if (r)
    {
        unlink_cookie ((COOKIE *) f.fc.index);

    }
    else
    {
        linklen = strlen (to) + 1;
        if (linklen & 1)
            linklen += 1;

        fatfs_write (&f, (char *) &linklen, 2);
        fatfs_write (&f, to, linklen - 1);
        fatfs_write (&f, "\0", 1);
        fatfs_close (&f, 0);

    }

    fatfs_release (&(f.fc));

    return r;
}

static long _cdecl
fatfs_readlink (fcookie *file, char *buf, int len)
{
    COOKIE *c = (COOKIE *) file->index;
    FILEPTR f;
    ushort linklen;
    long r;

    REQUIRE_MEDIA(file);
    if (c->info.attr != FA_SYMLINK)
    {
        return EACCES;  /* EINVAL on HP-UX */
    }

    (void) fatfs_dupcookie (&(f.fc), file);

    f.flags = O_RDONLY;
    f.links = 0;
    r = fatfs_open (&f);
    if (r == E_OK)
    {
        r = fatfs_read (&f, (char *) &linklen, 2);
        if (r != 2)
        {
            /* read error */
            r = (r < 0) ? r : EERROR;
        }
        else if (!linklen || linklen > len)
        {
            r = EBADARG;
        }
        else
        {
            r = fatfs_read (&f, buf, linklen);
            if (r == linklen)
            {
                r = buf[linklen - 1] ? EREAD : E_OK;
            }
            else
            {
                /* read error */
                r = (r < 0) ? r : EERROR;
            }
        }

        (void) fatfs_close (&f, 0);
    }
    else
    {
    }

    (void) fatfs_release (&(f.fc));

    return r;
}

void mint_fat_retire(WORD drv)
{
    COOKIE *root;
    unsigned i;
    if (drv < 0 || drv >= NUM_DRIVES || !BPBVALID(drv))
        return;
    xfs_bio_media_lost(drv);
    if (FAT32infu(drv))
        bio.rel_resident(FAT32infu(drv));
    bio.free_di(DI(drv));
    root = RCOOKIE(drv);
    forget_indices(BPB(drv));
    BPBVALID(drv) = INVALID;
    BPB(drv) = NULL;
    for (i = 0; i < COOKIE_CACHE; i++) {
        COOKIE *c = &cookies[i];
        if (!c->name || c->retired || c->dev != drv)
            continue;
        c_hash_remove(c);
        c->retired = TRUE;
        if (!c->links)
            c_del_cookie(c);
    }
    root->retired = TRUE;
    root->links++;
    rel_cookie(root);
}

static long _cdecl
fatfs_dskchng (int drv, int mode)
{
    long rc;
    if (drv < 0 || drv >= NUM_DRIVES || !BPBVALID(drv))
        return 0;
    rc = mode ? E_CHNG : xfs_bio_check_media(drv);
    if (rc != E_CHNG)
        return rc;
    mint_fat_retire(drv);
    return 1;
}

static long _cdecl
fatfs_release (fcookie *fc)
{
    register COOKIE *c = (COOKIE *) fc->index;

    rel_cookie (c);

    return E_OK;
}

static long _cdecl
fatfs_dupcookie (fcookie *dst, fcookie *src)
{
    register COOKIE *c = (COOKIE *) src->index;

    REQUIRE_MEDIA(src);
    c->links++;
    *dst = *src;

    return E_OK;
}

static long _cdecl
fatfs_sync (void)
{
    return mint_fat_sync_all();
}

static long _cdecl
fatfs_unmount (int drv)
{
    long i, rc;
    if (drv < 0 || drv >= NUM_DRIVES || !BPBVALID(drv))
        return EUNDEV;
    if (RCOOKIE(drv)->links)
        return EACCES;
    for (i = 0; i < COOKIE_CACHE; i++)
        if (!cookies[i].retired && cookies[i].dev == drv && cookies[i].links)
            return EACCES;
    rc = finish_writes(drv);
    if (rc < 0)
        return rc;
    if (FAT32infu(drv))
        bio.rel_resident(FAT32infu(drv));
    forget_indices(BPB(drv));
    kfree(RCOOKIE(drv)->lastlookup);

    /* invalid all cookies */
    {
        register long i;
        for (i = 0; i < COOKIE_CACHE; i++)
        {
            register COOKIE *c = &(cookies[i]);
            if (!c->retired && c->dev == drv)
            {
                if (c->name)
                {
                    c_del_cookie (c);
                }
            }
        }
    }

    /* free the DI (also invalidate cache units) */
    bio.free_di (DI (drv));

    /* invalidate the BPB */
    BPBVALID (drv) = INVALID;

    /* free the dynamically allocated memory */
    kfree (BPB (drv)); BPB (drv) = NULL;

    return E_OK;
}

/* END filesystem */
/****************************************************************************/

/****************************************************************************/
/* BEGIN device driver */

/*
 * internal
 */

static long
__FIO (FILEPTR *f, char *buf, long bytes, ushort mode)
{
    COOKIE *c = (COOKIE *) f->fc.index;
    FILE *ptr = (FILE *) f->devinfo;
    const ushort dev = c->dev;
    long current = ptr->current;
    long temp = c->flen - f->pos;
    long todo;
    long offset;
    long data;

    if (ptr->error < 0)
    {
        register long i = ptr->error;
        ptr->error = 0;
        return i;
    }

    if (bytes <= 0)
    {

        return 0;
    }

    if (mode == READ)
    {
        if (temp <= 0)
        {
            return 0;
        }
        bytes = MIN (bytes, temp);
    }
    else
    {
        REQUIRE_WRITABLE(dev);
    }

    todo = bytes;

    if (c->stcl == 0)
    {
        /* A nonempty file must already own its first cluster. */
        if (mode == READ || c->flen)
            return EREAD;
        current = nextcl (0, dev);
        if (current <= 0)
        {
            return EACCES;
        }
        c->stcl = ptr->current = current;
        PUT_STCL (&(c->info), dev, current);
    }

    while (todo > 0)
    {
        temp = f->pos / CLUSTSIZE (dev);

        while (temp > ptr->cl)
        {
            /* get next cluster */

            current = NEXTCL (current, dev, mode);
            if (current <= 0)
            {
                /* bad clustered */
                ptr->error = current < 0 ? current : EREAD;
                break;
            }

            ptr->current = current;
            ptr->cl++;
        }
        if (ptr->error < 0)
            break;

        /* offset */
        offset = f->pos % CLUSTSIZE (dev);

        if ((todo >= CLUSTSIZE (dev)) && (offset == 0))
        {
            register long cls = 1;
            data = CLUSTSIZE (dev);

            if (todo - data > CLUSTSIZE (dev))
            {
                register long oldcl = ptr->current;
                register long newcl = NEXTCL (oldcl, dev, mode);

                /* linear read/write optimization */
                while ((newcl > 0) && (newcl == (oldcl + 1)))
                {
                    data += CLUSTSIZE (dev);
                    cls++;

                    ptr->current++;
                    ptr->cl++;

                    if (todo - data > CLUSTSIZE (dev))
                    {
                        oldcl = newcl;
                        newcl = NEXTCL (oldcl, dev, mode);
                    }
                    else
                        break;
                }
            }

            /* read/write direct */
            if (mode == READ)
            {
                ptr->error = bio_data_l_read (dev, current, cls, buf);
            }
            else
            {
                ptr->error = bio_data_l_write (dev, current, cls, buf);
            }

            if (ptr->error)
            {
                break;
            }

            current = ptr->current;
        }
        else
        {
            UNIT *u;

            data = MIN (todo, CLUSTSIZE (dev) - offset);

            /* read the unit */
            u = bio_data_read (dev, ptr->current);
            if (!u)
            {
                ptr->error = EREAD;
                break;
            }

            if (mode == READ)
            {
                /* copy */

                quickmovb (buf, (u->data + offset), data);
            }
            else
            {
                quickmovb ((u->data + offset), buf, data);
                bio_MARK_MODIFIED ((&bio), u);
            }
        }

        buf += data;
        todo -= data;
        f->pos += data;
    }

    if (mode == WRITE && bytes != todo)
    {
        long write_rc;
        if (c->generation != ~(UQUAD)0)
            c->generation++;
        if (f->pos > c->flen)
        {
            c->flen = f->pos;
            c->info.flen = cpu2le32 (f->pos);
        }
        if (c->info.attr != FA_SYMLINK
            && !(c->info.attr & FA_CHANGED))
        {
            c->info.attr |= FA_CHANGED;
        }
        c->info.time = cpu2le16 (timestamp);
        c->info.date = cpu2le16 (datestamp);
        write_rc = write_cookie(c);
        if (write_rc < 0 && !ptr->error)
            ptr->error = write_rc;

        if (!BIO_WB_CHECK (DI (dev)))
        {
            /* this reduce overkill syncs
             * in writethrough mode
             */
            if (bytes > CLUSTSIZE (dev)
                && f->pos % CLUSTSIZE (dev) == 0)
            {
                bio.sync_drv (DI (dev));
            }
        }
    }

    if (todo == bytes && ptr->error < 0) {
        long rc = ptr->error;
        ptr->error = 0;
        return rc;
    }
    return bytes - todo;
}

/*
 * external
 */

static long _cdecl
fatfs_open (FILEPTR *f)
{
    COOKIE *c = (COOKIE *) f->fc.index;
    FILE *ptr;

    REQUIRE_MEDIA(&f->fc);
    if (c->open && denyshare (c->open, f))
    {
        return EACCES;
    }

    if (c->info.attr & FA_LABEL || ((c->info.attr & FA_DIR) && ((f->flags & O_RWMODE) != O_RDONLY)))
    {
        return EACCES;
    }

    if ((f->flags & O_TRUNC) && (c->flen || c->stcl))
        REQUIRE_WRITABLE(c->dev);

    ptr = kmalloc (sizeof (*ptr));
    if (!ptr)
    {
        FAT_ALERT (("fatfs.c: kmalloc failed in: fatfs_open (%s)", c->name));
        return ENOMEM;
    }

    ptr->mode = f->flags;
    ptr->current = c->stcl;
    ptr->cl = 0;
    ptr->error = 0;

    if ((ptr->mode & O_TRUNC) && (c->flen || c->stcl))
    {
        long r;

        _DIR old_info = c->info;
        c->flen = 0;
        c->info.flen = 0;
        c->info.stcl = c->info.stcl_fat32 = 0;

        r = write_cookie (c);
        if (r)
        {
            c->info = old_info;
            c->flen = le2cpu32(old_info.flen);
            kfree (ptr);
            return r;
        }

        if (c->stcl)
        {
            (void) del_chain (c->stcl, c->dev);
            c->stcl = 0;
        }
        ptr->current = 0;
        if (c->generation != ~(UQUAD)0)
            c->generation++;
        bio_SYNC_DRV ((&bio), DI (c->dev));
    }

    if ((ptr->mode & O_RWMODE) == O_EXEC)
    {
        ptr->mode = (ptr->mode ^ O_EXEC) | O_RDONLY;
    }

    f->pos = 0;
    f->next = c->open;
    c->open = f;
    c->links++;

    f->devinfo = (long) ptr;

    return E_OK;
}

static long _cdecl
fatfs_write (FILEPTR *f, const char *buf, long bytes)
{
    union { const char *cc; char *c; } bufptr; bufptr.cc = buf;

    REQUIRE_MEDIA(&f->fc);
    if ((((FILE *) f->devinfo)->mode & O_RWMODE) == O_RDONLY)
    {
        return EACCES;
    }

    return __FIO (f, bufptr.c, bytes, WRITE);
}

static long _cdecl
fatfs_read (FILEPTR *f, char *buf, long bytes)
{
    COOKIE *c = (COOKIE *) f->fc.index;

    REQUIRE_MEDIA(&f->fc);
    if (c->info.attr & FA_DIR)
        return EISDIR;

    if ((((FILE *) f->devinfo)->mode & O_RWMODE) == O_WRONLY)
    {
        return EACCES;
    }

    return __FIO (f, buf, bytes, READ);
}

static long _cdecl
fatfs_lseek (FILEPTR *f, long where, int whence)
{
    register COOKIE *c = (COOKIE *) f->fc.index;
    register FILE *ptr = (FILE *) f->devinfo;
    long oldfpos;

    REQUIRE_MEDIA(&f->fc);
    switch (whence)
    {
        case SEEK_SET:              break;
        case SEEK_CUR:  where += f->pos;    break;
        case SEEK_END:  where += c->flen;   break;
        default:    return ENOSYS;
    }

    if (where < 0)
    {
        return EBADARG;
    }

    oldfpos = f->pos;
    f->pos = where;

    if (where > c->flen) {
        where = c->flen;
    }

    if (where == 0)
    {
        ptr->cl = 0;
        ptr->current = c->stcl;

        return f->pos;
    }

    {   /* calculate and set the new current cluster and position */

        long current = 0;
        register long cl = where / CLUSTSIZE (c->dev);

        if ((where % CLUSTSIZE (c->dev) == 0) && (where == c->flen))
        {
            /* correct cluster boundary */
            cl--;
        }

        if (cl != ptr->cl)
        {
            if (cl > ptr->cl)
            {
                current = GETCL (ptr->current, c->dev, cl - ptr->cl);
            }
            else
            {
                current = GETCL (c->stcl, c->dev, cl);
            }

            if (current <= 0)
            {
                /* bad clustered or read error */
                ptr->error = current < 0 ? current : EREAD;
                f->pos = oldfpos;

                return EACCES;
            }

            ptr->cl = cl;
            ptr->current = current;
        }
    }

    return f->pos;
}

/*
 * the following function based on 'tos_ioctl' from 'tosfs.c'
 * please notice the right copyright
 */

static long _cdecl
fatfs_datime (FILEPTR *f, ushort *time, int rwflag)
{
    COOKIE *c = (COOKIE *) f->fc.index;

    REQUIRE_MEDIA(&f->fc);
    if (rwflag)
    {
        _DIR saved = c->info;
        long rc;
        /* set the date/time */

        REQUIRE_WRITABLE(c->dev);

        c->info.time = cpu2le16 (time[0]);
        c->info.date = cpu2le16 (time[1]);

        if (VFAT (c->dev))
        {
            c->info.adate = c->info.date;
        }

        rc = write_cookie(c);
        if (rc < 0) {
            c->info = saved;
            return rc;
        }

        if (c->dev == 0 || c->dev == 1)
        {
            bio_SYNC_DRV ((&bio), DI (c->dev));
        }
    }
    else
    {
        /* read the date/time */

        time[0] = le2cpu16 (c->info.time);
        time[1] = le2cpu16 (c->info.date);
    }

    return E_OK;
}

static long _cdecl
fatfs_close (FILEPTR *f, int pid)
{
    COOKIE *c = (COOKIE *) f->fc.index;

    UNUSED(pid);

    if (f->links <= 0)
    {
        register FILEPTR **temp;
        register long flag = 1;

        /* remove the FILEPTR from the linked list */
        temp = &c->open;
        while (*temp)
        {
            if (*temp == f)
            {
                *temp = f->next;
                f->next = NULL;
                flag = 0;
                break;
            }
            temp = &(*temp)->next;
        }

        if (flag)
        {
            FAT_ALERT (("fatfs.c: open FILEPTR removal failed in: fatfs_close (%s)", c->name));
        }

        /* free the extra info */
        kfree ((FILE *) f->devinfo);

        rel_cookie (c);
    }

    return E_OK;
}

/* A directory clone owns a new cursor and pin. The logical position is
 * the SFN slot; the next read begins immediately after that slot. */
static long _cdecl fatfs_clone_dir(DIR *target, const DIR *source)
{
    oDIR *from, *to;
    long rc;

    memcpy(&from, source->fsstuff, sizeof(from));
    rc = fatfs_opendir(target, source->flags);
    if (rc < 0)
        return rc;
    memcpy(&to, target->fsstuff, sizeof(to));
    if (from->real_index >= 0) {
        rc = __seekdir(to, from->real_index);
        if (rc < 0) {
            fatfs_closedir(target);
            return rc;
        }
    }
    __closedir(to);
    target->index = source->index;
    return E_OK;
}

static long _cdecl fatfs_backing_size(const FILEPTR *fp, ULONG *size)
{
    COOKIE *c = (COOKIE *)fp->fc.index;

    REQUIRE_MEDIA(&fp->fc);
    if ((fp->flags & O_RWMODE) == O_WRONLY)
        return EACCES;
    if (c->info.attr & (FA_DIR | FA_LABEL) || c->info.attr == FA_SYMLINK)
        return EOPNOTSUPP;
    if (c->flen > INT32_MAX)
        return ERANGE;
    *size = c->flen;
    return E_OK;
}

static long _cdecl fatfs_read_at(const FILEPTR *fp, ULONG offset, void *buffer, LONG len)
{
    COOKIE *c = (COOKIE *)fp->fc.index;
    FILEPTR positioned = *fp;
    FILE cursor = {0};
    ULONG size;
    long rc = fatfs_backing_size(fp, &size);

    if (rc < 0 || !len || offset >= size)
        return rc;
    positioned.devinfo = (long)&cursor;
    positioned.pos = 0;
    cursor.mode = O_RDONLY;
    cursor.current = c->stcl;
    rc = fatfs_lseek(&positioned, offset, SEEK_SET);
    return rc < 0 ? rc : __FIO(&positioned, buffer, len, READ);
}

static void _cdecl fatfs_backing_key(const FILEPTR *fp, const void **identity, UQUAD *generation)
{
    const COOKIE *c = (const COOKIE *)fp->fc.index;
    *identity = !c->retired && c->generation != ~(UQUAD)0 ? c : NULL;
    *generation = c->generation;
}

static long _cdecl fatfs_component_names(fcookie *parent, fcookie *child, const char *input,
                                         char *canonical, char *alias)
{
    COOKIE *c = (COOKIE *)child->index;
    const char *name;
    (void)parent;
    (void)input;
    REQUIRE_MEDIA(child);
    name = strrchr(c->name, '\\');
    if (!name || strlcpy(canonical, name + 1, VFS_NAME_MAX) >= VFS_NAME_MAX)
        return ERANGE;
    dir2str(c->info.name, alias);
    return E_OK;
}

const struct ptos_xfs_mount *mint_fat_mount(void)
{
    static const struct ptos_xfs_extensions extensions = {
        .version = PTOS_XFS_EXT_VERSION,
        .size = sizeof(extensions),
        .flags = PTOS_XFS_UNSIGNED_DOS_FIELDS | PTOS_XFS_DOS_OPEN_BITS,
        .clone_dir = fatfs_clone_dir,
        .component_names = fatfs_component_names,
        .backing_size = fatfs_backing_size,
        .read_at = fatfs_read_at,
        .backing_key = fatfs_backing_key
    };
    static const struct ptos_xfs_mount mount = { &fatfs_filesys, &extensions };

    fatfs_init();
    return &mount;
}

/* END device driver */
/****************************************************************************/

/****************************************************************************/
