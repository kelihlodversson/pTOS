/*
 * kproc.h - kernel-private process state
 *
 * Copyright (C) 2026 The pTOS development team.
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */
#ifndef KPROC_H
#define KPROC_H

#include "bdosdefs.h"
#if CONF_WITH_MMAP
#include "mman.h"
typedef struct { struct kproc *process; struct kaspace *space; } MAPPING_MUTATION;
#if ARCH_M68K && CONF_WITH_PRIVATE_CLONE
typedef struct {
    MAPPING_MUTATION mutation;
    ULONG start, length, base, companion;
} KPROC_BLOCK_MOVE;
LONG kproc_block_move_prepare(PD *, ULONG base, ULONG companion, KPROC_BLOCK_MOVE *);
void kproc_block_move_finish(KPROC_BLOCK_MOVE *, BOOL commit);
#endif
/* Kernel-owned mapping records: only this process's linker window is
 * affected.  Full-width syscall slots are checked before narrowing. */
#if ARCH_M68K
LONG kproc_bind_alloc(PD *, ULONG, LONG, ULONG);
LONG kproc_resize_bound(PD *, ULONG, LONG);
#endif
LONG kproc_mmap(PD *pd, UQUAD address, UQUAD length, UQUAD protection,
                UQUAD flags, UQUAD fd, UQUAD offset);
void kproc_shutdown_file_mappings(void);
LONG kproc_munmap(PD *pd, UQUAD address, UQUAD length);
LONG kproc_mprot(PD *pd, UQUAD address, UQUAD length, UQUAD protection);
#endif
#include "procmem.h"      /* ASPACE */
#include "kaspace.h"      /* reservation-hold token, internal only */
#include "progimage.h"

/*
 * A classic PRG on the 68k keeps the TOS contract (doc/mmu-address-space.txt):
 * its TPA is the free memory (up to KPROC_LEGACY_TPA_MAX), it starts with its
 * stack pointer at the top of the TPA and manages it itself, and Mshrink()
 * gives the rest back.  Programs in ELF have a private stack and no such TPA.
 */
#define KPROC_LEGACY_PRG 0



#if CONF_WITH_USER_CALLBACKS
#include "user_callback.h"
USER_CALLBACK_STATE *kproc_callbacks_get(PD *pd);
BOOL kproc_callbacks_set(PD *pd, USER_CALLBACK_STATE *state);
UQUAD kproc_resume_rsp(PD *pd);
void kproc_record_rsp(PD *pd, UQUAD rsp);
UQUAD kproc_stack_bottom(PD *pd);
UQUAD kproc_stack_top(PD *pd);
/* A callback stack cannot borrow pages whose loaded-child lifetime can
 * release or transfer them independently of this process's stack pins. */
BOOL kproc_callback_stack_stable(PD *pd, UQUAD address, ULONG size);
BOOL kproc_callback_mfree_allowed(PD *pd, UQUAD address);
#endif

typedef struct dta_info DTAINFO;

#define KPROC_GROUPS_MAX 8
#define KPROC_ID_UNCHANGED ((UWORD)0xffff)

typedef struct {
    UWORD real, effective, saved;
} KPROC_IDS;

typedef struct {
    KPROC_IDS user, group;
    UWORD group_count;
    UWORD groups[KPROC_GROUPS_MAX];
    UWORD umask;
} KPROC_CREDENTIALS;

static inline BOOL kproc_group_member(const KPROC_CREDENTIALS *credentials, UWORD gid)
{
    unsigned i;

    if (credentials->group.effective == gid)
        return TRUE;
    for (i = 0; i < credentials->group_count; i++)
        if (credentials->groups[i] == gid)
            return TRUE;
    return FALSE;
}

BOOL kproc_create(PD *pd);
void kproc_destroy(PD *pd);
UWORD kproc_effective_uid(PD *pd);
#if CONF_WITH_KPROC
typedef struct kproc KPROC;

#if CONF_WITH_SIGNALS
typedef struct {
    UQUAD session, group;
    WORD sid, pgid;
} KPROC_JOB;

