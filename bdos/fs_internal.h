/*
 * fs_internal.h - FAT internals exposed for fs/fatfs.c
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 *
 * Everything declared here was 'static' in bdos/fsdir.c until the
 * pluggable filesystem layer (fs/fatfs.c) needed to call it directly.
 * Not part of bdos/fs.h's regular public API - only fatfs.c should
 * include this.
 */

#ifndef FS_INTERNAL_H
#define FS_INTERNAL_H

#include "fs.h"

long ixsfirst_to(char *,WORD,DTAINFO *output,DTAINFO *owner);

/* Format a NUL-terminated Dgetpath path, or check its size if buf is NULL. */
BOOL dopath(DND *p, char *buf, int size);

/* One directory-search step, given caller-owned search state 'dt'
 * (as primed by the already-extern ixsfirst()).  Returns a pointer to
 * the matching FCB still inside the live directory-buffer cache (not a
 * copy - the same convention ixsfirst()/scan() use), or NULL at
 * end-of-directory.  Updates *dt in place to resume from the next call.
 */
FCB *ixsnext(DTAINFO *dt);

/* Copy the found entry's attribute/time/date/length/name from FCB 'f'
 * into the public fields of DTA info area 'dt' - the same conversion
 * xsnext() itself applies after a successful ixsnext(), needed here
 * because fatfs.c's readdir() drives ixsfirst()/ixsnext() with its
 * own private DTAINFO buffers rather than the caller's DTA.
 */
void makbuf(FCB *f, DTAINFO *dt);

#endif /* FS_INTERNAL_H */
