/* XFS device namespace. GPL-2.0-or-later. */
#ifndef PTOS_DEVFS_H
#define PTOS_DEVFS_H

void devfs_init(void);
const char *devfs_legacy_path(const char *path);

#endif