KPROC_JOB kproc_job(const KPROC *process);
KPROC_JOB kproc_current_job(void);
LONG kproc_job_control(WORD op, WORD pid, WORD pgid, BOOL legacy);
BOOL kproc_job_new_session(KPROC *process);
void kproc_job_publish(KPROC *process);
BOOL kproc_job_stopped(const KPROC *process);
void kproc_job_transition(KPROC *process, WORD signal);
BOOL kproc_job_default_stop(KPROC *process, WORD signal);
UWORD kproc_job_wait_status(const KPROC *process, WORD options, UQUAD *change);
void kproc_job_wait_consume(KPROC *process, UQUAD change);
UQUAD kproc_job_group(UQUAD session, WORD pgid);
void kproc_job_signal_group(UQUAD group, WORD signal);
LONG kproc_job_background(WORD signal);
#endif
/* A snapshot of a live PROCESS, keyed by its trusted basepage identity. */
BOOL kproc_credentials(PD *pd, KPROC_CREDENTIALS *out);
LONG kproc_set_id(PD *pd, BOOL group, UWORD id);
LONG kproc_set_ids(PD *pd, BOOL group, UWORD real, UWORD effective);
LONG kproc_set_groups(PD *pd, UWORD count, const UWORD *groups);
LONG kproc_set_umask(PD *pd, UWORD mask);
struct _dnd;
struct dta_info;
void kproc_invalidate_file_snapshots(void);

#include "process_identity.h"
#include "process_completion.h"
/* Snapshot queries never own wait/reap rights. Numbers are not kernel pointers,
 * PIDs, TIDs or GUI client IDs. Retained identity reserves its number/PID only. */
UQUAD kproc_ref_number(const KPROC *process);
LONG kproc_identity_info(PD *caller, PROCESS_IDENTITY *info);
/* A successful retain owns one reference. The live PD lookup holds another.
 * After destruction the retained record is an identity/completion snapshot:
 * it does not retain or provide access to the PD or live process resources.
 * References are serialized by the current cooperative kernel. */
KPROC *kproc_retain(PD *pd);
void kproc_release(KPROC *process);
/* Duplicate an already owned live or retired identity; caller keeps its own
 * reference across this serialized acquisition. No numeric lookup/authority. */
KPROC *kproc_retain_identity(KPROC *process);
struct process_exec_handle;
struct process_exec_handle **kproc_exec_handles(KPROC *owner);
/* Read from a retained PROCESS. Publish when CLOSE consumes a right, before
 * cleanup can yield or report an error. Independent observers stay valid. */
UQUAD kproc_exec_close_sequence(const KPROC *owner);
void kproc_publish_exec_close(KPROC *owner);
/* Logical nonblocking transaction admission under the cooperative owner
 * protocol. Prevent reentrant successor selection across destructor callbacks. */
BOOL kproc_exec_commit_begin(KPROC *owner);
void kproc_exec_commit_end(KPROC *owner);
WORD kproc_ref_pid(const KPROC *process);
/* Completion may already have been recorded while the PD is still present. */
BOOL kproc_ref_has_basepage(const KPROC *process);
BOOL kproc_ref_status(const KPROC *process, UWORD *status);
void kproc_complete(PD *pd, UWORD status);
/* Pending fault intent is not completion. Scheduler callers attribute it only
 * to the final THREAD; untracked nested/legacy PROCESSes have no sibling state. */
void kproc_note_fault(PD *pd, WORD signal);
BOOL kproc_ref_completion(const KPROC *process, PROCESS_COMPLETION *out);
/* Delivery readiness is later than snapshot availability. Caller retains the
 * identity; publish only after teardown and scheduler/public-wait publication. */
BOOL kproc_ref_terminal(const KPROC *process);
/* Exact retained identity, initially 0. Only a successful same-PROCESS exec
 * commit may advance it; loader preparation/failure and other children cannot. */
UQUAD kproc_ref_exec_generation(const KPROC *process);
void kproc_publish_observers(KPROC *process);
#if CONF_WITH_X86_64_MEMTEST
/* Exercise the production allocator on a local test cursor, never reset the
 * live registry's non-recycled number counter. */
BOOL kproc_test_number_next(UQUAD *previous, UQUAD *number);
UQUAD kproc_test_number_cursor(UQUAD replacement); /* serialized test injection only */
/* Restrict the next PID search to a bounded number of candidates for tests. */
void kproc_test_pid_search(WORD previous, UWORD candidates);
/* Test private pending images only; this does not enable active VM sharing. */
struct kaspace;
ULONG kproc_test_child_ticks(const KPROC *process);
void kproc_test_age_unstarted(KPROC *process, ULONG ticks);
struct kaspace *kproc_test_retain_pending(PD *pd);
struct kaspace *kproc_test_retain_active(PD *pd);
/* Non-runnable ownership test only; does not establish VM sharing policy. */
BOOL kproc_test_share_active(PD *pd, struct kaspace *space);
#endif
/* The launching process, recorded by proc_go() and used by Pterm() instead
 * of the user-writable p_parent field. */
