/* Volatile GEMDOS files. GPL-2.0-or-later. */
#ifndef PTOS_RAM_XFS_H
#define PTOS_RAM_XFS_H

#define GEMDOS_FTRUNCATE 0x4604

void ram_xfs_init(void);
struct ptos_xfs_mount;
const struct ptos_xfs_mount *ram_xfs_mount(void);

#endif
