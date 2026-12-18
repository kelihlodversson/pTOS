/* XFS device namespace. GPL-2.0-or-later. */
#ifndef PTOS_DEVFS_H
#define PTOS_DEVFS_H

#include "portab.h"

struct xfs_file;
struct fcookie;
void devfs_init(void);
WORD devfs_bios_handle(const struct xfs_file *file);
BOOL devfs_is_legacy_character(const struct fcookie *cookie);
BOOL devfs_is_keyboard(const struct fcookie *cookie);

#endif