void kproc_set_parent(PD *pd, PD *parent);
PD *kproc_get_parent(PD *pd);
/* Borrowed only for immediate notification; NULL if the tracked parent has
 * retired. Does not keep its PD or heavyweight resources alive. */
PD *kproc_notification_parent(PD *pd);
void kproc_mark_started(PD *pd);        /* proc_go() launched it */
/* The process-id calls (bdos/mintproc.c).  A pid is 1..32767 and names a record;
 * 0 is the kernel's own context, which has none and is every boot-time basepage's
 * launcher. */
WORD kproc_pid(PD *pd);                 /* 0: no record */
/* Immutable loaded-image basename, retained with PROCESS identity after exit.
 * Copies a complete NUL-terminated snapshot to kernel storage, or ERANGE
 * without writing. The caller owns the reference; no PD is borrowed. */
void kproc_set_executable_name(PD *pd, const char *path);
LONG kproc_ref_name(const KPROC *process, char *name, ULONG capacity);
/* Snapshot all live standard-handle aliases into OPNFILES counters. */
void kproc_standard_file_refs(ULONG *references);
/* Unpublish the aliases of this exact file owner before retiring it. */
struct file_owner;
void kproc_file_owner_invalidate(struct file_owner *owner);
/* Irreversible per-PROCESS file teardown admission; serialized by the
 * cooperative owner. Reject callback attachment before the first release. */
BOOL kproc_begin_file_cleanup(PD *pd);
BOOL kproc_file_references_allowed(PD *pd);
void kproc_note_file_cleanup(PD *pd, LONG error, BOOL transferred);
void kproc_note_file_owner_cleanup(KPROC *,LONG error,BOOL transferred);
LONG kproc_ref_file_cleanup(const KPROC *process, ULONG *transferred);
WORD kproc_parent_pid(PD *pd);          /* 0: launched by the kernel, or no record */
SBYTE kproc_get_prio(PD *pd);
void kproc_set_prio(PD *pd, SBYTE prio);
/* Prusage(): the 8 longs of MiNT's, in milliseconds and bytes */
void kproc_usage(PD *pd, ULONG r[8]);
ULONG kproc_count(void);                /* live records, for leak tests and S_MEMINFO */
/* kproc_destroy() that also says whether the record belonged to a basepage
 * that was never launched, whose inherited file and directory references
 * are therefore still held. */
BOOL kproc_discard(PD *pd);
void kproc_discard_after_free(PD *pd);
BOOL kproc_unlaunched(PD *pd);
/* Retained unstarted identity: checked no-allocation disposal ownership for
 * its recorded compatibility allocations, then final release after ixterm.
 * The finalizer identity stays owned through any pending THREAD retirement. */
BOOL kproc_prepare_discard(KPROC *process);
void kproc_finish_discard_allocations(KPROC *process);
          /* has a record and was never launched */
#endif
struct kthread;
struct kaspace;
/* Borrowed execution policy; terminal processes cannot publish new work. */
/* Serialized membership latch; existing execution remains valid until handoff.
 * First accepted status wins. Retained identity, never reusable PD identity. */
BOOL kproc_request_group_exit(KPROC *process, UWORD status);
BOOL kproc_group_status(const KPROC *process, UWORD *status);
BOOL kproc_thread_start_allowed(const KPROC *process);
BOOL kproc_thread_is_sole(KPROC *process, struct kthread *thread);
#if CONF_WITH_SAVED_RETURN
BOOL kproc_has_aspace_peer(const KPROC *process);
#endif
/* Caller already holds the identity; only live resources may be acquired. */
KPROC *kproc_retain_live(KPROC *process);
PD *kproc_live_pd(const KPROC *process); /* borrowed during serialized live-resource operation */
LONG kproc_pinfo(long op, VADDR address, unsigned long size);
LONG kproc_clone_runtime_bytes(const KPROC *source, UWORD policy);
LONG kproc_clone_runtime(KPROC *target, KPROC *source, UWORD policy);
LONG kproc_clone_inherit_identity(KPROC *target, KPROC *source);
#if CONF_WITH_PRIVATE_CLONE
/* A saved Pfork caller authenticates its own THREAD and active root. Other
 * private constructors require a sole THREAD and exclusive root ownership. */
