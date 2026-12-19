/* Common MiNT deny-share checks for open descriptions. GPL-2.0-or-later. */
#ifndef XFS_SHARE_H
#define XFS_SHARE_H

#include "ptos_xfs.h"

static inline BOOL xfs_share_conflict(UWORD share, UWORD access)
{
    if (access == 3)
        access = 0; /* MiNT O_EXEC has read access. */
    return share == 0x10 || (share == 0x20 && access != 0) ||
           (share == 0x30 && access != 1);
}

static inline BOOL xfs_deny_share(const FILEPTR *opens, const FILEPTR *file)
{
    for (; opens; opens = opens->next)
        if (xfs_share_conflict(opens->flags & 0x70,file->flags & 3) ||
            xfs_share_conflict(file->flags & 0x70,opens->flags & 3))
            return TRUE;
    return FALSE;
}

#endif
