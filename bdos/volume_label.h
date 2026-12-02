/* MiNT volume label admission precedes file or directory lookup. GPL-2.0-or-later. */
#ifndef BDOS_VOLUME_LABEL_H
#define BDOS_VOLUME_LABEL_H

#include "gemerror.h"
#if CONF_WITH_XFS
#include "xfs_namespace.h"
#else
#include "fatfs.h"
#endif

static inline LONG directory_volume_label(char *path, char *label, WORD size,
                                          BOOL write, BOOL secure, UWORD euid)
{
    if (write && secure && euid)
        return EACCDN;
#if CONF_WITH_XFS
    return xfs_do_label(path, label, size, write);
#else
    return fat_volume_path(path, 0, label, size, write);
#endif
}

#endif