BOOL kproc_clone_private_runtime(KPROC *source, const struct kthread *fork_caller);
LONG kproc_clone_prepare_private_image(KPROC *target, KPROC *source, const struct kthread *fork_caller);
/* Original logical addresses survive allocation of a separate factory PD. */
VADDR kproc_private_environment(PD *);
BOOL kproc_private_image_addresses(const KPROC *,VADDR *,VADDR *);
#endif
void proc_dispose_process(KPROC *process);
struct kaspace *kproc_active_space(const KPROC *process); /* borrowed */
#if CONF_WITH_MMAP
BOOL kproc_file_buffer_overlaps(const void *identity, ULONG from, ULONG to,
                               const void *buffer, ULONG bytes);
#endif
/* Explicit construction-space attachment never publishes active_space.
 * identity_only constructs a trusted non-runnable identity; it cannot install
 * a backend through ordinary KTHREAD setters. */
BOOL kproc_thread_attach_space(KPROC *process, struct kaspace *construction_space,
    struct kthread *thread, KPROC **retained_process, struct kaspace **space,
    struct kthread **next, BOOL identity_only);
/* Identity-only VM adoption into an independently prepared resource container.
 * Success transfers space. Failure changes neither object nor references. */
BOOL kproc_clone_target_ready(const KPROC *process, struct kthread *thread);
BOOL kproc_clone_adopt_space(KPROC *process, struct kthread *thread, struct kaspace *space);
/* All fallible mapping memberships precede THREAD/startup publication. Commit
 * moves the authenticated prepared set and performs no allocation/callback. */
LONG kproc_clone_prepare_mapping_owners(KPROC *,KPROC *,KASPACE *,BOOL,KASPACE_MEMBER **);
void kproc_clone_commit_mapping_owners(KPROC *,KASPACE *,KASPACE_MEMBER **);
/* Explicit independent lifetime in a shared root. Copies current source
 * dependencies as exact claims; late allocations use a fresh scope. This is
 * an internal opt-in, not public FreeMiNT shared-Pexec policy. */
LONG kproc_prepare_scoped_mapping_owners(KPROC *,KPROC *,KASPACE *,KASPACE_MEMBER **);
LONG kproc_prepare_loaded_mapping_owners(KPROC *,KPROC *,KASPACE *,KASPACE_MEMBER **);
void kproc_abort_mapping_owners(KPROC *,KASPACE *,KASPACE_MEMBER **);
LONG kproc_mapping_attach(KPROC *,KPROC *,UQUAD,VADDR,VADDR,KASPACE_ATTACHMENT *);
BOOL kproc_mapping_detach(KPROC *,KASPACE_ATTACHMENT *);
#if CONF_WITH_PRIVATE_CLONE_TEST
#include "mapping_lifetime_test.h"
LONG kproc_test_mapping_claim(ULONG operation,MAPPING_LIFETIME_CLAIM *claim);
VADDR kproc_test_contended_allocation(void);
ULONG kproc_test_mapping_wait_count(void);
#endif
#include "thread_startup.h"
#if CONF_WITH_SHARED_VM_PEXEC
/* m68k test kernels: a staged PRG (68k PE_LOAD) as a distinct PROCESS
 * sharing the caller's ASPACE; no resource adoption on failure. */
