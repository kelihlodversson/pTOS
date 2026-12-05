/* Junctions between the volume directory and their XFS roots. */
#ifndef PTOS_VOLUMEFS_INTERNAL_H
#define PTOS_VOLUMEFS_INTERNAL_H

#include "volumefs.h"
#include "xfs.h"

#define VOLUMEFS_RAM (BLKDEVNUM + 1)
#define VOLUMEFS_NAME_BYTES 64

const struct ptos_xfs_mount *volumefs_mount(void);
LONG volumefs_find(const char *name, char *canonical, UWORD *volume, ULONG *generation);
void volumefs_short_name(UWORD volume, const char *label, char alias[13]);
LONG volumefs_ram_root(XFS_DIRREF *dir);
LONG xfs_drive_label(WORD drive, char *label, WORD capacity, ULONG *generation);

#endif
