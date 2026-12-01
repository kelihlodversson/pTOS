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

struct xattr;
typedef LONG (*DIR_EMIT_ENTRY)(void *, const char *, WORD, const struct xattr *, LONG);

void directory_visit_files(char *folder, void (*visit)(const char *, const char *));
long directory_call(WORD fn, const void *frame);
#endif
