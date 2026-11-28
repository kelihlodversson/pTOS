/* GPL version 2 or later. See doc/license.txt. */
#ifndef XFS_DISK_H
#define XFS_DISK_H

/* Disk-error guards are synchronous and retain no caller pointers. Helpers
 * catch in their own frame, returning explicit failure metadata so caller
 * locals never cross a setjmp boundary. The owner then releases temporary
 * cookies before rethrowing into the original GEMDOS/DISK_CALL continuation.
 * Directory release must consume on normal return and must not unwind. */
typedef struct { BOOL raised; long code, rw; int drive; } XFS_DISK_FAILURE;
#define XFS_TRY(call, failure) \
__extension__ ({ \
    LONG _xfs_result; \
    FS_ERROR_SCOPE _xfs_outer; \
    fs_error_scope_save(_xfs_outer); \
    (failure)->raised = FALSE; \
    if (setjmp(errbuf)) { \
        (failure)->raised = TRUE; \
        (failure)->code = errcode; (failure)->rw = rwerr; \
        (failure)->drive = errdrv; _xfs_result = errcode; \
    } else { \
        _xfs_result = (call); \
    } \
    fs_error_scope_restore(_xfs_outer); \
    _xfs_result; \
})
#define XFS_GUARD(call, cleanup) \
__extension__ ({ \
    XFS_DISK_FAILURE _xfs_failure; \
    LONG _xfs_result = (call); \
    if (_xfs_failure.raised) { \
        cleanup; \
        errcode = _xfs_failure.code; rwerr = _xfs_failure.rw; \
        errdrv = _xfs_failure.drive; longjmp(errbuf, 1); \
    } \
    _xfs_result; \
})

#endif
