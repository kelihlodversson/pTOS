/* MiNT Sync/Fsync and orderly shutdown share the same writeback path.
 * GPL version 2 or later. See doc/license.txt for details. */
#include "emutos.h"
#include "fs.h"
#include "gemerror.h"
#include "shutdown.h"
#include "string.h"
#if CONF_WITH_XFS_BIO
#include "xfs_bio_disk.h"
#endif

/* Classic flush() temporarily invalidates its BCB during disk I/O. Keep
 * the complete sector (including a failed FAT mirror) available for retry
 * on the same medium. Media change must never replay it to a new disk. */
static LONG sync_buffer(BCB *b)
{
    WORD drive = b->b_bufdrv;
    FS_ERROR_SCOPE outer;
    LONG rc;

    fs_error_scope_save(outer);
    if (setjmp(errbuf)) {
        rc = errcode;
        if (rc != E_CHNG)
            b->b_bufdrv = drive;
    } else {
        flush(b);
        rc = E_OK;
    }
    fs_error_scope_restore(outer);
    if (rc == E_CHNG)
        (void)fs_media_changed(drive);
    return rc;
}

static LONG sync_buffers(void)
{
    LONG first = E_OK;
    WORD i;

    for (i = BI_FAT; i <= BI_DATA; i++) {
        BCB *b;
        for (b = bufl[i]; b; b = b->b_link) {
            if (b->b_bufdrv >= 0 && b->b_dirty) {
                LONG rc = sync_buffer(b);
                if (first == E_OK && rc < 0)
                    first = rc;
            }
        }
    }
    return first;
}

LONG fs_sync(void)
{
    static BOOL active;
    LONG first;
    WORD i;
#if CONF_WITH_XFS
    LONG rc;
#endif

    if (active)
        return EACCDN;
    active = TRUE;
    first = sync_buffers();
    /* Drain old sectors before collecting another directory entry, so
     * an eviction cannot overwrite a sector whose writeback just failed. */
    for (i = 0; first == E_OK && i < OPNFILES; i++) {
        OFD *fd = sft[i].f_ofd;
        if (sft[i].f_own && !sft[i].f_bios && fd &&
            (fd->o_dfd->o_flag & (O_DIRTY | O_UNLINKED | O_MEDIA_LOST | O_CLOSING)) == O_DIRTY) {
            first = fs_sync_ofd(fd);
            if (first == E_OK)
                first = sync_buffers();
        }
    }
#if CONF_WITH_XFS
    rc = xfs_sync_providers();
    if (first == E_OK && rc < 0)
        first = rc;
#endif
#if CONF_WITH_XFS_BIO
    rc = xfs_bio_sync_all();
    if (first == E_OK && rc < 0)
        first = rc;
#endif
    active = FALSE;
    return first;
}