LONG kproc_shared_exec_prepare(KPROC *,KPROC *,THREAD_STARTUP_ARGS *,KASPACE_PERMISSION_TRANSACTION **);
void kproc_shared_exec_finish(KPROC *);
#endif
LONG kproc_shared_exec_take_mapping_owners(KPROC *,KASPACE_MEMBER **);
#if CONF_WITH_SHARED_VM_PEXEC || CONF_WITH_PRIVATE_CLONE
LONG kproc_shared_dependencies_prepare(KPROC *,KPROC *);
#endif
#if CONF_WITH_SHARED_VM_PEXEC && CONF_WITH_PRIVATE_CLONE_TEST
void kproc_shared_dependency_test_fail_after(UWORD);
UWORD kproc_shared_dependency_test_steps(void);
#endif
void kproc_shared_exec_abort(KPROC *);
BOOL kproc_shared_exec_ready(const KPROC *,struct kthread *);
BOOL kproc_shared_exec_constructible(const KPROC *);
BOOL kproc_shared_exec_active(PD *);
BOOL kproc_shared_exec_committed(const KPROC *);
BOOL kproc_shared_exec_retire_source(void *);
BOOL kproc_clone_prepare_compat(KPROC *, struct kthread *, struct kaspace *);
void kproc_clone_drop_compat(KPROC *);
BOOL kproc_clone_run_ready(KPROC *, struct kthread *, struct kaspace *);
BOOL kproc_clone_prepare_controller(KPROC *process, PD *controller);
BOOL kproc_clone_prepare_parent(KPROC *, KPROC *);
BOOL kproc_clone_parent_ready(const KPROC *);
BOOL kproc_clone_execution_bound(KPROC *, struct kthread *);
BOOL kproc_clone_sibling_ready(KPROC *, struct kthread *, struct kaspace *);
void kproc_clone_commit_sibling(KPROC *, struct kthread *);
void kproc_clone_commit_run(KPROC *, struct kaspace *, void *, PADDR, uintptr_t, BOOL);
void *kproc_clone_startup(PD *);
#if CONF_WITH_X86_64_MEMTEST
void kproc_test_fail_clone_controller(void);
void kproc_test_controller_first(KPROC *process);
void kproc_test_fail_clone_compat(UWORD stage);
#endif
/* Prepared association. Both returned references are owned by the thread;
 * cleanup must not begin until all such associations are safely detached. */
BOOL kproc_thread_attach(PD *pd, struct kthread *thread, KPROC **process,
                         struct kaspace **space, struct kthread **next);
/* Return TRUE when the last association must finish deferred disposal. */
BOOL kproc_thread_detach(KPROC *process, struct kthread *thread,
                         struct kthread *next);
/* Borrowed retained process; commit cleanup once or return FALSE. */
BOOL kproc_begin_disposal(KPROC *process, PD **pd);
/* Reserve a single-thread launcher handoff; only its owner can commit it. */
/* Architecture launcher: FALSE leaves legacy single-thread teardown safe.
 * Success retains identity and commits to its safe continuation. */
BOOL proc_defer_exit(PD *pd, UWORD *status, BOOL resident, ULONG resident_len);
/* On TRUE the existing launcher consumes this reference, publishing only
 * after its child syscall stack is reclaimed. FALSE transfers nothing. */
BOOL proc_defer_observer(PD *pd, KPROC *observer);
/* Borrow handoff reference on success. Escaping disk errors consume it and
 * panic; other teardown callbacks must not exit non-locally. */
void proc_finalize_exit(KPROC *process, UWORD status, BOOL resident, ULONG resident_len);
/* Backend-owned executing threads use the launcher handoff. A non-final
 * thread leaves PROCESS live; only the final association reserves disposal.
 * Detachment is deferred until the caller has left its syscall stack. */
/* On success, final reports whether this exit retires the PROCESS and
 * status receives the group exit status when one has been requested. */
BOOL kproc_prepare_thread_exit_handoff(KPROC *process, struct kthread *thread,
                                      BOOL *final, UWORD *status);
BOOL kproc_finish_thread_handoff(KPROC *process, struct kthread *thread);
void kproc_require_exit_thread(PD *pd, struct kthread *thread);
BOOL kproc_exit_handoff_pending(const KPROC *process);
BOOL kproc_commit_exit_handoff(KPROC *process, PD **pd);
/* Commit the existing single-thread xterm cleanup while lookup owns KPROC. */
BOOL kproc_begin_exit(PD *pd);
/* Prepare completion only for the sole stopped association of a started
 * process; the caller must immediately reap it from a safe context. */
BOOL kproc_request_completion(KPROC *process, struct kthread *thread, UWORD status);
BOOL kproc_pending_completion(const KPROC *process, UWORD *status);
/* Legacy/unmanaged xterm cannot tear down attached non-runnable identities. */
void kproc_require_no_threads(PD *pd);
/*
 * Builds the ring-3 address space for a process about to be launched:
 * its environment block and its basepage..p_hitpa range, and `parent`'s
 * basepage kernel-only.  FALSE
 * (nothing built, nothing leaked) if memory ran out; the caller reports
 * ENSMEM.  The address space belongs to the KPROC record and is freed
 * with it by kproc_destroy(), exactly once.  kproc_create() must have
 * succeeded for pd first.
 */
