/* MiNT directory calls. GPL-2.0-or-later. */
#ifndef PTOS_DIRECTORY_H
#define PTOS_DIRECTORY_H

#include "portab.h"

#define GEMDOS_DFREE      0x36
#define GEMDOS_DGETPATH   0x47
#define GEMDOS_DGETPATH_CAPACITY 128

#define GEMDOS_DPATHCONF  0x124
#define GEMDOS_DOPENDIR   0x128
#define GEMDOS_DREADDIR   0x129
#define GEMDOS_DREWINDDIR 0x12a
#define GEMDOS_DCLOSEDIR  0x12b
#define GEMDOS_DCNTL      0x130
#define GEMDOS_FCHOWN     0x131
#define GEMDOS_FCHMOD     0x132
#define GEMDOS_DXREADDIR  0x142
#define GEMDOS_DREADLABEL 0x152
#define GEMDOS_DWRITELABEL 0x153

#define GEMDOS_FS_INFO 0xf100
#define GEMDOS_FS_RAMFS 0x00040000UL

typedef struct {
    char name[32];
    ULONG version, type;
    char type_name[32];
} GEMDOS_FS_INFORMATION;
typedef char GEMDOS_FS_INFORMATION_SIZE[(sizeof(GEMDOS_FS_INFORMATION) == 72) ? 1 : -1];

/* The target compiler supplies the caller's alignment, while LONG always
 * occupies four bytes even inside the LP64 x32 kernel. */
typedef struct {
    UWORD mode;
    LONG index;
    UWORD dev, rdev, nlink, uid, gid;
    LONG size, blksize, nblocks;
    UWORD mtime, mdate, atime, adate, ctime, cdate;
    WORD attr, reserved2;
    LONG reserved3[2];
} GEMDOS_XATTR;

typedef LONG (*DIR_EMIT_ENTRY)(void *, const UBYTE *record, LONG bytes);

void directory_visit_files(char *folder, void (*visit)(const char *, const char *));
LONG kdos_opendir(const char *path, WORD flags);
LONG kdos_closedir(LONG handle);
LONG kdos_read_short(LONG handle, char *name);
LONG kdos_readlabel(const char *path, char *label, WORD size);
LONG gemdos_stat64(WORD, const void *);
LONG gemdos_symlink_call(WORD, const void *);
long directory_call(WORD fn, const void *frame);
#if defined(CONF_WITH_MMAP) && CONF_WITH_MMAP
long directory_legacy_query(WORD fn, const void *frame);
#endif
#endif
