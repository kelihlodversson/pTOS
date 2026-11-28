/* GPL version 2 or later. See doc/license.txt. */
#ifndef PFS_DISK_H
#define PFS_DISK_H

/* Disk-error guards are synchronous and retain no caller pointers. Helpers
 * catch in their own frame, returning explicit failure metadata so caller
 * locals never cross a setjmp boundary. The owner then releases temporary
 * cookies before rethrowing into the original GEMDOS/DISK_CALL continuation.
 * Directory release must consume on normal return and must not unwind. */
typedef struct { BOOL raised; long code, rw; int drive; } PFS_DISK_FAILURE;
#define PFS_TRY(call, failure) \
__extension__ ({ \
    LONG _pfs_result; \
    FS_ERROR_SCOPE _pfs_outer; \
    fs_error_scope_save(_pfs_outer); \
    (failure)->raised = FALSE; \
    if (setjmp(errbuf)) { \
        (failure)->raised = TRUE; \
        (failure)->code = errcode; (failure)->rw = rwerr; \
        (failure)->drive = errdrv; _pfs_result = errcode; \
    } else { \
        _pfs_result = (call); \
    } \
    fs_error_scope_restore(_pfs_outer); \
    _pfs_result; \
})
#define PFS_GUARD(call, cleanup) \
__extension__ ({ \
    PFS_DISK_FAILURE _pfs_failure; \
    LONG _pfs_result = (call); \
    if (_pfs_failure.raised) { \
        cleanup; \
        errcode = _pfs_failure.code; rwerr = _pfs_failure.rw; \
        errdrv = _pfs_failure.drive; longjmp(errbuf, 1); \
    } \
    _pfs_result; \
})

#endif