struct dl_start_vectors;
struct dl_start_info;
LONG kproc_set_static_elf_entry(PD *pd, const char *filename,
                               const struct dl_start_vectors *vectors,
                               const struct dl_start_info *info);
#if CONF_WITH_ELF_SHARED
#include "../lib/ldso/image.h"
/* Maps both validated ELF images into the pending address space as
 * file-backed private mappings (#1102): untouched file pages demand-fault
 * from the retained backings and stay shared by backing identity and file
 * offset. Takes no kernel copy of either file. */
LONG kproc_set_interpreter(PD *pd, const DL_IMAGE *program, struct file_backing *program_backing,
                           const DL_IMAGE *interpreter, struct file_backing *interp_backing,
                           const char *filename, const struct dl_start_vectors *vectors);
#endif
BOOL kproc_standard_entry(PD *pd);
BOOL kproc_prepare_user(PD *pd, PD *parent);
/* Optional generic identity construction is part of preparation, before any
 * consuming image transfer. Failure leaves *thread NULL with no association. */
BOOL kproc_prepare_user_thread(PD *pd, PD *parent, struct kthread **thread);
#if CONF_WITH_X86_64_MEMTEST || CONF_WITH_EXIT_HANDOFF_TEST || CONF_WITH_PRIVATE_CLONE_TEST
void kproc_test_fail_thread_space(BOOL armed);
void kproc_test_fail_kernel_stack(BOOL armed);
ULONG kproc_test_identities(BOOL references); /* live and retained retired */
#endif
void kproc_add_child_usage(PD *pd, ULONG milliseconds);
void kproc_commit_async(PD *pd);
void kproc_suppress_child_exit(KPROC *process);
BOOL kproc_prepare_async(PD *pd, PD *parent, PD *controller);
BOOL kproc_prepare_async_thread(PD *pd, PD *parent, PD *controller, struct kthread **thread);
/*
 * Makes the process a built-in x32 program: kproc_prepare_user() will also
 * map the image's segments as private pages of its address space.  Must
 * come after kproc_create() and before the launch; FALSE if the image does
 * not pass image_check() or the address space already exists.
 * The entry point is then the image's own, kept in the KPROC record and
 * never read back from the user-writable p_tbase.
 */
BOOL kproc_set_image(PD *pd, const PROG_IMAGE *image);
/* A program Pexec() loads from a file (bdos/elfld.c) is read straight into pages
 * of the address space that will be the new process's: kproc_load_begin() makes
 * it and maps [va, va + bytes) in it, the image and the startup area after it
 * (USER_IMAGE_SLACK); kproc_load_enter() makes it the one in use while
 * the loader fills the pages, kproc_load_leave() puts the previous one back (and
 * destroying the process does too, for a disk error that jumps past the loader).
 * kproc_set_loaded_image() then says where the segments are (`layout`, already
 * relocated if it had to be), and gives each its permissions.  The launch adopts
 * the address space.  If the launch fails after that the program is gone, and
 * the basepage can only be freed. */
BOOL kproc_load_begin(PD *pd, VADDR va, VADDR bytes);
/* The same construction space without the eager image mapping (#1102): the
 * caller installs its image as file-backed mappings before the launch. */
BOOL kproc_load_begin_backed(PD *pd, VADDR va, VADDR bytes);
void kproc_load_enter(PD *pd);
void kproc_load_leave(void);
BOOL kproc_set_loaded_image(PD *pd, const PROG_LAYOUT *layout);
VADDR kproc_ancestors_va(PD *pd);       /* where its basepage copies are; 0 if none */
VADDR kproc_user_entry(PD *pd);         /* image entry point; 0 if no image (it starts at p_tbase) */
/* Hands the process's kernel stack (the one its system calls run on) to the
 * launcher, which frees it with kstack_free() once the process has
 * exited and the launcher runs on its own stack again: the process's last
 * system call, Pterm(), is still using it while the record is destroyed.
 * Returns the physical base (0 if none) and the initial stack pointer. */
/*
 * A ring-3 process launching a child (Pexec() from its own system call)
 * builds the child's blocks under its own page tables.  kproc_borrow() maps a
 * newly allocated block into the launcher's address space, supervisor-only
 * (FALSE if that fails: the caller frees the block); a ring-0 launcher needs
 * nothing.  kproc_unborrow() takes it away again, and must run before the
 * block is freed.
 */
