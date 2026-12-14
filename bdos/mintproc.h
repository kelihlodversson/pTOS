/*
 * mintproc.h - the MiNT process calls (bdos/mintproc.c)
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

#ifndef MINTPROC_H
#define MINTPROC_H

#include "portab.h"

#define GEMDOS_SYIELD       0x0ff
#define GEMDOS_PWAIT        0x109
#define GEMDOS_PVFORK       0x113
#define GEMDOS_PFORK        0x11b
#define GEMDOS_PWAIT3       0x11c
#define GEMDOS_PWAITPID     0x13a
#define GEMDOS_PGETPID      0x10b
#define GEMDOS_PGETPPID     0x10c
#define GEMDOS_PGETUID      0x10f
#define GEMDOS_PSETUID      0x110
#define GEMDOS_PGETGID      0x114
#define GEMDOS_PSETGID      0x115
#define GEMDOS_PRUSAGE      0x11e
#define GEMDOS_PUMASK       0x133
#define GEMDOS_PGETEUID     0x138
#define GEMDOS_PGETEGID     0x139
#define GEMDOS_DGETCWD      0x13b
#define GEMDOS_PSETEUID     0x143
#define GEMDOS_PSETEGID     0x144
#define GEMDOS_PGETAUID     0x145
#define GEMDOS_PSETAUID     0x146
#define GEMDOS_PGETGROUPS   0x147
#define GEMDOS_PSETGROUPS   0x148
#define GEMDOS_PSETREUID    0x14e
#define GEMDOS_PSETREGID    0x14f
#define GEMDOS_PGETPRIORITY 0x158
#define GEMDOS_PSETPRIORITY 0x159

/* pTOS has no configurable MiNT secure level. */
#define MINT_SECURE_MODE FALSE

/* the call fn (pw the arguments after its number, in the layout of the ABI), if it is one of these: *handled is
 * TRUE and the result returned; else *handled is FALSE */
long mintproc_call(long fn, const void *pw, BOOL *handled);

#endif /* MINTPROC_H */
