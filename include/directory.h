/* MiNT directory calls. GPL-2.0-or-later. */
#ifndef PTOS_DIRECTORY_H
#define PTOS_DIRECTORY_H

#include "portab.h"

#define GEMDOS_DPATHCONF  0x124
#define GEMDOS_DOPENDIR   0x128
#define GEMDOS_DREADDIR   0x129
#define GEMDOS_DREWINDDIR 0x12a
#define GEMDOS_DCLOSEDIR  0x12b
#define GEMDOS_DXREADDIR  0x142
#define GEMDOS_DREADLABEL 0x152
#define GEMDOS_DWRITELABEL 0x153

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

struct xattr;
typedef LONG (*DIR_EMIT_ENTRY)(void *, const char *, WORD, const struct xattr *, LONG);

void directory_visit_files(char *folder, void (*visit)(const char *, const char *));
LONG kdos_opendir(const char *path, WORD flags);
LONG kdos_closedir(LONG handle);
LONG kdos_read_short(LONG handle, char *name);
LONG kdos_readlabel(const char *path, char *label, WORD size);
long directory_call(WORD fn, const void *frame);
#endif
