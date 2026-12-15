/* Volatile GEMDOS files. GPL-2.0-or-later. */
#ifndef PTOS_RAM_XFS_H
#define PTOS_RAM_XFS_H

#include "fs_defaults.h"

#define GEMDOS_FTRUNCATE        0x4604
#define GEMDOS_FRAMFS_GETCACHE  0x46a0
#define GEMDOS_FRAMFS_SETCACHE  0x46a1
#define GEMDOS_RAMFS_CACHE     0x00000001L

/* Both controls take a pointer to a signed 32-bit value. GETCACHE returns
 * zero or GEMDOS_RAMFS_CACHE. SETCACHE accepts the same values. */

void ram_xfs_init(void);
void ram_xfs_configure(const PTOS_FS_DEFAULTS *defaults);

#if CONF_WITH_CDIS_SURFACES
struct xfs_file;
/* Initialize an allocated description with an unnamed, fixed-length file.
 * Success returns its generation. Final close releases the description. */
LONG ram_xfs_init_fixed(struct xfs_file *file, ULONG length, const void *type);
ULONG ram_xfs_collect_changes(struct xfs_file *file);
ULONG ram_xfs_content_revision(struct xfs_file *file);
BOOL ram_xfs_fixed_type(const struct xfs_file *file, const void *type);
#endif

#endif
