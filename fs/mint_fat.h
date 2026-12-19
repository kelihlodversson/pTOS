/* FreeMiNT FAT filesystem. GPL-2.0-or-later. */
#ifndef MINT_FAT_H
#define MINT_FAT_H
#include "ptos_xfs.h"
#include "fs_defaults.h"

struct ptos_xfs_mount;
const struct ptos_xfs_mount *mint_fat_mount(void);
void mint_fat_configure(const PTOS_FS_DEFAULTS *defaults);
#if CONF_WITH_PT_LOGIN
void mint_fat_protect_boot_volume(WORD drive);
#endif
LONG mint_fat_check(const fcookie *cookie);
void mint_fat_retire(WORD drive);
void mint_fat_reclaim(void);
LONG mint_fat_sync_all(void);
extern FILESYS fatfs_filesys;
void fatfs_init(void);

#endif
