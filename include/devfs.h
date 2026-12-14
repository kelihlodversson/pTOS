/* XFS device namespace. GPL-2.0-or-later. */
#ifndef PTOS_DEVFS_H
#define PTOS_DEVFS_H

#include "portab.h"

struct xfs_file;
void devfs_init(void);
WORD devfs_bios_handle(const struct xfs_file *file);

#endif
