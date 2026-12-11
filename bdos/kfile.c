/*
 * kfile.c - GEMDOS file calls for kernel code
 *
 * Copyright (C) 2026 The pTOS development team.
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

/*
 * Kernel code that runs in supervisor mode / ring 0 already (the VDI
 * reading font files for the scalable fonts) calls the GEMDOS file
 * functions directly, not through a trap and osif().  The handles and the
 * files are still those of the current process, as with a trap.
 *
 * The functions need no translation of their arguments: osif() only
 * redirects the standard handles 0 to 5, and a file the kernel opens gets
 * a handle above them.  What osif() does that they must do too is catch
 * the longjmp() the file system makes on a disk error (DISK_CALL(), in
 * fs.h); they return the error code instead.
 *
 * On x86-64 they are also what Fopen() & co. are in kernel code
 * (include/bdosbind.h, CONF_WITH_KCALL).
 */

#include "emutos.h"
#include "string.h"
#include "fs.h"
#include "gemerror.h"
#if CONF_WITH_PROCESS_FILES
#include "process_files.h"
#endif
#include "bdosstub.h"

long kdos_fopen(long name, long mode)
{
    return DISK_CALL(xopen_bounded((const char *)name, (WORD)mode, INT32_MAX));
}

/*
 * A disk error while xclose() flushes the buffers (of any drive, not only
 * the file's) longjmp()s out before the handle is released.  By then the
 * file is off its directory's list, and the failing drive's buffers have
 * been dropped, so closing again finds no more to do than release the
 * handle (or is interrupted by another drive's buffers, and is tried
 * again). MMU kernels use an explicit consumed/retained outcome: a normal
 * FAT close error can also retain the reference, whereas a XFS close error
 * can consume it. The first error is returned even if a later attempt frees
 * the reference. This wrapper never transfers caller ownership. Classic
 * kernels keep their historical bounded interrupted-close behavior (only an
 * interrupted close is repeated: one that returned, even with an error, has
 * given up its reference already).
 * A caller providing an error record also retains the original failing
 * drive/error (the first hard error, on every kernel) for rethrowing after
 * its other resources have been released.
 */
long kdos_fclose_error(long h, DISK_ERROR *error)
{
#if CONF_WITH_USER_ASPACE
    FS_CLOSE_REPORT report;
    long result;

    if (h < INT32_MIN || h > INT32_MAX)
        return EIHNDL;
    memset(&report, 0, sizeof(report));
#if CONF_WITH_PROCESS_FILES
    if (h>=0 && process_files_managed(run)) result=process_files_close(run,(PROCESS_FD)h,FALSE,&report);
    else
#endif
    {
        if (h < INT16_MIN || h > INT16_MAX)
            return EIHNDL;
        result=fs_close_bounded((WORD)h,FALSE,&report);
    }
    if (error && !error->code && report.first_disk_error)
    {
        error->code = report.error;
        error->drive = report.first_drive;
        error->rw = report.first_rw;
    }
    return result;
#else
    long rc = 0, r;
    volatile BOOL returned;
    int tries;

    for (tries = 0; tries <= BLKDEVNUM; tries++)
    {
        returned = FALSE;
        r = DISK_CALL_ERROR(__extension__ ({
            long closed = xclose((WORD)h);
            returned = TRUE;
            closed;
        }), error);
        if (!tries)
            rc = r;
        if (returned)
            break;
    }

    return rc;
#endif
}

long kdos_fclose(long h)
{
    return kdos_fclose_error(h, NULL);
}

long kdos_fread(long h, long count, long buf)
{
    if (h < INT32_MIN || h > INT32_MAX)
        return EIHNDL;
    return DISK_CALL(xread_fd((PROCESS_FD)h, count, (void *)buf));
}

long kdos_fseek(long offset, long h, long mode)
{
    if (h < INT32_MIN || h > INT32_MAX)
        return EIHNDL;
    return DISK_CALL(xlseek_fd((LONG)offset, (PROCESS_FD)h, (WORD)mode));
}