BOOL kproc_borrow(PD *launcher, void *block);
void kproc_set_creator(PD *pd, PD *creator);
/* Pure allocation/borrow/staged-image mutation check, before any disposal. */
BOOL kproc_allocation_disposal_allowed(const void *base);
void kproc_unborrow(void *block);
ULONG kproc_borrow_count(PD *launcher, void *block);
PADDR kproc_take_kernel_stack(PD *pd, uintptr_t *top);
/*
 * Malloc() memory of a process with an address space: private pages in
 * [USER_HEAP_BASE, USER_HEAP_LIMIT), freed with the process;
 * lazy: a page gets its physical page when it is first touched.
 * Alloc returns the address of `bytes` rounded up to whole pages (0: none),
 * largest what Malloc(-1) reports; free and shrink are Mfree() and
 * Mshrink() of a block's start (EIMBA: no such block, EGSBF: bigger).
 */
BOOL kproc_has_heap(PD *pd);
/* The page fault handler's question: `va` is in lazy stack, Malloc() or anonymous memory of
 * the process, whose page has not been touched yet.  0: it is not (a real fault);
 * 1: it is, and the page is backed now; 2: it is, and no physical page was left
 * (the process is to be terminated); 3: backing-file I/O failed. */
/* access: ASPACE_PROT_WRITE for a write, ASPACE_PROT_EXEC for a fetch,
 * zero for a read. Disallowed access returns 0 without allocating a page. */
int kproc_demand_page(PD *pd, VADDR va, UWORD access);
/* Psetlimit(): modes 2 and 3 are MiNT's (total memory, Malloc()ed memory, in
 * bytes), PSETLIMIT_STACK is this port's (the stack's address space); see
 * bdos/kproc.c.  Returns the old value, or a negative error code. */
#define PSETLIMIT_CORE  2
#define PSETLIMIT_DATA  3
#define PSETLIMIT_STACK 0x100
LONG kproc_psetlimit(PD *pd, WORD mode, LONG value);
/* The mode word of Mxalloc() (MiNT's, sys/mint/mem.h): bits 0-2 the RAM kind
 * (there is one kind of memory here: accepted and ignored), bit 3 is ignored,
 * bits 4-7 the protection of a new block plus one (0: the program's default),
 * 0x2000 zeroed memory (it always is), 0x4000 "keep after termination". */
#define MXMODE_RAMKIND  0x0007
#define MXMODE_PROT     0x00f0
#define MXMODE_PROTP    0x0010  /* private */
#define MXMODE_PROTG    0x0020  /* global selector, allocated as private */
#define MXMODE_ZERO     0x2000
#define MXMODE_KEEP     0x4000
/* E_OK for default, private and global selectors on the private heap.
 * Other protection selectors and "keep after termination" return EINVFN. */
LONG kproc_uheap_mode(WORD mode);
/* Maccess(), Mvalidate(): MiNT's checks of the caller's own memory */
LONG kproc_maccess(PD *pd, VADDR address, LONG size, WORD mode);
LONG kproc_mvalidate(PD *pd, WORD pid, VADDR address, LONG size, UQUAD flags);
VADDR kproc_uheap_alloc(PD *pd, ULONG bytes);
ULONG kproc_uheap_largest(PD *pd);
LONG kproc_uheap_free(PD *pd, VADDR va);
LONG kproc_uheap_shrink(PD *pd, VADDR va, long len);
#if KPROC_LEGACY_PRG
void kproc_mark_legacy(PD *pd);
/* Trusted file loader only, after relocation and before exposing the PD. */
BOOL kproc_record_legacy_text(PD *pd, ULONG text_bytes);
LONG kproc_shrink_tpa(PD *caller, void *blk, long len);
#endif
VADDR kproc_user_stack(PD *pd);         /* initial RSP of the private stack of a prepared process; 0 if not prepared */
ASPACE_ROOT kproc_user_root(PD *pd);          /* 0 if not prepared */
ASPACE *kproc_user_aspace(PD *pd);   /* NULL if none (tests) */
/* valid user memory of the current process: mapped, user-accessible and (for
 * _write) writable in its own address space */
BOOL kproc_validate_user_range(VADDR address, ULONG size);
#if ARCH_M68K
LONG kproc_set_unimpl(ULONG trap, VADDR handler);
VADDR kproc_unimpl_handler(UWORD trap);
#endif
/* Validate that a user entry point is mapped and executable. */
BOOL kproc_validate_user_exec(VADDR address);
/* the same question for Maccess()/Mvalidate(): the process's own access, with
 * no page backed for the answer */
