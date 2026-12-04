/* MiNT volume label admission precedes file or directory lookup. GPL-2.0-or-later. */
#ifndef BDOS_VOLUME_LABEL_H
#define BDOS_VOLUME_LABEL_H

#include "gemerror.h"
#include "xfs_namespace.h"

static inline LONG directory_volume_label(char *path, char *label, WORD size,
                                          BOOL write, BOOL secure, UWORD euid)
{
    if (write && secure && euid)
        return EACCDN;
    return xfs_do_label(path, label, size, write);
}

#endif
