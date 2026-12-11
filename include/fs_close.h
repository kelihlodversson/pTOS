/* Kernel file-reference close and residual ownership; no public syscall ABI. */
#ifndef FS_CLOSE_H
#define FS_CLOSE_H
#include "portab.h"
#if CONF_WITH_USER_ASPACE
#define FS_CLOSE_RETAINED 0
#define FS_CLOSE_CONSUMED 1
#define FS_CLOSE_TRANSFERRED 2
#define FS_CLOSE_NOT_OWNED 3
#define FS_CLEANUP_PENDING 1
#define FS_CLEANUP_COMPLETE 2
#define FS_CLEANUP_INVALIDATED 3

/* Native cleanup tickets look up an incarnation in the live owner list.
 * Nonzero handles identify classic slots, whose metadata survives a close. */
typedef struct { UQUAD incarnation, reference; WORD handle; } FS_CLEANUP_TOKEN;
struct file_owner;
struct kproc;
/* Trusted MOVE-ONLY live owner, not a user capability or residual ticket.
 * Initialize to zero. Never copy an owned record; storage must survive cleanup. */
typedef struct {
    UQUAD incarnation;
    struct file_owner *owner;
    BOOL owned, closing;
} FS_FILE_REFERENCE;
#define FS_FILE_REFERENCE_INIT { 0, NULL, FALSE, FALSE }
LONG fs_reference_acquire(struct kproc *source, LONG descriptor,
                          UQUAD expected_incarnation, FS_FILE_REFERENCE *out);
#if CONF_WITH_PROCESS_FILES
/* Descriptor-owner publication and unpublication, outside backend callbacks.
 * They reclassify an already-owned exact reference; f_use never changes. */
LONG fs_reference_acquire_boot(struct _pd *,WORD,UQUAD,FS_FILE_REFERENCE *);
LONG fs_reference_copy_staged(const FS_FILE_REFERENCE *, FS_FILE_REFERENCE *);
BOOL fs_reference_publishable(const FS_FILE_REFERENCE *);
void fs_reference_publish(FS_FILE_REFERENCE *);
LONG fs_reference_unpublish(struct file_owner *, UQUAD incarnation, FS_FILE_REFERENCE *);
#endif

typedef struct {
    LONG error, last_error;
    UWORD disposition;
    BOOL disk_error;
    int drive;
    LONG rw;
    FS_CLEANUP_TOKEN token;
    /* The first hard disk error of a bounded close sequence: later attempts
     * may fail on another drive, but the original failure is what a caller
     * with a DISK_ERROR record must rethrow after its cleanup. */
    BOOL first_disk_error;
    int first_drive;
    LONG first_rw;
} FS_CLOSE_REPORT;
#if CONF_WITH_PROCESS_FILES
LONG fs_reference_dispose(FS_FILE_REFERENCE *,FS_CLOSE_REPORT *);
#endif
typedef struct {
    FS_CLEANUP_TOKEN token;
    ULONG references; /* 0/1 for this transfer, never a reusable batch right */
    ULONG pending_references; /* aggregate pending count for the incarnation */
    LONG first_error, last_error;
    UWORD state;
} FS_CLEANUP_STATUS;
/* Caller owns one live reference. A failure consumes it only if reported;
 * disposal may transfer a retained reference to kernel SFT ownership. All
 * callbacks/I/O run outside caller leaf/IRQ/GUI exclusion. No scheduler queue. */
LONG fs_close_bounded(WORD handle, BOOL dispose, FS_CLOSE_REPORT *report);
LONG fs_close_once(WORD handle, BOOL cleanup, FS_CLOSE_REPORT *report);
/* RETAINED leaves owned set; CONSUMED/TRANSFERRED clear it even on error.
 * Revoked/stale incarnations clear ownership without touching replacement. */
LONG fs_reference_close(FS_FILE_REFERENCE *reference, BOOL dispose, FS_CLOSE_REPORT *report);
LONG fs_cleanup_snapshot(const FS_CLEANUP_TOKEN *token, FS_CLEANUP_STATUS *out);
LONG fs_cleanup_retry(const FS_CLEANUP_TOKEN *token, FS_CLOSE_REPORT *report);
/* Slot allocation/invalidation and access checks; no allocation or callbacks. */
BOOL fs_sft_claim(int slot);
BOOL fs_sft_accessible(int slot);
BOOL fs_sft_busy(int slot);
void fs_sft_invalidated(int slot);
#if CONF_WITH_X86_64_MEMTEST
void fs_close_test_exhaust(WORD handle);
void fs_close_test_exhaust_owner(const struct file_owner *owner);
#endif
long fs_close_backend(struct file_owner *, volatile BOOL *consumed);
#endif
#endif