BOOL kproc_user_access(PD *pd, VADDR address, ULONG size, BOOL write);
/* Allocation owner references retain canonical identity only after retirement,
 * never PD/execution resources. Move-only; release outside leaf/GUI exclusion.
 * No lazy backing is materialized by acquisition. */
typedef struct { PROCMEM_HOLD token; } KPROC_ALLOCATION_HOLD;
LONG kproc_allocation_hold(PD *owner, const void *base, UQUAD generation,
        VADDR offset, VADDR bytes, UWORD rights, KPROC_ALLOCATION_HOLD *result);
BOOL kproc_allocation_release(KPROC_ALLOCATION_HOLD *hold);
/* A non-owning snapshot; acquisition always revalidates its birth and rights. */
LONG kproc_reservation_info(PD *owner, VADDR address, VADDR bytes,
                            KASPACE_RESERVATION_INFO *result);
LONG kproc_reservation_hold(PD *owner, VADDR address, VADDR bytes,
        UQUAD reservation, UWORD rights, KASPACE_RESERVATION_HOLD *result);
LONG kproc_reservation_duplicate(const KASPACE_RESERVATION_HOLD *source,
                                KASPACE_RESERVATION_HOLD *result);
BOOL kproc_reservation_release(KASPACE_RESERVATION_HOLD *hold);

LONG kproc_allocation_duplicate(const KPROC_ALLOCATION_HOLD *source,
                                KPROC_ALLOCATION_HOLD *result);

BOOL kproc_validate_user_write(VADDR address, ULONG size);
BOOL kproc_copy_from_user(void *dst, VADDR address, ULONG size);
#include "ksched_cleanup.h"
/* Borrowed while the unmanaged process is current. */
KSCHED_CLEANUP_STATE *kproc_legacy_cleanup(PD *pd, UQUAD *identity);
/* Move-only, zero-initialized kernel operation. Prepare may fault/allocate;
 * copy uses retained, resident rights outside all metadata locks. End settles
 * every owner before a caller may deliver cancellation or terminate. */
typedef struct kproc_user_copy {
    KPROC *process;
    KASPACE *space;
    KASPACE_LEASE *lease;
    PD *pd;
    VADDR address;
    ULONG bytes;
    UQUAD number;
    BOOL write,active,backing_failed;
    KSCHED_CLEANUP_SCOPE cleanup;
} KPROC_USER_COPY;
LONG kproc_user_copy_begin(KPROC_USER_COPY *,VADDR,ULONG,BOOL);
/* Preserve the ordinary fault policy after unwinding a failed backing attempt. */
void kproc_user_backing_fault(LONG error);
#if CONF_WITH_MMAP
/* Check logical buffer rights without faulting in any pages. */
BOOL kproc_user_buffer_allowed(VADDR address, ULONG size, BOOL write);
#endif
BOOL kproc_user_copy_read(KPROC_USER_COPY *,void *);
BOOL kproc_user_copy_write(KPROC_USER_COPY *,const void *);
/* Transfer a resident subrange of a checked lease without yielding. */
BOOL kproc_user_copy_valid(const KPROC_USER_COPY *);
BOOL kproc_user_copy_range(KPROC_USER_COPY *,ULONG offset,void *,ULONG bytes);
void kproc_user_copy_end(KPROC_USER_COPY *);
BOOL kproc_copy_to_user(VADDR address, const void *src, ULONG size);
/* No demand backing, allocation, I/O or xterm. Call after ordinary preflight;
 * later mapping changes fail instead of unwinding resource-owning callers. */
/* Materialize legitimate lazy pages but return EIMBA/ENSMEM/EREADF instead
 * of terminating. Existing ordinary copies keep their fatal fault policy. */
LONG kproc_back_user_write_checked(VADDR address,ULONG size);
LONG kproc_copy_from_user_checked(void *dst, VADDR address, ULONG size);
LONG kproc_copy_to_user_checked(VADDR address, const void *src, ULONG size);
BOOL kproc_copy_from_user_resident(void *dst, VADDR address, ULONG size);
BOOL kproc_copy_to_user_resident(VADDR address, const void *src, ULONG size);
#if CONF_WITH_SHARED_VM_PEXEC && CONF_WITH_PRIVATE_CLONE_TEST
void kproc_shared_test_fail_after(UWORD after);
UWORD kproc_shared_test_steps(void);
#endif

#endif
