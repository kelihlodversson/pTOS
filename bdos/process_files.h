/* Canonical PROCESS descriptor owner. No user ABI and no fork-only table. */
#ifndef PROCESS_FILES_H
#define PROCESS_FILES_H
#include "fs.h"
struct kproc;
LONG xfs_fork_directory(const FS_HANDLE *, struct kproc *, FS_FILE_REFERENCE *);
typedef struct kproc_file_snapshot KPROC_FILE_SNAPSHOT;
struct process_file_page;
typedef struct {
    UQUAD generation, incarnation;
    FTAB *file;
    WORD bios;
    UBYTE state, fd_flags;
} PROCESS_FILE_BINDING;
typedef struct {
    struct kproc *owner; /* borrowed: this table is embedded in that identity */
    UQUAD number, epoch, snapshot;
    KPROC_FILE_SNAPSHOT *preparation; /* borrowed from this exact snapshot ticket */
    ULONG operations;
    BOOL retiring, exhausted, search_busy;
    SBYTE *standard; /* this KPROC's own UFT mirror, cleared at retirement */
    PROCESS_FILE_BINDING console_binding;
    PROCESS_FILE_BINDING standard_binding[NUMSTD];
    struct process_file_page **pages;
    ULONG page_count, page_capacity;
    PROCESS_FD first_free;
} PROCESS_FILES;
/* Operation-owned exact binding; never a new descriptor or a raw close right.
 * No descriptor mutation admission is held during backend work. */
typedef struct {
    PROCESS_FILES *table;
    struct kproc *owner; /* retained across filesystem callbacks */
    UQUAD empty_generation;
    PROCESS_FD descriptor;
    FS_FILE_REFERENCE reference;
    BOOL active;
} PROCESS_FILE_CLOSE;
#define PROCESS_FILE_CLOSE_INIT { NULL, NULL, 0, 0, FS_FILE_REFERENCE_INIT, FALSE }
/* Shared admission for descriptor and search-state operations. Identity
 * retention keeps this embedded table valid across retirement callbacks. */
typedef struct {
    PROCESS_FILES *table;
    struct kproc *owner;
    BOOL search;
} PROCESS_FILE_OPERATION;
#define PROCESS_FILE_OPERATION_INIT { NULL, NULL, FALSE }
LONG process_files_operation_begin(PD *,PROCESS_FILE_OPERATION *);
LONG process_files_search_begin(PD *,PROCESS_FILE_OPERATION *);
void process_files_operation_end(PROCESS_FILE_OPERATION *);
void process_files_invalidate_epoch(PROCESS_FILES *);
#define PROCESS_FILES_STANDARD    1U /* descriptors 0..NUMSTD-1 only */
#define PROCESS_FILES_ALL         2U /* every inheritable descriptor, including close-on-exec (clone) */
#define PROCESS_FILES_EXEC        3U /* descriptors surviving exec (Pexec) */
#define PROCESS_FILES_LAUNCH      4U /* descriptors surviving both fork and exec (Pclone) */
/* Prepare an unpublished table, then import live bindings under the owner
 * lock. A discarded import owns storage only and must be freed unlocked. */
BOOL process_files_prepare(PROCESS_FILES *, PD *);
BOOL process_files_init(PROCESS_FILES *,struct kproc *,SBYTE *standard);
void process_files_discard_unpublished(PROCESS_FILES *);
/* KPROC-owned accessors: no numeric PID/PD reincarnation grants authority. */
PROCESS_FILES *kproc_files(PD *pd);
PROCESS_FILES *kproc_ref_files(struct kproc *owner);
BOOL process_files_managed(PD *pd);
/* Start before the BIOS console. Each successful step borrows one binding. */
#define PROCESS_FILES_BEFORE_FIRST (PROCESS_CONSOLE_FD - 1)
BOOL process_files_next(const PROCESS_FILES *, PROCESS_FD *, const PROCESS_FILE_BINDING **);
BOOL process_files_binding_matches(const PROCESS_FILES *, PROCESS_FD, UQUAD generation);
LONG process_files_change_admission(PD *pd);
LONG process_files_resolve(PD *, PROCESS_FD descriptor, FS_HANDLE *);
UQUAD process_files_binding_generation(PD *, PROCESS_FD descriptor);
/* Kernel-owned aliases can be retired after an admitted snapshot is done. */
void process_files_close_exact(PD *, PROCESS_FD descriptor, UQUAD generation);
/* Capture the exact binding under a live PROCESS file operation. */
LONG process_files_poll_pin(const PROCESS_FILES *, PROCESS_FD descriptor, UQUAD expected,
                            FS_FILE_REFERENCE *, WORD *bios, UQUAD *generation);
LONG process_files_open_bios(PD *, WORD bios, LONG max_fd);
LONG process_files_open_begin(PD *, FTAB *file, PROCESS_FD max_fd);
LONG process_files_open_end(PD *, PROCESS_FD descriptor, FTAB *file, UBYTE fd_flags);
struct kproc_user_copy;
/* Both new backends belong to the caller until the resident copy succeeds. */
LONG process_files_open_pair(PD *, FTAB *const files[2], struct kproc_user_copy *,
                            UBYTE, PROCESS_FD max_fd, BOOL wide);
LONG process_files_receive(PD *, FS_FILE_REFERENCE *, unsigned,
                           struct kproc_user_copy *, UBYTE, PROCESS_FD max_fd);
LONG process_files_bind_bios(PD *,PROCESS_FD descriptor,WORD bios);
LONG process_files_force_bios(PD *,PROCESS_FD descriptor,WORD bios);
LONG process_files_open_console(PROCESS_FD max_fd, UBYTE fd_flags);
LONG process_files_force_console(PD *target, PROCESS_FD source);
LONG process_files_duplicate(PD *source, PROCESS_FD descriptor, PD *target, PROCESS_FD destination, PROCESS_FD max_fd);
LONG process_files_close_begin(PD *,PROCESS_FD descriptor,PROCESS_FILE_CLOSE *);
LONG process_files_close_end(PROCESS_FILE_CLOSE *,FS_CLOSE_REPORT *);
LONG process_files_close(PD *,PROCESS_FD descriptor,BOOL dispose,FS_CLOSE_REPORT *);
void process_files_invalidate(PROCESS_FILES *, FTAB *file);
void process_files_retire(PROCESS_FILES *);
void process_files_retire_image(PD *);
LONG process_files_fdflags(PD *, PROCESS_FD descriptor, BOOL set, UQUAD flags);
void kproc_files_shutdown(void);
LONG kproc_files_test_count(UWORD field);
LONG process_files_inherit(PD *target,PD *source,UWORD policy);
LONG kproc_files_snapshot_begin(struct kproc *,KPROC_FILE_SNAPSHOT **);
BOOL kproc_files_snapshot_validate(const KPROC_FILE_SNAPSHOT *);
LONG kproc_files_snapshot_prepare(KPROC_FILE_SNAPSHOT *,struct kproc *target,UWORD policy);
LONG kproc_files_snapshot_seal(KPROC_FILE_SNAPSHOT *);
void kproc_files_snapshot_commit(KPROC_FILE_SNAPSHOT *,struct kproc *target);
void kproc_files_snapshot_end(KPROC_FILE_SNAPSHOT **);
#endif
