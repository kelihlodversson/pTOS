/*
 * xshutdown.c - GEMDOS Shutdown() (function 0x151)
 *
 * The sequence is the same everywhere: close every open file, write out the
 * disk buffers, switch the floppy motors off, then stop or restart the
 * machine by whatever means it has (the primitives are in bios/shutdown.c and
 * bios/machine/<name>/shutdown.c).  What a platform cannot do it leaves
 * undone, and the sequence ends in the message and a halt.
 *
 * Native scheduling admission/dispatch is closed before cleanup: no process
 * may run again once system-wide file/mapping teardown starts.
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

#include "emutos.h"
#if CONF_WITH_EXT2
#include "ext2_xfs.h"
#endif
#include "fs.h"
#include "process_files.h"
#include "gemerror.h"
#include "biosext.h"
#include "kprint.h"
#include "shutdown.h"
#include "string.h"
#include "ksched.h"
#include "kproc.h"
#include "xfs_namespace.h"

/* set when a Shutdown() has started; a second one is refused */
static BOOL shutting_down;

/*
 * A disk error in xclose() or flush() leaves through longjmp(errbuf), and
 * nothing installed errbuf for this call (osif() does it only for the
 * ordinary calls), so each of them is guarded here and the rest goes on: a
 * file that cannot be closed or a buffer that cannot be written is lost, the
 * others are not.
 */

/* The list stays linked while the iterator holds each owner. A finalizer can
 * retire other owners or open a replacement, so choose the next entry only
 * after the close and stop at the shutdown admission's last incarnation. */
static void close_native_owners(void)
{
    FTAB *owner = fs_owner_first();
    UQUAD ceiling = fs_owner_latest_incarnation();

    while (owner && owner->f_incarnation <= ceiling) {
        FTAB *next;
        LONG remaining = owner->f_use;

        fs_owner_hold(owner);
        for (; remaining > 0 && owner->f_own; remaining--) {
            FS_CLOSE_REPORT report = {0};
            LONG error;

            if ((ULONG)owner->f_use <= owner->f_cleanup_refs + owner->f_staged_refs) {
                FS_CLEANUP_TOKEN token;

                if (!owner->f_cleanup_refs)
                    break;
                token.handle = 0;
                token.incarnation = owner->f_incarnation;
                token.reference = owner->f_cleanup_consumed + 1;
                error = fs_cleanup_retry(&token, &report);
            } else {
                error = fs_owner_close_bounded(owner, &report);
            }
            if (error < 0)
                kprintf("Shutdown: native file close error %ld (ownership %u)\n",
                        (long)error, (unsigned)report.disposition);
            if (report.disposition != FS_CLOSE_CONSUMED)
                break;
        }
        next = fs_owner_next(owner);
        fs_owner_put(owner);
        owner = next;
    }
}

/* close every file that is open, whoever owns it */
static void close_files(void)
{
    volatile int i;
    volatile LONG k;

    kproc_files_shutdown();
    close_native_owners();
    for (i=0;i<OPNFILES;i++) {
        UQUAD incarnation=sft[i].f_incarnation;
        /* Bound work to references owned at admission, never a callback's
         * replacement incarnation or an unbounded stream of new aliases. */
        for (k=sft[i].f_use;k>0 && sft[i].f_own &&
             sft[i].f_incarnation==incarnation;k--) {
            FS_CLOSE_REPORT result={0};
            LONG error;
            if (sft[i].f_cleanup_refs && (ULONG)sft[i].f_use==sft[i].f_cleanup_refs+sft[i].f_staged_refs) {
                FS_CLEANUP_TOKEN token;
                token.handle=i+NUMSTD; token.incarnation=incarnation;
                token.reference=sft[i].f_cleanup_consumed+1;
                error=fs_cleanup_retry(&token,&result);
            } else error=fs_close_bounded(i+NUMSTD,FALSE,&result);
            if (error<0)
                kprintf("Shutdown: file %d close error %ld (ownership %u)\n",
                        (int)(i+NUMSTD),(long)error,(unsigned)result.disposition);
            if (result.disposition!=FS_CLOSE_CONSUMED) break;
        }
    }
}

long xshutdown(LONG mode)
{
    if (mode < SHUT_POWER || mode > SHUT_HALT)
        return ERANGE;
    if (shutting_down)
        return EACCDN;       /* already on its way */
    shutting_down = TRUE;
    ksched_shutdown_begin();

    /* every open file of every process, then the buffers */
    close_files();
#if CONF_WITH_MMAP
    kproc_shutdown_file_mappings();
#endif
    xfs_shutdown_cwds();
    (void)DISK_CALL((ofd_reap(), E_OK));
    {
        LONG rc = fs_sync();
#if CONF_WITH_EXT2
        if (!rc)
            rc = ext2_shutdown();
#endif
        if (rc < 0)
            kprintf("Shutdown: filesystem writeback error %ld\n", (long)rc);
    }
    flop_shutdown();

    switch (mode)
    {
    case SHUT_POWER:
        machine_poweroff();
        break;
    case SHUT_BOOT:
        machine_reset(FALSE);
        break;
    case SHUT_COLD:
        machine_reset(TRUE);
        break;
    default:
        break;
    }

    /* SHUT_HALT, or a machine that could not do what was asked */
    cprintf("\033E\r\n  It is now safe to turn off your computer.\r\n");
    kprintf("Shutdown: halted\n");
    halt();
}
