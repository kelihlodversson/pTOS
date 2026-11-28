/*
 * fatfs.h - GEMDOS-shaped entry points into the built-in FAT driver
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 *
 * Called from bdos/'s thin GEMDOS shims when CONF_WITH_PLUGGABLE_FS is
 * off (the majority case): there is then exactly one filesystem, so the
 * shims call the compiled-in FAT implementation directly instead of
 * going through fs/pfs.c.  When the option is on the shims call the
 * pfs_do_*() helpers (fs/pfs.h) instead and none of these are used.
 */

#ifndef FATFS_H
#define FATFS_H

#include "portab.h"

LONG fat_open_path(char *name, int mod);
LONG fat_creat_path(char *name, char attr);
LONG fat_unlink_path(char *name);
LONG fat_getfree_path(LONG *buf, int drv);
LONG fat_mkdir_path(char *s);
LONG fat_rmdir_path(char *p);
LONG fat_chmod_path(char *p, int wrt, char mod);
LONG fat_chdir_path(char *p);
#if CONF_WITH_CUIS || CONF_WITH_MULTITHREADING
LONG fat_set_process_directory(char *path, PD *process);
#endif
LONG fat_getdir_path(char *buf, int drv);
LONG fat_sfirst_path_to(char *,WORD,DTAINFO *address,DTAINFO *output);
LONG fat_sfirst_path_at(char *name, WORD att, DTAINFO *dt);
LONG fat_snext_path_at(DTAINFO *dt);
LONG fat_rename_path(char *p1, char *p2);

#if CONF_WITH_FAT_XFS
struct pfs_ops;
struct pfs_cookie;
struct _dnd;
struct pfs_ops *fat_xfs_backend(void);
struct _dnd *fat_xfs_cookie_directory(const struct pfs_cookie *);
#endif

#endif /* FATFS_H */
