/*
 * fatfs.h - GEMDOS-shaped entry points into the built-in FAT driver
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 *
 * Called from bdos/'s thin GEMDOS shims when CONF_WITH_XFS is
 * off (the majority case): there is then exactly one filesystem, so the
 * shims call the compiled-in FAT implementation directly instead of
 * going through fs/xfs_namespace.c.  When the option is on the shims call the
 * xfs_do_*() helpers (fs/xfs_namespace.h) instead and none of these are used.
 */

#ifndef FATFS_H
#define FATFS_H

#include "portab.h"
#include "directory.h"

#if !CONF_WITH_XFS
LONG fat_dir_open(char *path, WORD flags);
LONG fat_dir_read(LONG handle, WORD capacity, DIR_EMIT_ENTRY emit, void *data, BOOL extended);
LONG fat_dir_rewind(LONG handle);
LONG fat_dir_close(LONG handle);
void fat_dir_exit(PD *owner);
void fat_dir_media_change(WORD drive);
#endif

LONG fat_volume_path(char *path, WORD which, char *label, WORD size, BOOL write);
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

#if CONF_WITH_XFS
#include "xfs_namespace.h"
struct _dnd;
const struct ptos_xfs_mount *fat_xfs_backend(void);
void fat_xfs_retire_media(WORD drive);
#endif

#endif /* FATFS_H */
