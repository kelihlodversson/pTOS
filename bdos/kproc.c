/*
 * kproc.c - kernel-private process state
 *
 * Copyright (C) 2026 The pTOS development team.
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

#include "emutos.h"
#include "fpoll_kernel.h"
#include "string.h"
#include "fs.h"
#include "console.h"
#include "gemerror.h"
#include "kproc.h"
#include "kowner.h"
#if ARCH_M68K
#include "psetunimpl.h"
#if CONF_WITH_ELF_SHARED
#include "../bios/processor.h"
#endif
#define TRAP_CLASS_COUNT 49
#endif
#include "ksched.h"
#include "ksched_lifetime.h"
#include "ksched_sequence.h"
#include "process_exec_internal.h"
#if CONF_WITH_CUIS
#include "../aes/cuis.h"
#endif
#include "mem.h"
#include "bdosstub.h"
#include "biosext.h"
#include "tosvars.h"
#if CONF_WITH_X86_64_MEMTEST && CONF_WITH_USER_CALLBACKS
#include "../bios/machine/pc-x86_64/pc_x86_64_memtest.h"
#endif
#if CONF_WITH_KHEAP
#include "kheap.h"
#include "kprint.h"
#include "proc.h"
#endif
#include "procmem.h"
#include "kaspace.h"
#include "exec_replace.h"
#if CONF_WITH_EXEC_REPLACE
#include "exec_handoff.h"
#endif
#include "kthread.h"
#include "threadcalls.h"
#include "ksignal.h"
#include "job_control.h"
#if CONF_WITH_SIGNALS && CONF_WITH_VOLUMEFS
#include "../fs/pty_xfs.h"
#endif
#include "proc_clone.h"
#include "userlayout.h"
#include "../lib/pt-libc/include/mint/pinfo.h"
#include "progimage.h"
#include "procfs.h"
#include "kproc_image_policy.h"
#include "process_files.h"
#if CONF_WITH_LEGACY_ELF_ARGS
#include "argv_legacy.h"
#else
#include "../lib/ldso/startup.h"
#endif
#if CONF_WITH_BINFMT || CONF_WITH_LIBAES
#include "exec_path.h"
#include "pexecve.h"
#endif

#define KPROC_BORROWS 16       /* two per child a ring-3 process holds */
enum { PROCESS_LIVE, PROCESS_DISPOSAL_PENDING, PROCESS_EXIT_HANDOFF,
       PROCESS_DISPOSING, PROCESS_RETIRED };

#if CONF_WITH_KPROC

/* Loader-owned shared-VM attachments. The existing allocator and KASPACE
 * ledgers own all ranges; this bounded PROCESS record owns their R1/R2 tokens.
 * All preparation is no-yield and covered by the caller's cleanup scope. */
#define SHARED_REGIONS 96
#define SHARED_RAW 8
struct shared_exec_regions {
    KASPACE *space;
    KPROC *parent;
    KPROC_ALLOCATION_HOLD raw[SHARED_RAW];
    KASPACE_RESERVATION_HOLD logical[SHARED_REGIONS];
    UWORD nraw,nlogical;
    KASPACE_PERMISSION_TRANSACTION *permissions;
    KASPACE_MEMBER *mapping_members; /* owns the prepared token until clone takes it */
    BOOL committed, legacy, preparing;
    VADDR inherited_stack,inherited_core,inherited_data;
    SBYTE inherited_priority;
};
static void shared_exec_commit(KPROC *target);
static BOOL owns_top_stack(const KPROC *kproc);

/* PD is the public GEMDOS basepage and is writable by its process. Keep
 * native pointers and the user-range snapshot in this kernel-only record. */
struct kproc {
    ULONG references;            /* live lookup plus explicit retained references */
    KSCHED_CLEANUP_STATE legacy_cleanup;
#if ARCH_M68K
    VADDR trap_handlers[TRAP_CLASS_COUNT];
    VADDR aes_context;    /* process-local trap-2 dispatcher state */
#endif
    VADDR runtime_source;  /* user address registered by the runtime */
    UWORD runtime_prefix;  /* byte count to inherit for a new shared-VM PROCESS */
    BOOL runtime_page;     /* second page of this factory TPA belongs to userspace */
    ULONG user_copies; /* in-flight rights, separate from identity references */
    UQUAD number;                /* Generic non-recycled PROCESS identity. */
    BOOL file_cleanup_started; /* No new references once retirement starts. */
    PD *destroying_pd; /* Non-owning address only during active destruction. */
    LONG cleanup_error;
    ULONG cleanup_transferred;
    PROCESS_FILES files; /* identity-owned table; empty after resource retirement */
    UQUAD completion_order;
    UQUAD exec_generation; /* canonical committed executable replacement only */
    UQUAD reservation_birth[5]; /* TPA, env, initial stack, image, interpreter */
    BOOL retired, observer_ready; /* Published terminal flags; not SMP locks. */
    WORD exit_signal; /* Pending only for final execution; immutable at completion. */
    BOOL completed;
    BOOL started;
#if CONF_WITH_SIGNALS
    KSIGNAL_PROCESS signals;
    UQUAD signal_parent; /* non-recycled identity survives until completion publication */
    KPROC_JOB job;              /* Also retained for group-selective waits on zombies. */
    UQUAD job_change;
    UWORD job_wait;
    BOOL job_stopped, job_published;
#endif
    WORD pid; /* Identity prefix is never cleared during retirement. */
    UWORD exit_status;
    char executable_name[33]; /* Bounded basename; presentation stays in userspace. */
#if CONF_WITH_USER_CALLBACKS
    USER_CALLBACK_STATE *callbacks;
    UQUAD resume_rsp;
#endif
    PD *pd;
    PD *parent;                 /* who launched it: the trusted copy of p_parent */
    KPROC *parent_identity;     /* owning identity, never live parent resources */
    BOOL suppress_child_exit;
    BOOL parent_untracked;      /* legacy kernel parent without a KPROC */
    UQUAD parent_gen;            /* generation if that parent has an allocation */
    KPROC_CREDENTIALS credentials;
    SBYTE prio;                 /* Psetpriority(): kept, and with no effect (scheduling is cooperative) */
    ULONG start_tick;           /* hz_200 when the record was made, for Prusage() */
    ULONG child_ticks;          /* the ticks the processes it launched have used up */
    SBYTE uft[NUMSTD];          /* its standard-handle map and current directories: */
    UBYTE curdir[NUMCURDIR];    /* the authoritative ones, see PD_UFT() */
    UBYTE curdrive;
    /* The two separate allocations a process owns: its environment block
     * and its basepage/TPA/stack.  The window does not keep them adjacent,
     * and whatever lies between them is somebody else's. */
    UBYTE *env_start;
    UBYTE *env_end;
    UQUAD env_gen;              /* identities of the two blocks recorded, so */
    UQUAD tpa_gen;              /* a freed-and-reused address is not trusted */
    UBYTE *user_start;
    UBYTE *user_end;
#if CONF_WITH_PRIVATE_CLONE
    /* Logical user context survives generic shared descendants independently
     * of each PROCESS's supervisor-only compatibility allocations. */
    BOOL logical_context;
    VADDR logical_basepage,logical_environment,logical_bp_bytes,logical_env_bytes;
#endif
    ASPACE *aspace;      /* borrowed from active_space */
    KASPACE *active_space; /* owning reference, NULL until prepared */
    KASPACE_MEMBER *mapping_members; /* authenticated PROCESS lifetime claims */
    KASPACE_MEMBER *prepared_mapping_members; /* borrowed, caller-owned construction token */
    UBYTE mapping_preparation; /* closes competing construction through rollback callbacks */
    KASPACE_SCOPE *allocation_scope; /* borrowed from those memberships */
    KASPACE_SCOPE *prepared_allocation_scope;
    KASPACE_SCOPE *scoped_mmap; /* separate lifetime for explicitly scoped Mmap calls */
    KTHREAD *threads;     /* non-owning execution membership */
    UBYTE disposal_state; /* identity survives the final live-resource cleanup */
    struct shared_exec_regions *shared_exec;
    /* Mutually exclusive with shared_exec: generic descendants retain the
     * same bounded special R1/R2 receipts without loaded-entry/stack policy. */
    struct shared_exec_regions *shared_inherited;
    BOOL exec_committing; /* Reentrant successor selection, not a blocking lock. */
#if CONF_WITH_EXEC_REPLACE
    UQUAD exec_replacement_ticket; /* reversible replacement, not launch selection */
    BOOL exec_image_staging; /* loader container bound to a replacement root */
#endif
    struct process_exec_handle *exec_handles; /* Owned launch/observation rights, no status copy. */
    KSCHED_WAIT_SEQUENCE exec_closes;
    BOOL clone_guarded;
    BOOL group_exiting;
    UWORD group_status;
    BOOL threaded; /* trusted multi-THREAD publication, not a new PROCESS */
    BOOL child_usage_at_wait; /* accounting policy, independent of controller refs */
#if CONF_WITH_X86_64_MEMTEST
    BOOL test_controller_first;
#endif
    KASPACE *clone_compat;
    UBYTE clone_maps;
    void *clone_startup;
    PD *clone_controller_pd; /* pinned allocation, scheduler-root continuation */
#if CONF_WITH_PRIVATE_CLONE
    BOOL clone_controller_borrowed; /* independent-VM controller mapping */
#endif
    UQUAD clone_controller_gen;
    KPROC *clone_controller_identity; /* owning if the root is tracked */
    BOOL clone_identity_only; /* no executable context/startup contract yet */
    BOOL clone_top_stack; /* private fork snapshot owns its inherited top stack */
    BOOL completion_pending;
    UWORD pending_status;
    PD *creator;                /* who made the basepage (Pexec() modes 3, 5, 7) */
    PD *async_parent;           /* stable controller for exit, not logical PPID */
    PROG_LAYOUT layout;          /* the program to map private (built in, or loaded) */
    BOOL has_image;             /* ... if there is one */
#if CONF_WITH_ELF_SHARED
    BOOL image_backed;          /* image lives in file-backed private mappings */
#endif
#if CONF_WITH_IMAGE_POLICY_TEST
    KPROC_IMAGE_PREPARATION *image_preparation; /* borrowed exact construction */
    BOOL image_policy_only; /* projected metadata never mints image authority */
#endif
    BOOL legacy;                /* a classic PRG: its stack is in its TPA (KPROC_LEGACY_PRG) */
#if KPROC_LEGACY_PRG
    ULONG legacy_text_bytes;    /* trusted loader snapshot, never reread from user PD */
    BOOL legacy_text_recorded;
#if CONF_WITH_IMAGE_POLICY_TEST
    VADDR legacy_text_entry; /* recorded at the same authenticated loader boundary */
#endif
#endif
#if CONF_WITH_ELF_SHARED
    PROG_LAYOUT interpreter_layout;
    UQUAD interp_entry, interp_bytes;
#endif
    BOOL standard_entry;
    VADDR initial_rsp;
    ASPACE *pending_as;  /* borrowed from pending_space */
    KASPACE *pending_space; /* owning reference while the image is loaded */
                                /* at load time, with its image in it; the launch adopts it */
    BOOL lost;                  /* ... and the launch failed after adopting it: nothing to launch */
#if CONF_WITH_PRIVATE_CLONE
    struct private_image_snapshot *private_image; /* owned construction/runtime values */
#endif
    VADDR stack_size;           /* Psetlimit(): the stack's address space; 0: the default */
    VADDR stack_low;            /* the lowest stack page backed so far; 0: none */
    VADDR lim_core, lim_data;   /* Psetlimit(): total / allocatable memory in bytes; 0: no limit */
    VADDR entry;                /* its entry point once loaded, else 0 */
    VADDR stack_top;            /* its private stack's top once loaded, else 0 */
    ULONG ancestors;            /* basepage copies on its read-only ancestors page */
    PADDR kstack_phys;          /* its kernel stack (system calls), 0 if none */
    uintptr_t kstack_top;       /* initial stack pointer of that stack */
    struct {                    /* blocks of a child being launched from this */
        VADDR va, bytes;        /* process, mapped supervisor-only into its */
        UQUAD generation, reservation; /* authenticated incarnation and view birth */
    } borrowed[KPROC_BORROWS];  /* address space until they are freed */
    KPROC *next;
};

#if CONF_WITH_PRIVATE_CLONE
/* Values and a fresh ledger, never source allocations, loader recipes or pins.
 * The PROCESS owns this draft through abort, then retains its logical VAs. */
struct private_image_snapshot {
    BOOL committed,has_image,legacy,top_stack;
#if CONF_WITH_IMAGE_POLICY_TEST
    BOOL policy_only;
#endif
    VADDR basepage,environment,basepage_bytes,environment_bytes,stack_size,stack_low,stack_top,entry;
    UQUAD basepage_birth,environment_birth;
    PROG_LAYOUT layout;
#if KPROC_LEGACY_PRG
    ULONG text_bytes;
    BOOL text_recorded;
    VADDR text_entry;
#endif
#if CONF_WITH_ELF_SHARED
    PROG_LAYOUT interpreter;
    UQUAD interp_entry,interp_bytes;
    BOOL image_backed;
#endif
    BOOL standard_entry;
    VADDR initial_rsp;
};
static void private_image_commit(KPROC *target);
static LONG back_user_range(KPROC *,VADDR,ULONG,BOOL,BOOL *);
#endif
static LONG user_operation_begin(KPROC_USER_COPY *,PD *,VADDR,ULONG,BOOL,BOOL);

static KPROC *kproc_list;
#if CONF_WITH_PRIVATE_CLONE_TEST
static ULONG mapping_wait_count;
static UQUAD mapping_pause_actor;
ULONG kproc_test_mapping_wait_count(void) { return mapping_wait_count; }
VADDR kproc_test_contended_allocation(void)
{
    VADDR result;
    if (mapping_pause_actor || !ksched_exit_thread(run) || !ksched_context_id()) return 0;
    mapping_pause_actor=ksched_context_id();
    result=kproc_uheap_alloc(run,3*USER_PAGE_SIZE);
    mapping_pause_actor=0;
    return result;
}
#endif
static BOOL mapping_idle(void *space) { return !kaspace_mutation_busy(space); }
static BOOL mapping_wait_idle(KASPACE *space)
{
    KASPACE *retained;
    BOOL ready=TRUE;
    if (!kaspace_mutation_busy(space)) return TRUE;
    retained=kaspace_share(space);
    if (!retained) return FALSE;
    while (kaspace_mutation_busy(space)) {
        if (kaspace_mutation_reentrant(space)) { ready=FALSE;break; }
#if CONF_WITH_PRIVATE_CLONE_TEST
        if (mapping_wait_count==0xffffffffUL) panic("mapping wait counter exhausted");
        mapping_wait_count++;
#endif
        if (!ksched_wait_ready(mapping_idle,space)) { ready=FALSE;break; }
    }
    kaspace_put(retained);
    return ready;
}
#if !CONF_WITH_MMAP
typedef struct { KPROC *process; KASPACE *space; } MAPPING_MUTATION;
#endif
static BOOL mapping_open(PD *pd,MAPPING_MUTATION *mutation)
{
    KPROC *p=kproc_retain(pd);
    KASPACE *space=p?kaspace_share(p->active_space):NULL;
    if (!space || !mapping_wait_idle(space) || kproc_live_pd(p)!=pd || p->active_space!=space ||
        !kaspace_mutation_begin(space)) {
        kaspace_put(space);kproc_release(p);return FALSE;
    }
    mutation->process=p;mutation->space=space;
    return TRUE;
}
static void mapping_close(MAPPING_MUTATION *mutation)
{
    kaspace_mutation_end(mutation->space);
    kaspace_put(mutation->space);kproc_release(mutation->process);
    mutation->space=NULL;mutation->process=NULL;
}
#if CONF_WITH_SAVED_RETURN
BOOL kproc_has_aspace_peer(const KPROC *source)
{
    KPROC *p;
    if (!source || !source->active_space) return TRUE;
    for (p = kproc_list; p; p = p->next)
        if (p != source && p->active_space && p->active_space == source->active_space)
            return TRUE;
    return FALSE;
}
#endif
static UQUAD last_completion_order; /* Serialized terminal publication, not IRQ producer state. */
static KPROC *retired_processes; /* identities retained after removal from lookup */
#if CONF_WITH_SIGNALS
static BOOL request_signal_exit(KPROC *process, WORD signal);
static UQUAD last_job_group;
static KPROC *kproc_find(PD *pd);
#endif

#if CONF_WITH_SIGNALS
KSIGNAL_PROCESS *kproc_signals(KPROC *process)
{
    return &process->signals;
}

static BOOL job_owns_group(const KPROC *process)
{
    return process && process->pd && !process->completed && process->disposal_state == PROCESS_LIVE;
}

static BOOL job_live(const KPROC *process)
{
    return job_owns_group(process) && process->aspace && (process->started || process->job_published);
}

void kproc_job_publish(KPROC *process)
{
    KOWNER_GUARD guard;
    kowner_enter(&guard,KOWNER_PROCESS);
    if (process) process->job_published = TRUE;
    kowner_leave(&guard);
}

KPROC_JOB kproc_job(const KPROC *process)
{
    return process ? process->job : (KPROC_JOB){0};
}

KPROC_JOB kproc_current_job(void)
{
    return kproc_job(kproc_find(run));
}

BOOL kproc_job_stopped(const KPROC *process)
{
    return job_live(process) && process->job_stopped && !kproc_group_status(process,NULL);
}

static void job_change_state(KPROC *process, WORD signal)
{
    BOOL stopped = signal != MINT_SIGCONT;
    KPROC *parent = process->parent_identity;

    if (stopped == process->job_stopped) return;
    process->job_stopped = stopped;
    process->job_wait = stopped ? PTOS_WAIT_STOPPED(signal) : PTOS_WAIT_RESUMED;
    process->job_change++;
    ksched_job_changed();
    if (job_live(parent) && !process->suppress_child_exit)
        ksignal_child_change(parent);
}

void kproc_job_transition(KPROC *process, WORD signal)
{
    KOWNER_GUARD guard;
    kowner_enter(&guard,KOWNER_PROCESS);
    if (job_live(process)) job_change_state(process,signal);
    kowner_leave(&guard);
}

UWORD kproc_job_wait_status(const KPROC *process, WORD options, UQUAD *change)
{
    UWORD status = job_live(process) ? process->job_wait : 0;
    if (change) *change = process ? process->job_change : 0;
    if (status == PTOS_WAIT_RESUMED) return options & PTOS_WAIT_CONTINUED ? status : 0;
    return options & PTOS_WAIT_UNTRACED ? status : 0;
}

void kproc_job_wait_consume(KPROC *process, UQUAD change)
{
    if (process->job_change == change) process->job_wait = 0;
}

/* A group is orphaned if it has no parent outside the group in its session.
 * The optional old membership reconstructs the state before one mutation. */
static BOOL job_orphaned(UQUAD group, const KPROC *changed, const KPROC_JOB *old)
{
    const KPROC *member;
    for (member = kproc_list; member; member = member->next) {
        const KPROC_JOB *m = member == changed ? old : &member->job;
        const KPROC *parent = member->parent_identity;
        const KPROC_JOB *p;
        if (!(job_live(member) || member == changed) || m->group != group ||
            !(job_live(parent) || (parent && parent == changed))) continue;
        p = parent == changed ? old : &parent->job;
        if (p->session == m->session && p->group != group) return FALSE;
    }
    return TRUE;
}

static BOOL job_stop_signal(WORD signal)
{
    return signal == MINT_SIGSTOP || signal == MINT_SIGTSTP ||
           signal == MINT_SIGTTIN || signal == MINT_SIGTTOU;
}

static void job_resume_pending(KPROC *target)
{
    ULONG pending = target->signals.pending;
    WORD signal;
    KTHREAD *member;

    for (signal = 1; pending && signal < MINT_NSIG; signal++) {
        ULONG bit = 1UL << signal;
        if (!(pending & bit)) continue;
        pending &= ~bit;
        for (member = target->threads; member; member = *kthread_next_link(member))
            if ((!target->started || kthread_is_executing(member)) &&
                ksignal_fatal_unmasked(member,signal) &&
                request_signal_exit(target,signal)) {
                ksched_irq_notify();
                return;
            }
    }
}

LONG kproc_signal_process_owned(KPROC *target, WORD signal)
{
    KTHREAD *member;
    BOOL eligible = FALSE, unmasked_default = FALSE;
    if (!job_live(target)) return EFILNF;
    for (member = target->threads; member; member = *kthread_next_link(member))
        if (!target->started || kthread_is_executing(member)) {
            eligible = TRUE;
            if (signal && ksignal_fatal_unmasked(member,signal)) {
                unmasked_default = TRUE;
                break;
            }
        }
    if (!eligible) return EFILNF;
    if (!signal || target->group_exiting) return E_OK;
    if (signal == MINT_SIGCONT) {
        BOOL stopped = target->job_stopped;
        ksignal_clear_job_stops(target);
        if (stopped) {
            job_change_state(target,signal);
            job_resume_pending(target);
        }
    }
    if (job_stop_signal(signal)) kproc_signal_clear(target,MINT_SIGCONT);
    if (job_stop_signal(signal) && (signal == MINT_SIGSTOP || unmasked_default)) {
        if (signal == MINT_SIGSTOP || !job_orphaned(target->job.group,NULL,NULL))
            job_change_state(target,signal);
        return E_OK;
    }
    if (unmasked_default && (!target->job_stopped || signal == MINT_SIGKILL)) {
        if (!request_signal_exit(target,signal)) return EFILNF;
        ksched_irq_notify();
    } else {
        ksignal_post_process(target,signal);
    }
    return E_OK;
}

static void job_signal_group(UQUAD group, WORD signal)
{
    KPROC *target;
    if (group)
        for (target = kproc_list; target; target = target->next)
            if (target->job.group == group) (void)kproc_signal_process_owned(target,signal);
}

void kproc_job_signal_group(UQUAD group, WORD signal)
{
    KOWNER_GUARD guard;
    kowner_enter(&guard,KOWNER_PROCESS);
    job_signal_group(group,signal);
    kowner_leave(&guard);
}

static void job_check_orphan(UQUAD group, const KPROC *changed, const KPROC_JOB *old)
{
    KPROC *member;
    for (member = kproc_list; member; member = member->next)
        if (job_live(member) && member->job.group == group && member->job_stopped) {
            if (job_orphaned(group,NULL,NULL) && !job_orphaned(group,changed,old)) {
                job_signal_group(group,MINT_SIGHUP);
                job_signal_group(group,MINT_SIGCONT);
            }
            return;
        }
}

static void job_membership_changed(KPROC *process, const KPROC_JOB *old)
{
    KPROC *child;
    job_check_orphan(old->group,process,old);
    for (child = kproc_list; child; child = child->next)
        if (job_live(child) && child->parent_identity == process)
            job_check_orphan(child->job.group,process,old);
    ksched_job_changed();
}

BOOL kproc_job_default_stop(KPROC *process, WORD signal)
{
    BOOL stopped;
    KOWNER_GUARD guard;
    kowner_enter(&guard,KOWNER_PROCESS);
    stopped = job_live(process) && (signal == MINT_SIGSTOP || !job_orphaned(process->job.group,NULL,NULL));
    if (stopped) job_change_state(process,signal);
    kowner_leave(&guard);
    return stopped;
}

static BOOL job_can_signal(const KPROC *sender, const KPROC *target, WORD signal)
{
    KPROC_IDS a = sender->credentials.user, b = target->credentials.user;
    return !a.effective || a.real == b.real || a.real == b.saved ||
           a.effective == b.real || a.effective == b.saved ||
           (signal == MINT_SIGCONT && sender->job.session == target->job.session);
}

static KPROC *job_group_member(WORD pgid, BOOL include_unpublished)
{
    KPROC *member;
    for (member = kproc_list; member; member = member->next)
        if (member->job.pgid == pgid &&
            (include_unpublished ? job_owns_group(member) : job_live(member))) return member;
    return NULL;
}

UQUAD kproc_job_group(UQUAD session, WORD pgid)
{
    KPROC *member = job_group_member(pgid,FALSE);
    return member && member->job.session == session ? member->job.group : 0;
}

static BOOL job_new_session(KPROC *process)
{
    if (last_job_group == ~(UQUAD)0) return FALSE;
    process->job = (KPROC_JOB){process->number,++last_job_group,process->pid,process->pid};
    return TRUE;
}

BOOL kproc_job_new_session(KPROC *process)
{
    KOWNER_GUARD guard;
    BOOL done;
    kowner_enter(&guard,KOWNER_PROCESS);
    done = process && !process->started && job_new_session(process);
    kowner_leave(&guard);
    return done;
}

LONG kproc_job_control(WORD op, WORD pid, WORD pgid, BOOL legacy)
{
    KOWNER_GUARD guard;
    KPROC *caller, *target, *member;
    LONG result = legacy ? EFILNF : ESRCH;
    KPROC_JOB old;

    if ((!legacy && pid < 0) || (op == PTOS_JOB_SETPGID && pgid < 0)) return EINVAL;
    kowner_enter(&guard,KOWNER_PROCESS);
    caller = kproc_find(run);
    if (!job_live(caller)) { result = EACCDN; goto done; }
    target = caller;
    if (pid) {
        for (target = kproc_list; target; target = target->next)
            if (target->pid == pid && job_live(target)) break;
        if (!target) goto done;
    }
    if (legacy && target != caller && target->parent_identity != caller &&
        caller->credentials.user.effective &&
        caller->credentials.user.real != target->credentials.user.real) {
        result = EACCDN;
        goto done;
    }
    if (op == PTOS_JOB_GETSID || op == PTOS_JOB_GETPGID) {
        result = op == PTOS_JOB_GETSID ? target->job.sid : target->job.pgid;
        goto done;
    }
    result = legacy ? EACCDN : EPERM;
    old = target->job;
    if (op == PTOS_JOB_SETSID) {
        if (target != caller || job_group_member(caller->pid,TRUE)) goto done;
        if (!job_new_session(caller)) { result = EAGAIN; goto done; }
        result = caller->job.sid;
    } else if (op == PTOS_JOB_SETPGID) {
        if (!legacy && target != caller) {
            if (target->parent_identity != caller) { result = ESRCH; goto done; }
            if (target->exec_generation) { result = EACCDN; goto done; }
        }
        if (target->job.session != caller->job.session) goto done;
        if (!pgid) pgid = target->pid;
        if (target->job.sid == target->pid && (!legacy || pgid != old.pgid)) goto done;
        if (pgid == old.pgid) { result = pgid; goto done; }
        /* Prepared launches reserve their inherited group until published or discarded. */
        member = job_group_member(pgid,TRUE);
        if (member) {
            if (member->job.session != old.session) goto done;
            target->job.group = member->job.group;
        } else {
            if (!legacy && pgid != target->pid) goto done;
            if (last_job_group == ~(UQUAD)0) { result = EAGAIN; goto done; }
            target->job.group = ++last_job_group;
        }
        result = target->job.pgid = pgid;
    } else {
        result = EINVAL;
        goto done;
    }
    job_membership_changed(target,&old);
done:
    kowner_leave(&guard);
    return result;
}

LONG kproc_job_background(WORD signal)
{
    KOWNER_GUARD guard;
    KPROC *process = kproc_find(run);
    LONG result = EGENRL;
    kowner_enter(&guard,KOWNER_PROCESS);
    if (job_live(process) && ksignal_background_allowed(ksched_exit_thread(run),signal))
        result = signal == MINT_SIGTTOU ? E_OK : EGENRL;
    else if (job_live(process) && !job_orphaned(process->job.group,NULL,NULL)) {
        job_signal_group(process->job.group,signal);
        result = EINTR;
    }
    kowner_leave(&guard);
    return result;
}

void kproc_signal_clear(KPROC *process, WORD signal)
{
    KTHREAD *member;
    ULONG keep = ~(1UL << signal);
    KOWNER_GUARD guard;

    kowner_enter(&guard, KOWNER_PROCESS);
    process->signals.pending &= keep;
    for (member = process->threads; member; member = *kthread_next_link(member))
        kthread_signals(member)->pending &= keep;
    kowner_leave(&guard);
}

LONG kproc_signal_pid(WORD pid, WORD signal)
{
    KPROC *caller, *target;
    KOWNER_GUARD guard;
    LONG result = EFILNF;

    if (signal < 0 || signal >= MINT_NSIG)
        return ERANGE;
    kowner_enter(&guard, KOWNER_PROCESS);
    caller = kproc_find(run);
    if (!job_live(caller)) { result = EACCDN; goto done; }
    for (target = kproc_list; target; target = target->next) {
        LONG status;
        if (!job_live(target) ||
            (pid > 0 && target->pid != pid) ||
            (!pid && target->job.group != caller->job.group) ||
            (pid < 0 && target->job.pgid != -(LONG)pid))
            continue;
        status = job_can_signal(caller,target,signal) ? kproc_signal_process_owned(target,signal) : EACCDN;
        if (status == E_OK || result == EFILNF) result = status;
    }
done:
    kowner_leave(&guard);
    return result;
}
#endif

/* KPROC records are kernel-only objects.  On x86-64 they live in the
 * growable kernel heap, so the number of processes is bounded by memory
 * and not by the fixed xmgetblk() pool; they are never GEMDOS memory. */
#if CONF_WITH_KHEAP
#define KPROC_ALLOC()   ((KPROC *)kalloc(sizeof(KPROC)))
#define KPROC_FREE(k)   kfree(k)
#else
#define KPROC_ALLOC()   MGET(KPROC)
typedef char KPROC_POOL_PAYLOAD_FITS[sizeof(KPROC) <= OSM_PAYLOAD_BYTES ? 1 : -1];
#define KPROC_FREE(k)   xmfreblk(k)
#endif

#define KPROC_PID_MAX   32767
static WORD last_pid;
static UQUAD last_process_number;
#if CONF_WITH_X86_64_MEMTEST
static UWORD test_pid_candidates;
void kproc_test_pid_search(WORD previous, UWORD candidates)
{
    last_pid = previous;
    test_pid_candidates = candidates;
}
#endif

/* a process id no record has */
static WORD new_pid(void)
{
    KPROC *k;
    WORD pid;
    UWORD attempts, limit = KPROC_PID_MAX;

#if CONF_WITH_X86_64_MEMTEST
    if (test_pid_candidates) limit = test_pid_candidates;
#endif
    for (attempts = 0; attempts < limit; attempts++) {
        last_pid = (last_pid >= KPROC_PID_MAX) ? 1 : last_pid + 1;
        pid = last_pid;
        for (k = kproc_list; k; k = k->next)
            if (k->pid == pid
#if CONF_WITH_SIGNALS
                || k->job.sid == pid || k->job.pgid == pid
#endif
            )
                break;
        if (!k)
            for (k = retired_processes; k; k = k->next)
                if (k->pid == pid
#if CONF_WITH_SIGNALS
                    || k->job.pgid == pid
#endif
                )
                    break;
        if (!k
            && !ksched_pid_reserved(pid)
        ) return pid;
    }
    return 0;                    /* all candidates are reserved */
}

static KPROC *kproc_find(PD *pd)
{
    KPROC *kproc;

    for (kproc = kproc_list; kproc; kproc = kproc->next)
        if (kproc->pd == pd)
            return kproc;
    return NULL;
}

BOOL kproc_credentials(PD *pd, KPROC_CREDENTIALS *out)
{
    KOWNER_GUARD guard;
    KPROC *process;
    BOOL live;

    kowner_enter(&guard, KOWNER_PROCESS);
    process = kproc_find(pd);
    live = kproc_live_pd(process) != NULL;
    if (live)
        *out = process->credentials;
    kowner_leave(&guard);
    return live;
}

UWORD kproc_effective_uid(PD *pd)
{
    KPROC_CREDENTIALS credentials;

    return kproc_credentials(pd, &credentials) ? credentials.user.effective : 0;
}

/* Authorize both changes against the old credentials before committing any
 * of them. The real and saved IDs can restore the effective identity, but
 * only effective UID 0 authorizes arbitrary UID and GID changes. */
static LONG set_process_ids(PD *pd, BOOL group, UWORD real, UWORD effective, BOOL replace_all)
{
    KOWNER_GUARD guard;
    KPROC *process;
    LONG result = EACCDN;

    kowner_enter(&guard, KOWNER_PROCESS);
    process = kproc_find(pd);
    if (kproc_live_pd(process)) {
        KPROC_IDS *ids = group ? &process->credentials.group : &process->credentials.user;
        BOOL root = process->credentials.user.effective == 0;

        if (replace_all) {
            if (root || real == ids->real) {
                *ids = (KPROC_IDS){ real, real, real };
                result = real;
            }
        } else if ((real == KPROC_ID_UNCHANGED || root ||
                    real == ids->real || real == ids->effective) &&
                   (effective == KPROC_ID_UNCHANGED || root || effective == ids->real ||
                    effective == ids->effective || effective == ids->saved)) {
            if (effective != KPROC_ID_UNCHANGED)
                ids->effective = effective;
            if (real != KPROC_ID_UNCHANGED) {
                ids->real = real;
                ids->saved = ids->effective;
            }
            result = E_OK;
        }
    }
    kowner_leave(&guard);
    return result;
}

LONG kproc_set_id(PD *pd, BOOL group, UWORD id)
{
    return set_process_ids(pd, group, id, id, TRUE);
}

LONG kproc_set_ids(PD *pd, BOOL group, UWORD real, UWORD effective)
{
    return set_process_ids(pd, group, real, effective, FALSE);
}

LONG kproc_set_groups(PD *pd, UWORD count, const UWORD *groups)
{
    KOWNER_GUARD guard;
    KPROC *process;
    LONG result = EACCDN;

    if (count > KPROC_GROUPS_MAX)
        return ERANGE;
    kowner_enter(&guard, KOWNER_PROCESS);
    process = kproc_find(pd);
    if (kproc_live_pd(process) && !process->credentials.user.effective) {
        memcpy(process->credentials.groups, groups, count * sizeof(*groups));
        process->credentials.group_count = count;
        result = count;
    }
    kowner_leave(&guard);
    return result;
}

LONG kproc_set_umask(PD *pd, UWORD mask)
{
    KOWNER_GUARD guard;
    KPROC *process;
    LONG previous = EACCDN;

    kowner_enter(&guard, KOWNER_PROCESS);
    process = kproc_find(pd);
    if (kproc_live_pd(process)) {
        previous = process->credentials.umask;
        process->credentials.umask = mask & 0777;
    }
    kowner_leave(&guard);
    return previous;
}

static void save_effective_ids(KPROC *process)
{
    process->credentials.user.saved = process->credentials.user.effective;
    process->credentials.group.saved = process->credentials.group.effective;
}

static void inherit_launch_credentials(KPROC *child, PD *parent)
{
    KOWNER_GUARD guard;
    KPROC *source;

    kowner_enter(&guard, KOWNER_PROCESS);
    source = kproc_find(parent);
    if (!child->started && source != child) {
        child->credentials = kproc_live_pd(source) ? source->credentials : (KPROC_CREDENTIALS){ 0 };
#if CONF_WITH_SIGNALS
        if (source && source->job.session) child->job = source->job;
#endif
        save_effective_ids(child);
    }
    kowner_leave(&guard);
}

KSCHED_CLEANUP_STATE *kproc_legacy_cleanup(PD *pd, UQUAD *identity)
{
    KPROC *process = pd ? kproc_find(pd) : NULL;

    if (identity) *identity = process ? process->number : 0;
    return process ? &process->legacy_cleanup : NULL;
}

#if ARCH_M68K
static int trap_handler_slot(ULONG trap)
{
    if (trap <= PTOS_TRAP_LAST)
        return trap;
    if (trap >= PTOS_LINE_A_FIRST && trap <= PTOS_LINE_A_LAST)
        return 16 + (trap - PTOS_LINE_A_FIRST);
    if (trap >= PTOS_LINE_F_FIRST && trap <= PTOS_LINE_F_LAST)
        return 32 + (trap - PTOS_LINE_F_FIRST);
    if (trap == PTOS_TRAP_VIRTUAL_SUPER)
        return 48;
    return -1;
}

LONG kproc_set_unimpl(ULONG trap, VADDR handler)
{
    int slot = trap_handler_slot(trap);
    KOWNER_GUARD guard;
    KPROC *p;
    LONG previous = EACCDN;

    if (slot < 0) return EINVAL;
    if (handler && ((handler & 1) || !kproc_validate_user_exec(handler)))
        return EIMBA;

    kowner_enter(&guard, KOWNER_PROCESS);
    p = kproc_find(run);
    if (kproc_live_pd(p)) {
        previous = (LONG)p->trap_handlers[slot];
        p->trap_handlers[slot] = handler;
    }
    kowner_leave(&guard);
    return previous;
}


VADDR kproc_unimpl_handler(UWORD trap)
{
    int slot = trap_handler_slot(trap);
    KOWNER_GUARD guard;
    KPROC *p;
    VADDR handler = 0;

    kowner_enter(&guard, KOWNER_PROCESS);
    p = kproc_find(run);
    if (slot >= 0 && kproc_live_pd(p))
        handler = p->trap_handlers[slot];
    kowner_leave(&guard);
    return handler;
}
#endif

ULONG kproc_count(void)
{
    ULONG n = 0;
    KPROC *kproc;

    for (kproc = kproc_list; kproc; kproc = kproc->next)
        n++;
    return n;
}

/* Caller supplies PROCESS-owner serialization. This is not an SMP atomic. */
static BOOL process_number_next(UQUAD *previous, UQUAD *number)
{
    if (*previous == ~(UQUAD)0) return FALSE;
    *number = *previous + 1;
    *previous = *number;
    return TRUE;
}
#if CONF_WITH_X86_64_MEMTEST
BOOL kproc_test_number_next(UQUAD *previous, UQUAD *number)
{
    return process_number_next(previous, number);
}
UQUAD kproc_test_number_cursor(UQUAD replacement)
{
    UQUAD previous=last_process_number;
    last_process_number=replacement;
    return previous;
}
#endif

static BOOL kproc_create_owned(KPROC *kproc,PD *pd)
{
    kproc->references = 1;       /* the live lookup owns this reference */
    kproc->pd = pd;
    kproc->pid = new_pid();
    if (!kproc->pid) {
        return FALSE;
    }
    if (!process_number_next(&last_process_number, &kproc->number)) {
        return FALSE;
    }
#if CONF_WITH_SIGNALS
    if (!job_new_session(kproc)) return FALSE;
#endif
    kproc->start_tick = (ULONG)hz_200;
    /* Take over the tables the basepage may already hold; from now on the
     * basepage's own copies are unused, and cleared so no stale value is
     * mistaken for state. */
    memcpy(kproc->uft, pd->p_uft, sizeof kproc->uft);
    memcpy(kproc->curdir, pd->p_curdir, sizeof kproc->curdir);
    kproc->curdrive = pd->p_curdrv;
    if (!process_files_init(&kproc->files,kproc,kproc->uft)) {
        return FALSE;
    }
    bzero(pd->p_uft, sizeof pd->p_uft);
    bzero(pd->p_curdir, sizeof pd->p_curdir);
    /* Snapshot bounds before ring 3 can modify the public basepage. */
    kproc->env_start = USERPTR_TO_PTR(pd->p_env);
    kproc->env_end = kproc->env_start +
                     procmem_size(kproc->env_start);
    kproc->env_gen = procmem_gen(kproc->env_start);
    kproc->tpa_gen = procmem_gen(pd);
    kproc->user_start = (UBYTE *)pd;
    kproc->user_end = USERPTR_TO_PTR(pd->p_hitpa);
    /* The basepage is writable by whoever holds it until launch, so the
     * snapshot is the only trusted bound: the TPA must lie within the one
     * allocation the basepage sits at the start of, whatever p_hitpa says. */
    {
        UBYTE *alloc_end = kproc->user_start +
                           procmem_size(kproc->user_start);

        if (kproc->user_end > alloc_end || kproc->user_end < kproc->user_start)
            kproc->user_end = alloc_end;
    }
    kproc->next = kproc_list;
    kproc_list = kproc;
    return TRUE;
}

BOOL kproc_create(PD *pd)
{
    KPROC *process;
    BOOL created,exists;
    KOWNER_GUARD guard; kowner_enter(&guard,KOWNER_PROCESS);
    exists=kproc_find(pd)!=NULL;
    kowner_leave(&guard);
    if(exists)return TRUE;
    process=KPROC_ALLOC();if(!process)return FALSE;
    bzero(process,sizeof(*process));
    if (!process_files_prepare(&process->files, pd)) {
        process_files_discard_unpublished(&process->files);
        KPROC_FREE(process);
        return FALSE;
    }
    kowner_enter(&guard,KOWNER_PROCESS);
    exists=kproc_find(pd)!=NULL;
    created=!exists && kproc_create_owned(process,pd);
    kowner_leave(&guard);
    if (!created) {
        kowner_assert_unlocked();
        process_files_discard_unpublished(&process->files);
        KPROC_FREE(process);
    }
    return exists || created;
}

#if CONF_WITH_X86_64_MEMTEST
ULONG kproc_test_child_ticks(const KPROC *process) { return process->child_ticks; }
void kproc_test_age_unstarted(KPROC *process, ULONG ticks)
{
    if (process->started) panic("test cannot age an executing process");
    process->start_tick = (ULONG)hz_200 - ticks;
}
KASPACE *kproc_test_retain_pending(PD *pd)
{
    KPROC *process = kproc_find(pd);
    return process ? kaspace_share(process->pending_space) : NULL;
}
KASPACE *kproc_test_retain_active(PD *pd)
{
    KPROC *process = kproc_find(pd);
    return process ? kaspace_share(process->active_space) : NULL;
}
BOOL kproc_test_share_active(PD *pd, KASPACE *space)
{
    KPROC *process = kproc_find(pd);
    KASPACE *shared;
    KASPACE_MEMBER *member=NULL;
    if (!process || process->active_space || process->pending_space)
        return FALSE;
    if (kaspace_member_new(space,process->number,process,&member)) return FALSE;
    shared = kaspace_share(space);
    if (!shared)
        { kaspace_member_release(&member);return FALSE; }
    process->mapping_members=member;
    process->allocation_scope=kaspace_member_scope(member);
    process->active_space = shared;
    process->aspace = kaspace_backend(shared);
    return TRUE;
}
#endif

static KPROC *kproc_reference_owned(KPROC *process)
{
    if (!process || process->references == ~(ULONG)0) return NULL;
    process->references++;
    return process;
}
static KPROC *kproc_reference(KPROC *process)
{
    KOWNER_GUARD owner_guard; kowner_enter(&owner_guard,KOWNER_PROCESS);
    KPROC * result=kproc_reference_owned(process);
    kowner_leave(&owner_guard);
    return result;
}

static KPROC *kproc_retain_identity_owned(KPROC *process)
{
    if (!process || !process->references) return NULL;
    return kproc_reference(process);
}
KPROC *kproc_retain_identity(KPROC *process)
{
    KOWNER_GUARD owner_guard; kowner_enter(&owner_guard,KOWNER_PROCESS);
    KPROC * result=kproc_retain_identity_owned(process);
    kowner_leave(&owner_guard);
    return result;
}
struct process_exec_handle **kproc_exec_handles(KPROC *owner)
{
    return owner && !owner->retired ? &owner->exec_handles : NULL;
}
UQUAD kproc_exec_close_sequence(const KPROC *owner)
{
    KSCHED_WAIT_OBSERVATION observation;
    ksched_sequence_observe(&owner->exec_closes,&observation);
    return observation.value;
}
void kproc_publish_exec_close(KPROC *owner)
{
    ksched_wake_sequence(&owner->exec_closes);
#if CONF_WITH_CUIS
    fpoll_notify();
#endif
}
static BOOL kproc_exec_commit_begin_owned(KPROC *owner)
{
    if (!kproc_live_pd(owner) || owner->user_copies || owner->exec_committing
#if CONF_WITH_EXEC_REPLACE
        || owner->exec_replacement_ticket
#endif
        ) return FALSE;
    owner->exec_committing = TRUE;
    return TRUE;
}
BOOL kproc_exec_commit_begin(KPROC *owner)
{
    KOWNER_GUARD owner_guard; kowner_enter(&owner_guard,KOWNER_PROCESS);
    BOOL result=kproc_exec_commit_begin_owned(owner);
    kowner_leave(&owner_guard);
    return result;
}
static void kproc_exec_commit_end_owned(KPROC *owner)
{
    if (!owner || !owner->exec_committing) panic("PROCESS launch selection ownership lost");
    owner->exec_committing = FALSE;
}
void kproc_exec_commit_end(KPROC *owner)
{
    KOWNER_GUARD owner_guard; kowner_enter(&owner_guard,KOWNER_PROCESS);
    kproc_exec_commit_end_owned(owner);
    kowner_leave(&owner_guard);
}


static KPROC *kproc_retain_owned(PD *pd)
{
    return kproc_reference(kproc_find(pd));
}
KPROC *kproc_retain(PD *pd)
{
    KOWNER_GUARD owner_guard; kowner_enter(&owner_guard,KOWNER_PROCESS);
    KPROC * result=kproc_retain_owned(pd);
    kowner_leave(&owner_guard);
    return result;
}

UQUAD kproc_ref_number(const KPROC *process)
{
    return process ? process->number : 0;
}

LONG kproc_identity_info(PD *caller, PROCESS_IDENTITY *info)
{
    KPROC *process;
    UQUAD number = (UQUAD)info->number_low | ((UQUAD)info->number_high << 32);
    if (info->selector == PROCESS_IDENTITY_CURRENT) {
        if (number || info->pid) return EINVAL;
        process = kproc_find(caller);
    } else {
        if (info->selector == PROCESS_IDENTITY_NUMBER) {
            if (!number || info->pid) return EINVAL;
        } else if (info->selector == PROCESS_IDENTITY_PID) {
            if (number || info->pid <= 0 || info->pid > 32767) return EINVAL;
        } else return EINVAL;
        for (process = kproc_list; process; process = process->next)
            if (info->selector == PROCESS_IDENTITY_NUMBER ? process->number == number :
                process->pid == info->pid) break;
        if (!process)
            for (process = retired_processes; process; process = process->next)
                if (info->selector == PROCESS_IDENTITY_NUMBER ? process->number == number :
                    process->pid == info->pid) break;
    }
    if (!process) return ESRCH;
    process = kproc_reference(process);
    if (!process) return ENSMEM;
    info->number_low = (ULONG)process->number;
    info->number_high = (ULONG)(process->number >> 32);
    info->pid = process->pid;
    info->selector = PROCESS_IDENTITY_CURRENT;
    kproc_release(process);
    return E_OK;
}

static BOOL kproc_unreference(KPROC *process)
{
    KPROC **link;
    if (!process)
        return FALSE;
    if (!process->references)
        panic("kproc_release: reference underflow");
    if (process->references > 1) {
        process->references--;
        return FALSE;
    }
    for (link = &kproc_list; *link; link = &(*link)->next)
        if (*link == process)
            panic("kproc_release: final live reference");
    if (process->pd)
        panic("kproc_release: final live reference");
    /* Only the live lookup owns its reference; final release is retired. */
    for (link = &retired_processes; *link; link = &(*link)->next)
        if (*link == process) {
            *link = process->next;
            process->references=0;
            return TRUE;
        }
    panic("kproc_release: unregistered final reference");
}

void kproc_release(KPROC *process)
{
    KOWNER_GUARD guard; kowner_enter(&guard,KOWNER_PROCESS);
    BOOL retired=kproc_unreference(process);
    kowner_leave(&guard);
    if(retired) { kowner_assert_unlocked();KPROC_FREE(process); }
}

WORD kproc_ref_pid(const KPROC *process) { return process ? process->pid : 0; }
BOOL kproc_ref_has_basepage(const KPROC *process) { return process && process->pd != NULL; }
static BOOL kproc_ref_status_owned(const KPROC *process, UWORD *status)
{
    if (!process || !process->completed) return FALSE;
    if (status) *status = process->exit_status;
    return TRUE;
}
BOOL kproc_ref_status(const KPROC *process, UWORD *status)
{
    KOWNER_GUARD owner_guard; kowner_enter(&owner_guard,KOWNER_PROCESS);
    BOOL result=kproc_ref_status_owned(process,status);
    kowner_leave(&owner_guard);
    return result;
}
static BOOL completion_flag(const BOOL *flag)
{
    return *(const volatile BOOL *)flag; /* Single-copy IRQ observation, not SMP acquire. */
}
BOOL kproc_ref_terminal(const KPROC *process)
{
    return process && completion_flag(&process->observer_ready);
}
static UQUAD kproc_ref_exec_generation_owned(const KPROC *process)
{
    /* Owner exclusion serializes this on the cooperative CPU. The only
     * producer is the authenticated Pexec(200) commit on the scheduler root. */
    return process?*(const volatile UQUAD *)&process->exec_generation:0;
}
UQUAD kproc_ref_exec_generation(const KPROC *process)
{
    KOWNER_GUARD owner_guard; kowner_enter(&owner_guard,KOWNER_PROCESS);
    UQUAD result=kproc_ref_exec_generation_owned(process);
    kowner_leave(&owner_guard);
    return result;
}
#if CONF_WITH_EXEC_REPLACE
BOOL kproc_exec_generation_capacity(const KPROC *process)
{
    return process && process->exec_generation != ~(UQUAD)0;
}
static void kproc_exec_generation_advance_owned(KPROC *process)
{
    /* Capacity was checked while failure was still allowed; never wraps. */
    if (!kproc_exec_generation_capacity(process))
        panic("exec generation exhausted after commit");
    *(volatile UQUAD *)&process->exec_generation = process->exec_generation + 1;
}
void kproc_exec_generation_advance(KPROC *process)
{
    KOWNER_GUARD owner_guard; kowner_enter(&owner_guard,KOWNER_PROCESS);
    kproc_exec_generation_advance_owned(process);
    kowner_leave(&owner_guard);
}
#endif
static void kproc_publish_observers_owned(KPROC *process)
{
    /* Completion data may precede teardown. Only the finalizer/scheduler which
     * owns terminal publication may expose readiness, after resource release
     * and (for managed tasks) the existing public-wait state transition. */
    if (!process || !process->retired) panic("observer publication before retirement");
    if (process->observer_ready) return;
    if (process->completed) {
        if (last_completion_order == ~(UQUAD)0)
            panic("PROCESS completion order exhausted"); /* Never wrap/recycle. */
        process->completion_order = ++last_completion_order;
    }
    __asm__ volatile ("" : : : "memory");
    process->observer_ready = TRUE;
#if CONF_WITH_SIGNALS
    if (process->completed && process->signal_parent) {
        KPROC *parent;
        for (parent = kproc_list; parent; parent = parent->next)
            if (parent->number == process->signal_parent) {
                if (kproc_live_pd(parent))
                    ksignal_post_process(parent, MINT_SIGCHLD);
                break;
            }
        process->signal_parent = 0;
    }
#endif
    fpoll_notify();
}
void kproc_publish_observers(KPROC *process)
{
    KOWNER_GUARD owner_guard; kowner_enter(&owner_guard,KOWNER_PROCESS);
    kproc_publish_observers_owned(process);
    kowner_leave(&owner_guard);
}
static BOOL kproc_ref_completion_owned(const KPROC *process, PROCESS_COMPLETION *out)
{
    PROCESS_COMPLETION snapshot;
    if (!process || !out) return FALSE;
    snapshot.number_low = (ULONG)process->number;
    snapshot.number_high = (ULONG)(process->number >> 32);
    snapshot.pid = process->pid;
    snapshot.kind = PROCESS_COMPLETION_NONE;
    snapshot.status = 0;
    snapshot.signal = 0;
    snapshot.order_low = snapshot.order_high = 0;
    if (completion_flag(&process->observer_ready)) {
        __asm__ volatile ("" : : : "memory");
        snapshot.order_low = (ULONG)process->completion_order;
        snapshot.order_high = (ULONG)(process->completion_order >> 32);
    }
    if (completion_flag(&process->completed)) {
        __asm__ volatile ("" : : : "memory");
        snapshot.state = PROCESS_COMPLETED;
        snapshot.kind = process->exit_signal ? PROCESS_COMPLETION_SIGNAL : PROCESS_COMPLETION_NORMAL;
        if (process->exit_signal) snapshot.signal = process->exit_signal;
        else snapshot.status = process->exit_status;
    } else if (completion_flag(&process->observer_ready)) snapshot.state = PROCESS_ABANDONED;
    else snapshot.state = process->started ? PROCESS_RUNNING : PROCESS_UNSTARTED;
    *out = snapshot;
    return TRUE;
}
BOOL kproc_ref_completion(const KPROC *process, PROCESS_COMPLETION *out)
{
    KOWNER_GUARD owner_guard; kowner_enter(&owner_guard,KOWNER_PROCESS);
    BOOL result=kproc_ref_completion_owned(process,out);
    kowner_leave(&owner_guard);
    return result;
}
static void kproc_note_fault_owned(PD *pd, WORD signal)
{
    KPROC *process = kproc_find(pd);
    if (process && !process->completed && !process->exit_signal && signal > 0)
        process->exit_signal = signal;
}
void kproc_note_fault(PD *pd, WORD signal)
{
    KOWNER_GUARD owner_guard; kowner_enter(&owner_guard,KOWNER_PROCESS);
    kproc_note_fault_owned(pd,signal);
    kowner_leave(&owner_guard);
}
static void kproc_complete_owned(PD *pd, UWORD status)
{
    KPROC *process = kproc_find(pd);
    if (process && !process->completed) {
#if CONF_WITH_SIGNALS
        ksignal_cancel_timers(&process->signals);
#endif
        process->exit_status = status;
        __asm__ volatile ("" : : : "memory"); /* Publish payload before the IRQ-visible flag. */
        process->completed = TRUE;
    }
}
void kproc_complete(PD *pd, UWORD status)
{
    KOWNER_GUARD owner_guard; kowner_enter(&owner_guard,KOWNER_PROCESS);
    kproc_complete_owned(pd,status);
    kowner_leave(&owner_guard);
}

static KPROC *kproc_retain_live_owned(KPROC *process)
{
    if (!process || !process->pd || process->completed ||
        process->disposal_state != PROCESS_LIVE || process->references == ~(ULONG)0)
        return NULL;
    process->references++;
    return process;
}
KPROC *kproc_retain_live(KPROC *process)
{
    KOWNER_GUARD owner_guard; kowner_enter(&owner_guard,KOWNER_PROCESS);
    KPROC * result=kproc_retain_live_owned(process);
    kowner_leave(&owner_guard);
    return result;
}

PD *kproc_live_pd(const KPROC *process)
{
    return process && !process->completed && process->disposal_state == PROCESS_LIVE ? process->pd : NULL;
}

/* Resolve the current PROCESS after preparing the writable result. Publish a
 * new binding only after successful copyout, while the PROCESS is retained. */
LONG kproc_pinfo(long op, VADDR address, unsigned long size)
{
    struct pinfo_runtime info = { 0 };
    KPROC_USER_COPY out = { 0 };
    KPROC *p;
    BOOL bind;
    LONG rc;

    if (op == PINFO_CURRENT_TID) {
        if (address || size) return EINVAL;
        return kthread_tid(ksched_exit_thread(run));
    }
#if ARCH_M68K
    if (op == PINFO_AES_CONTEXT_GET || op == PINFO_AES_CONTEXT_SET) {
        if (size || address >= USER_VA_LIMIT || (op == PINFO_AES_CONTEXT_GET && address))
            return EINVAL;
        p = kproc_retain(run);
        if (!p) return EACCDN;
        if (op == PINFO_AES_CONTEXT_SET) {
            p->aes_context = address;
            rc = E_OK;
        } else {
            rc = (LONG)p->aes_context;
        }
        kproc_release(p);
        return rc;
    }
#endif
    if (op != PINFO_RUNTIME_GET && op != PINFO_RUNTIME_REGISTER && op != PINFO_RUNTIME_BIND)
        return EINVFN;
    if (size != sizeof(info))
        return EINVAL;
    if (!address)
        return EIMBA;
    if (op != PINFO_RUNTIME_GET) {
        rc = kproc_copy_from_user_checked(&info, address, sizeof(info));
        if (rc)
            return rc;
        if (!info.image_base || !info.inherit_bytes || info.inherit_bytes > PINFO_RUNTIME_BYTES)
            return EINVAL;
    }
    rc = kproc_user_copy_begin(&out, address, sizeof(info), TRUE);
    if (rc)
        return rc;
    p = out.process;
    bind = op == PINFO_RUNTIME_BIND || (op == PINFO_RUNTIME_REGISTER && !p->runtime_source);
    if (!p->aspace)
        rc = EACCDN;
    else if (bind && !kproc_user_access(run, info.image_base, info.inherit_bytes, TRUE))
        rc = EIMBA;
    else {
        info.override_address = !bind && p->runtime_page ? (ULONG)p->runtime_source : 0;
        if (!kproc_user_copy_write(&out, &info))
            rc = EIMBA;
        else if (bind) {
            p->runtime_source = info.image_base;
            p->runtime_prefix = info.inherit_bytes;
            p->runtime_page = FALSE;
        } else if (op == PINFO_RUNTIME_REGISTER && p->runtime_page && !p->runtime_prefix) {
            p->runtime_prefix = info.inherit_bytes;
        }
    }
    kproc_user_copy_end(&out);
    return rc;
}

LONG kproc_clone_runtime_bytes(const KPROC *source, UWORD policy)
{
    if (policy == PROC_CONTEXT_PRIVATE && !source->runtime_page)
        return sizeof(PD);
    return USER_PAGE_SIZE + PINFO_RUNTIME_BYTES;
}

LONG kproc_clone_runtime(KPROC *target, KPROC *source, UWORD policy)
{
    VADDR page = (VADDR)(uintptr_t)target->pd + USER_PAGE_SIZE;
    ULONG copy = 0;
    LONG rc;

    target->runtime_prefix = source->runtime_prefix;
    if (policy == PROC_CONTEXT_PRIVATE && !source->runtime_page) {
        target->runtime_source = source->runtime_source; /* same VA in the COW image */
        return E_OK;
    }
    /* alloc_tpa supplied zeroed pages and holds a temporary supervisor
     * borrow in the source root. Copy only from a checked userspace mapping. */
    if (policy == PROC_CONTEXT_PRIVATE)
        copy = PINFO_RUNTIME_BYTES;
    else if (policy == PROC_CONTEXT_SHARED)
        copy = source->runtime_prefix;
    if (copy) {
        rc = kproc_copy_from_user_checked((void *)(uintptr_t)page, source->runtime_source, copy);
        if (rc)
            return rc;
    }
    target->runtime_source = page;
    target->runtime_page = TRUE;
    return E_OK;
}

LONG kproc_clone_inherit_identity(KPROC *target, KPROC *source)
{
    KPROC *parent;
    if (!kproc_clone_target_ready(target, NULL) || target->parent_identity ||
        !(parent = kproc_retain_live(source)))
        return EACCDN;
#if CONF_WITH_SIGNALS
    {
        LONG error = ksignal_clone_actions(&target->signals, &source->signals);
        if (error) {
            kproc_release(parent);
            return error;
        }
    }
#endif
#if CONF_WITH_PRIVATE_CLONE
    target->logical_context=TRUE;
    target->logical_basepage=source->logical_context?source->logical_basepage:(VADDR)(uintptr_t)source->user_start;
    target->logical_environment=source->logical_context?source->logical_environment:(VADDR)(uintptr_t)source->env_start;
    target->logical_bp_bytes=source->logical_context?source->logical_bp_bytes:
        (VADDR)(uintptr_t)source->user_end-(VADDR)(uintptr_t)source->user_start;
    target->logical_env_bytes=source->logical_context?source->logical_env_bytes:
        (VADDR)(uintptr_t)source->env_end-(VADDR)(uintptr_t)source->env_start;
#endif
    {
        KOWNER_GUARD guard;
        kowner_enter(&guard, KOWNER_PROCESS);
        target->credentials = source->credentials;
#if CONF_WITH_SIGNALS
        target->job = source->job;
#endif
#if ARCH_M68K
        memcpy(target->trap_handlers, source->trap_handlers, sizeof(target->trap_handlers));
#endif
        kowner_leave(&guard);
    }
    target->parent_identity = parent;
    target->parent = parent->pd; /* borrowed only while identity remains live */
    target->prio = source->prio;
    target->lim_core = source->lim_core;
    target->lim_data = source->lim_data;
    target->stack_size = source->stack_size;
    return E_OK;
}
enum { MAPPING_PREPARING=1,MAPPING_PREPARED,MAPPING_ABORTING };
#if CONF_WITH_PRIVATE_CLONE || CONF_WITH_EXEC_REPLACE
/* A constructor may own a root before active_space/pending_space adoption.
 * Reuse the canonical THREAD/member associations; root refs are not admission. */
static BOOL exec_space_associated(const KPROC *process,const KASPACE *space)
{
    KTHREAD *thread;
    if (process->active_space==space || process->pending_space==space ||
        kaspace_member_matches(process->mapping_members,space,process->number,process) ||
        ((process->mapping_preparation==MAPPING_PREPARING || process->mapping_preparation==MAPPING_PREPARED) &&
         kaspace_member_matches(process->prepared_mapping_members,space,process->number,process)))
        return TRUE;
    for (thread=process->threads;thread;thread=*kthread_next_link(thread))
        if (kthread_aspace(thread)==space) return TRUE;
    return FALSE;
}

#endif
#if CONF_WITH_PRIVATE_CLONE
BOOL kproc_clone_private_runtime(KPROC *source, const KTHREAD *fork_caller)
{
    KPROC *peer;
    KASPACE *original;
    KASPACE_HEAP *heap;
    ULONG i;
    if (!kproc_thread_start_allowed(source) || !source->active_space)
        return FALSE;
    original=source->active_space;
    if (!mapping_wait_idle(original) || !kproc_thread_start_allowed(source) ||
        source->active_space!=original || source->pending_space || source->mapping_preparation || source->lost ||
        (fork_caller ?
            (!kthread_is_executing(fork_caller) || kthread_process(fork_caller) != source ||
             kthread_aspace(fork_caller) != original) :
            (!kproc_thread_is_sole(source, source->threads) || kthread_aspace(source->threads) != original)) ||
        source->aspace!=kaspace_backend(original) ||
        source->layout.nseg>PROG_MAX_SEGMENTS
#if CONF_WITH_ELF_SHARED
        || source->interpreter_layout.nseg>PROG_MAX_SEGMENTS
#endif
        ) return FALSE;
    if (!source->private_image &&
        ((source->user_start && (procmem_gen(source->user_start)!=source->tpa_gen ||
          (VADDR)(uintptr_t)source->user_end<(VADDR)(uintptr_t)source->user_start ||
          (VADDR)(uintptr_t)source->user_end-(VADDR)(uintptr_t)source->user_start>procmem_size(source->user_start))) ||
         (source->env_start && (procmem_gen(source->env_start)!=source->env_gen ||
          (VADDR)(uintptr_t)source->env_end<(VADDR)(uintptr_t)source->env_start ||
          (VADDR)(uintptr_t)source->env_end-(VADDR)(uintptr_t)source->env_start>procmem_size(source->env_start)))))
        return FALSE;
    /* Pfork takes the addressable contents of the invoking THREAD's root.
     * The backend skips supervisor borrows, retains only independently
     * backed user pages, and the destination gets new reservation owners.
     * A live peer's right to resize or retire a range does not transfer. */
    if (fork_caller) return TRUE;
    if (!kaspace_private_source_owned(original,source->number,source)) return FALSE;
    for (peer = kproc_list; peer; peer = peer->next)
        if (peer != source && exec_space_associated(peer,original)) return FALSE;
    heap=kaspace_heap(source->active_space);
    for (i=0;i<heap->count;i++)
        if (!kaspace_mapping_owned(source->active_space,source->number,source,heap->blocks[i].reservation,
                heap->blocks[i].va,(VADDR)heap->blocks[i].pages*USER_PAGE_SIZE)) return FALSE;
#if CONF_WITH_MMAP
    {
        MMAP_REGION *region;
        for (region=kaspace_mmap(source->active_space)->regions;region;region=region->next)
            if (!kaspace_mapping_owned(source->active_space,source->number,source,region->reservation,
                    region->address,region->length)) return FALSE;
    }
#endif
    return TRUE;
}
LONG kproc_clone_prepare_private_image(KPROC *target, KPROC *source, const KTHREAD *fork_caller)
{
    struct private_image_snapshot *snapshot;
    ULONG i;
    if (!kproc_clone_private_runtime(source,fork_caller)) return EACCDN;
    if (!kproc_clone_target_ready(target, NULL) || target->private_image)
        return EACCDN;
    snapshot=kalloc(sizeof(*snapshot));
    if (!snapshot) return ENSMEM;
    bzero(snapshot,sizeof(*snapshot));
#if CONF_WITH_IMAGE_POLICY_TEST
    snapshot->policy_only=source->image_policy_only;
#endif
    snapshot->basepage=source->logical_context?source->logical_basepage:(VADDR)(uintptr_t)source->user_start;
    snapshot->environment=source->logical_context?source->logical_environment:(VADDR)(uintptr_t)source->env_start;
    snapshot->basepage_bytes=source->logical_context?source->logical_bp_bytes:
        ((VADDR)(uintptr_t)source->user_end-(VADDR)(uintptr_t)source->user_start);
    snapshot->environment_bytes=source->logical_context?source->logical_env_bytes:
        ((VADDR)(uintptr_t)source->env_end-(VADDR)(uintptr_t)source->env_start);
    if (snapshot->basepage>=USER_VA_LIMIT || snapshot->basepage_bytes>USER_VA_LIMIT-snapshot->basepage ||
        snapshot->environment>=USER_VA_LIMIT || snapshot->environment_bytes>USER_VA_LIMIT-snapshot->environment) {
        kfree(snapshot);return EACCDN;
    }
    snapshot->basepage_birth=kaspace_reservation_next();
    snapshot->environment_birth=kaspace_reservation_next();
    if (!snapshot->basepage_birth || !snapshot->environment_birth) {
        kfree(snapshot);return ENSMEM;
    }
    snapshot->has_image=source->has_image;snapshot->legacy=source->legacy;
    snapshot->layout=source->layout;
    for (i=0;i<snapshot->layout.nseg;i++) {
        snapshot->layout.seg[i].src=NULL;snapshot->layout.seg[i].filesz=0;
    }
    snapshot->stack_size=source->stack_size;snapshot->stack_low=source->stack_low;
    snapshot->stack_top=source->stack_top;snapshot->entry=source->entry;
    snapshot->top_stack=owns_top_stack(source);
#if KPROC_LEGACY_PRG
    snapshot->text_bytes=source->legacy_text_bytes;snapshot->text_recorded=source->legacy_text_recorded;
#if CONF_WITH_IMAGE_POLICY_TEST
    snapshot->text_entry=source->legacy_text_entry;
#endif
#endif
#if CONF_WITH_ELF_SHARED
    snapshot->interpreter=source->interpreter_layout;
    for (i=0;i<snapshot->interpreter.nseg;i++) {
        snapshot->interpreter.seg[i].src=NULL;snapshot->interpreter.seg[i].filesz=0;
    }
    snapshot->interp_entry=source->interp_entry;snapshot->interp_bytes=source->interp_bytes;
    snapshot->image_backed=source->image_backed;
#endif
    snapshot->standard_entry=source->standard_entry;snapshot->initial_rsp=source->initial_rsp;
    target->private_image=snapshot;
    return E_OK;
}

static void private_image_commit(KPROC *target)
{
    struct private_image_snapshot *snapshot=target->private_image;
    if (!snapshot || snapshot->committed) return;
#if CONF_WITH_IMAGE_POLICY_TEST
    target->image_policy_only=snapshot->policy_only;
#endif
    target->layout=snapshot->layout;target->has_image=snapshot->has_image;target->legacy=snapshot->legacy;
    target->stack_size=snapshot->stack_size;target->stack_low=snapshot->stack_low;
    target->stack_top=snapshot->stack_top;target->entry=snapshot->entry;
    target->clone_top_stack=snapshot->top_stack;
#if KPROC_LEGACY_PRG
    target->legacy_text_bytes=snapshot->text_bytes;target->legacy_text_recorded=snapshot->text_recorded;
#if CONF_WITH_IMAGE_POLICY_TEST
    target->legacy_text_entry=snapshot->text_entry;
#endif
#endif
#if CONF_WITH_ELF_SHARED
    target->interpreter_layout=snapshot->interpreter;
    target->interp_entry=snapshot->interp_entry;target->interp_bytes=snapshot->interp_bytes;
    target->image_backed=snapshot->image_backed;
#endif
    target->standard_entry=snapshot->standard_entry;target->initial_rsp=snapshot->initial_rsp;
    target->logical_context=TRUE;
    target->logical_basepage=snapshot->basepage;target->logical_environment=snapshot->environment;
    target->logical_bp_bytes=snapshot->basepage_bytes;target->logical_env_bytes=snapshot->environment_bytes;
    snapshot->committed=TRUE;
}

VADDR kproc_private_environment(PD *pd)
{
    KPROC *process=kproc_find(pd);
    if (process && process->logical_context) {
        USERPTR_T(char) environment;
        VADDR basepage=process->logical_basepage;
        /* Match ordinary Pexec's mutable user p_env contract. This value is
         * input to existing uaccess validation, never allocation authority.
         * The factory PD and original environment extent retain their own
         * cleanup identities regardless of what the user writes here. */
        if (!process->aspace || !basepage || basepage>=USER_VA_LIMIT ||
            sizeof(PD)>USER_VA_LIMIT-basepage ||
            !aspace_copy_from_user(process->aspace,&environment,
                basepage+offsetof(PD,p_env),sizeof(environment))) return 0;
        return (VADDR)(uintptr_t)USERPTR_TO_PTR(environment);
    }
    return (VADDR)(uintptr_t)USERPTR_TO_PTR(pd->p_env);
}

BOOL kproc_private_image_addresses(const KPROC *process,VADDR *basepage,VADDR *environment)
{
    if (!process || !process->private_image || !process->private_image->committed) return FALSE;
    if (basepage) *basepage=process->private_image->basepage;
    if (environment) *environment=process->private_image->environment;
    return TRUE;
}

#endif

KASPACE *kproc_active_space(const KPROC *process)
{
    return process && process->pd && !process->completed &&
        process->disposal_state == PROCESS_LIVE ? process->active_space : NULL;
}

#if CONF_WITH_MMAP
BOOL kproc_file_buffer_overlaps(const void *identity, ULONG from, ULONG to,
                               const void *buffer, ULONG bytes)
{
    return kaspace_file_overlaps(kproc_active_space(kproc_find(run)), identity, from, to,
                                 (VADDR)(uintptr_t)buffer, bytes);
}
#endif

static BOOL kproc_group_status_owned(const KPROC *process, UWORD *status)
{
    if (!process || !process->group_exiting) return FALSE;
    if (status) *status = process->group_status;
    return TRUE;
}
BOOL kproc_group_status(const KPROC *process, UWORD *status)
{
    KOWNER_GUARD owner_guard; kowner_enter(&owner_guard,KOWNER_PROCESS);
    BOOL result=kproc_group_status_owned(process,status);
    kowner_leave(&owner_guard);
    return result;
}
static BOOL kproc_request_group_exit_owned(KPROC *process, UWORD status)
{
    if (!kproc_thread_start_allowed(process)) return FALSE;
    if (!process->group_exiting) {
        process->group_status = status;
        process->group_exiting = TRUE;
    }
    return TRUE;
}
#if CONF_WITH_SIGNALS
static BOOL request_signal_exit(KPROC *process, WORD signal)
{
    if (!job_live(process)) return FALSE;
    if (!process->group_exiting) {
        if (!kproc_request_group_exit_owned(process, (UWORD)-1))
            return FALSE;
        process->exit_signal = signal;
    }
    return TRUE;
}

BOOL kproc_signal_killed(const KPROC *process)
{
    return process->group_exiting && process->exit_signal == MINT_SIGKILL;
}

BOOL kproc_signal_exit(KPROC *process, WORD signal)
{
    KOWNER_GUARD guard;
    BOOL requested;

    kowner_enter(&guard, KOWNER_PROCESS);
    requested = request_signal_exit(process, signal);
    kowner_leave(&guard);
    return requested;
}
#endif

BOOL kproc_request_group_exit(KPROC *process, UWORD status)
{
    KOWNER_GUARD owner_guard; kowner_enter(&owner_guard,KOWNER_PROCESS);
    BOOL result=process && process->started && kproc_request_group_exit_owned(process,status);
    kowner_leave(&owner_guard);
    return result;
}

BOOL kproc_thread_start_allowed(const KPROC *process)
{
    return process && process->pd && !process->completed &&
        !process->clone_identity_only && process->disposal_state == PROCESS_LIVE;
}

#if CONF_WITH_X86_64_MEMTEST || CONF_WITH_EXIT_HANDOFF_TEST || CONF_WITH_PRIVATE_CLONE_TEST
/* One-shot native injections for the regression kernels: the next THREAD
 * association cannot retain its KASPACE; the next launch preparation cannot
 * allocate its syscall stack. */
static BOOL fail_thread_space, fail_kernel_stack;
ULONG kproc_test_identities(BOOL references)
{
    const KPROC *process;
    ULONG count = 0;
    for (process = kproc_list; process; process = process->next)
        count += references ? process->references : 1;
    for (process = retired_processes; process; process = process->next)
        count += references ? process->references : 1;
    return count;
}
void kproc_test_fail_thread_space(BOOL armed) { fail_thread_space = armed; }
void kproc_test_fail_kernel_stack(BOOL armed) { fail_kernel_stack = armed; }
#endif
static BOOL kproc_thread_attach_space_owned(KPROC *p, KASPACE *construction_space,
    KTHREAD *thread, KPROC **process, KASPACE **space, KTHREAD **next, BOOL identity_only)
{
    KASPACE *as;
    if (!thread || !construction_space || !p ||
        p->group_exiting ||
        (p->clone_guarded && !identity_only) ||
#if CONF_WITH_EXEC_REPLACE
        p->exec_replacement_ticket ||
#endif
        (p->active_space && p->active_space != construction_space) ||
        !kproc_retain_live(p))
        return FALSE;
#if CONF_WITH_X86_64_MEMTEST || CONF_WITH_EXIT_HANDOFF_TEST || CONF_WITH_PRIVATE_CLONE_TEST
    if (fail_thread_space) { fail_thread_space = FALSE; as = NULL; } else
#endif
    as = kaspace_share(construction_space);
    if (!as) {
        kproc_release(p);
        return FALSE;
    }
    *process = p;
    *space = as;
    *next = p->threads;
    p->threads = thread;
    return TRUE;
}
BOOL kproc_thread_attach_space(KPROC *p, KASPACE *construction_space,
    KTHREAD *thread, KPROC **process, KASPACE **space, KTHREAD **next, BOOL identity_only)
{
    KOWNER_GUARD owner_guard; kowner_enter(&owner_guard,KOWNER_PROCESS);
    BOOL result=kproc_thread_attach_space_owned(p,construction_space,thread,process,space,next,identity_only);
    kowner_leave(&owner_guard);
    return result;
}

BOOL kproc_thread_attach(PD *pd, KTHREAD *thread, KPROC **process,
                         KASPACE **space, KTHREAD **next)
{
    KPROC *p = kproc_find(pd);
    return kproc_thread_attach_space(p, p ? p->active_space : NULL,
                                    thread, process, space, next, FALSE);
}

/* Only a caller-prepared, empty resource container can import shared VM.
 * No image, stack or loader loan is transferred by this ownership operation. */
BOOL kproc_clone_target_ready(const KPROC *p, KTHREAD *thread)
{
    ULONG i;
    if (p && p->shared_exec) return kproc_shared_exec_ready(p,thread);
    if (!p || !p->pd || p->started || p->completed ||
        p->disposal_state != PROCESS_LIVE || p->clone_identity_only ||
        p->active_space || p->pending_space || p->has_image || p->lost || p->kstack_phys ||
        (thread ? p->threads != thread || *kthread_next_link(thread) : p->threads != NULL))
        return FALSE;
    for (i = 0; i < KPROC_BORROWS; i++)
        if (p->borrowed[i].bytes) return FALSE;
    return TRUE;
}

BOOL kproc_clone_adopt_space(KPROC *p, KTHREAD *thread, KASPACE *space)
{
    if (!space || !thread || !kproc_clone_target_ready(p, thread) ||
        kthread_process(thread) != p || kthread_aspace(thread) != space)
        return FALSE;
#if CONF_WITH_PRIVATE_CLONE
    private_image_commit(p);
#endif
    p->active_space = space; /* transfer the transaction's owning reference */
    p->aspace = kaspace_backend(space);
    p->clone_identity_only = TRUE; /* existing loaders/scheduler cannot start it */
    if(p->shared_inherited) p->shared_inherited->committed=TRUE;
    return TRUE;
}

static BOOL mapping_owner_live(const KPROC *p)
{
    return kproc_thread_start_allowed(p)
        && !kproc_group_status(p,NULL)
        ;
}

static LONG mapping_prepare_begin(KPROC *p,KPROC *source,KASPACE *space,KASPACE_MEMBER **result)
{
    if (!result || *result) return EINVAL;
    if (!p || !source || p==source || !space || p->mapping_members || p->mapping_preparation ||
        !kproc_clone_target_ready(p,NULL) || !mapping_owner_live(p) || !mapping_owner_live(source))
        return EACCDN;
    p->mapping_preparation=MAPPING_PREPARING;
    if (!mapping_wait_idle(space) || !mapping_owner_live(p) || !mapping_owner_live(source) ||
        !kproc_clone_target_ready(p,NULL)) {
        p->mapping_preparation=0;return EACCDN;
    }
    return E_OK;
}

static LONG prepare_mapping_owners(KPROC *p,KPROC *source,KASPACE *space,
                                  BOOL private_vm,KASPACE_MEMBER **result)
{
    LONG error;
    error=mapping_prepare_begin(p,source,space,result);
    if (error) return error;
    if (!private_vm) {
        if (source->active_space!=space || !source->mapping_members)
            { error=EACCDN;goto failed; }
        error=kaspace_member_inherit(source->mapping_members,p->number,p,result);
        if (error) goto failed;
        p->prepared_mapping_members=*result;
        p->prepared_allocation_scope=source->allocation_scope;
        error=kaspace_attachment_inherit(space,source->number,source,p->number,p);
        if (error) goto failed;
    } else {
        error=kaspace_member_new(space,p->number,p,result);
        if (error) goto failed;
        p->prepared_mapping_members=*result;
        p->prepared_allocation_scope=kaspace_member_scope(*result);
        kaspace_member_claim_private(*result);
    }
    p->mapping_preparation=MAPPING_PREPARED;
    return E_OK;
failed:
    if (*result) kproc_abort_mapping_owners(p,space,result);
    else p->mapping_preparation=0;
    return error;
}

LONG kproc_clone_prepare_mapping_owners(KPROC *p,KPROC *source,KASPACE *space,
                                      BOOL private_vm,KASPACE_MEMBER **result)
{ return prepare_mapping_owners(p,source,space,private_vm,result); }
LONG kproc_prepare_loaded_mapping_owners(KPROC *p,KPROC *source,KASPACE *space,KASPACE_MEMBER **result)
{ return prepare_mapping_owners(p,source,space,FALSE,result); }

void kproc_abort_mapping_owners(KPROC *p,KASPACE *space,KASPACE_MEMBER **members)
{
    KASPACE_MEMBER *owned,*token;
    KSCHED_CLEANUP_SCOPE scope={0};
    if (!p || !members || !*members) return;
    token=*members;
    if (p->disposal_state<PROCESS_DISPOSING &&
        (p->prepared_mapping_members!=token ||
         (p->mapping_preparation!=MAPPING_PREPARING && p->mapping_preparation!=MAPPING_PREPARED)))
        panic("mapping preparation abort owner changed");
    p->mapping_preparation=MAPPING_ABORTING;
    owned=*members;*members=NULL;
    ksched_cleanup_begin(&scope);
    kaspace_attachment_release_owner(space,p->number,p);
    kaspace_member_release(&owned);
    if (p->mapping_preparation==MAPPING_ABORTING) {
        p->prepared_mapping_members=NULL;p->mapping_preparation=0;
        p->prepared_allocation_scope=NULL;
    }
    ksched_cleanup_end(&scope);
}

LONG kproc_prepare_scoped_mapping_owners(KPROC *p,KPROC *source,KASPACE *space,KASPACE_MEMBER **result)
{
    LONG error;
    ULONG i;
    error=mapping_prepare_begin(p,source,space,result);
    if (error) return error;
    if (source->active_space!=space) { p->mapping_preparation=0;return EACCDN; }
    error=kaspace_member_new(space,p->number,p,result);
    if (error) { p->mapping_preparation=0;return error; }
    p->prepared_mapping_members=*result;
    p->prepared_allocation_scope=kaspace_member_scope(*result);
    for (i=0;i<kaspace_heap(space)->count;i++) {
        KASPACE_HEAP_BLOCK *block=&kaspace_heap(space)->blocks[i];
        KASPACE_ATTACHMENT claim={0};
        VADDR bytes=(VADDR)block->pages*USER_PAGE_SIZE;
        if (!kaspace_mapping_owned(space,source->number,source,block->reservation,block->va,bytes)) continue;
        error=kaspace_attachment_acquire(space,block->reservation,block->va,bytes,
                        source->number,source,p->number,p,&claim);
        if (error) goto failed;
    }
#if CONF_WITH_MMAP
    {
        MMAP_REGION *region;
        for (region=kaspace_mmap(space)->regions;region;region=region->next) {
            KASPACE_ATTACHMENT claim={0};
            if (!kaspace_mapping_owned(space,source->number,source,region->reservation,region->address,region->length)) continue;
            error=kaspace_attachment_acquire(space,region->reservation,region->address,region->length,
                            source->number,source,p->number,p,&claim);
            if (error) goto failed;
        }
    }
#endif
    p->mapping_preparation=MAPPING_PREPARED;
    return E_OK;
failed:
    kproc_abort_mapping_owners(p,space,result);
    return error;
}

LONG kproc_mapping_attach(KPROC *source,KPROC *target,UQUAD birth,VADDR address,VADDR bytes,KASPACE_ATTACHMENT *result)
{
    LONG error;
    KASPACE *space;
    KSCHED_CLEANUP_SCOPE scope={0};
    if (!mapping_owner_live(source) || !mapping_owner_live(target) ||
        !source->active_space || source->active_space!=target->active_space ||
        !kaspace_member_matches(target->mapping_members,target->active_space,target->number,target)) return EACCDN;
    ksched_cleanup_begin(&scope);
    space=kaspace_share(source->active_space);
    if (!space) error=ENSMEM;
    else if (!mapping_wait_idle(space) || !mapping_owner_live(source) || !mapping_owner_live(target) ||
             source->active_space!=space || target->active_space!=space ||
             !kaspace_member_matches(target->mapping_members,space,target->number,target)) error=EACCDN;
    else error=kaspace_attachment_acquire(space,birth,address,bytes,
                                         source->number,source,target->number,target,result);
    kaspace_put(space);
    ksched_cleanup_end(&scope);
    return error;
}

BOOL kproc_mapping_detach(KPROC *owner,KASPACE_ATTACHMENT *claim)
{
    BOOL released;
    KSCHED_CLEANUP_SCOPE scope={0};
    if (!mapping_owner_live(owner)) return FALSE;
    ksched_cleanup_begin(&scope);
    released=kaspace_attachment_release(claim,owner->number,owner);
    ksched_cleanup_end(&scope);
    return released;
}

#if CONF_WITH_PRIVATE_CLONE_TEST
LONG kproc_test_mapping_claim(ULONG operation,MAPPING_LIFETIME_CLAIM *claim)
{
    KPROC *source=kproc_find(run);
    KASPACE_RESERVATION_INFO info;
    KASPACE_ATTACHMENT token;
    LONG error;
    if (!mapping_owner_live(source) || !source->active_space) return EACCDN;
    if (operation==MLT_INFO) {
        if (!kaspace_reservation_info(source->active_space,claim->address,claim->bytes,&info) ||
            !kaspace_mapping_owned(source->active_space,source->number,source,info.identity,
                                    claim->address,claim->bytes)) return EACCDN;
        claim->birth=info.identity;return E_OK;
    }
    token.ticket=claim->ticket;
    if (operation==MLT_DETACH) {
        if (!kproc_mapping_detach(source,&token)) return EACCDN;
        claim->ticket=token.ticket;return E_OK;
    }
    if (operation!=MLT_ATTACH_PARENT) return EINVFN;
    error=kproc_mapping_attach(source,source->parent_identity,claim->birth,claim->address,claim->bytes,&token);
    if (!error) claim->ticket=token.ticket;
    return error;
}
#endif

void kproc_clone_commit_mapping_owners(KPROC *p,KASPACE *space,KASPACE_MEMBER **members)
{
    if (!p || p->mapping_members || !members ||
        p->mapping_preparation!=MAPPING_PREPARED || p->prepared_mapping_members!=*members ||
        !kaspace_member_matches(*members,space,p->number,p) ||
        !kaspace_member_selects(*members,p->prepared_allocation_scope))
        panic("unprepared mapping ownership commit");
    p->mapping_members=*members;*members=NULL;
    p->prepared_mapping_members=NULL;p->mapping_preparation=0;
    p->allocation_scope=p->prepared_allocation_scope;
    p->prepared_allocation_scope=NULL;
}

#if CONF_WITH_IMAGE_POLICY_TEST
enum { IMAGE_PREPARED,IMAGE_COMMITTED,IMAGE_CANCELLED };
#if CONF_WITH_IMAGE_POLICY_TEST
static UWORD image_policy_fail_stage;
void kproc_image_policy_test_fail_after(UWORD stage) { image_policy_fail_stage=stage; }
static BOOL image_policy_injected(UWORD stage)
{
    if (image_policy_fail_stage!=stage) return FALSE;
    image_policy_fail_stage=0;return TRUE;
}
#else
#define image_policy_injected(stage) FALSE
#endif
struct kproc_image_preparation {
    KPROC *target; /* owns identity, never a live-resource or root reference */
    KTHREAD *thread; /* borrowed while authenticated by target membership */
    KASPACE *space; /* borrowed from that THREAD and prepared membership */
    UQUAD number;
    ULONG tid;
    UBYTE state;
    KPROC_IMAGE_POLICY policy;
};

static BOOL image_layout_policy_valid(const KPROC_IMAGE_LAYOUT *layout)
{
    ULONG i,j;
    VADDR highest=0;
    BOOL executable=FALSE;
    if (!layout->nseg || layout->nseg>PROG_MAX_SEGMENTS) return FALSE;
    for (i=0;i<layout->nseg;i++) {
        const KPROC_IMAGE_SEGMENT *segment=&layout->seg[i];
        VADDR lo=segment->vaddr,hi;
        if (!segment->memsz || (segment->flags&~7UL) || lo>=USER_VA_LIMIT ||
            segment->memsz>USER_VA_LIMIT-lo) return FALSE;
        hi=lo+segment->memsz;
        for (j=0;j<i;j++) {
            VADDR other=layout->seg[j].vaddr;
            VADDR end=other+layout->seg[j].memsz;
            if ((lo&~(VADDR)(USER_PAGE_SIZE-1))<
                    ((end+USER_PAGE_SIZE-1)&~(VADDR)(USER_PAGE_SIZE-1)) &&
                (other&~(VADDR)(USER_PAGE_SIZE-1))<
                    ((hi+USER_PAGE_SIZE-1)&~(VADDR)(USER_PAGE_SIZE-1))) return FALSE;
        }
        if ((segment->flags&1) && layout->entry>=lo && layout->entry<hi) executable=TRUE;
        if (hi>highest) highest=hi;
    }
    return executable && layout->end>=highest && layout->end<=USER_VA_LIMIT;
}

static BOOL image_policy_valid(const KPROC_IMAGE_POLICY *policy)
{
    UQUAD bytes=0;
    ULONG i,j;
    if (!policy || (!policy->has_image &&
        !(policy->legacy && policy->legacy_text_recorded && policy->legacy_text_bytes))) return FALSE;
    if ((policy->has_image!=FALSE && policy->has_image!=TRUE) ||
        (policy->legacy!=FALSE && policy->legacy!=TRUE) ||
        (policy->legacy_text_recorded!=FALSE && policy->legacy_text_recorded!=TRUE) ||
        (policy->standard_entry!=FALSE && policy->standard_entry!=TRUE) ||
        (!policy->legacy_text_recorded && policy->legacy_text_bytes)) return FALSE;
    if (!policy->legacy && (policy->legacy_text_recorded || policy->legacy_text_bytes)) return FALSE;
#if !KPROC_LEGACY_PRG
    if (policy->legacy || policy->legacy_text_recorded || policy->legacy_text_bytes) return FALSE;
#endif
    if (policy->has_image) {
        if (!image_layout_policy_valid(&policy->program)) return FALSE;
    } else if (policy->program.nseg || policy->program.entry || policy->program.end) return FALSE;
    if (!policy->entry || policy->entry>=USER_VA_LIMIT) return FALSE;
    if (policy->standard_entry &&
        (!policy->has_image || policy->legacy)) return FALSE;
    if (policy->interpreter.nseg) {
#if CONF_WITH_ELF_SHARED
        if (!policy->standard_entry ||
            !image_layout_policy_valid(&policy->interpreter) ||
            policy->entry!=policy->interpreter.entry) return FALSE;
        for (i=0;i<policy->interpreter.nseg;i++) {
            const KPROC_IMAGE_SEGMENT *segment=&policy->interpreter.seg[i];
            VADDR lo=segment->vaddr&~(VADDR)(USER_PAGE_SIZE-1);
            VADDR hi=(segment->vaddr+segment->memsz+USER_PAGE_SIZE-1)&~(VADDR)(USER_PAGE_SIZE-1);
            bytes+=segment->memsz;
            for (j=0;j<policy->program.nseg;j++) {
                const KPROC_IMAGE_SEGMENT *other=&policy->program.seg[j];
                VADDR first=other->vaddr&~(VADDR)(USER_PAGE_SIZE-1);
                VADDR end=(other->vaddr+other->memsz+USER_PAGE_SIZE-1)&~(VADDR)(USER_PAGE_SIZE-1);
                if (lo<end && first<hi) return FALSE;
            }
        }
        if (bytes!=policy->interpreter_bytes) return FALSE;
#else
        return FALSE;
#endif
    } else if (policy->interpreter.entry ||
        policy->interpreter.end || policy->interpreter_bytes ||
        (policy->has_image && policy->entry!=policy->program.entry)) return FALSE;
    (void)bytes;(void)i;(void)j;
    return TRUE;
}

static void image_layout_capture(const PROG_LAYOUT *source,KPROC_IMAGE_LAYOUT *output)
{
    ULONG i;
    output->nseg=source->nseg;output->entry=source->entry;output->end=source->end;
    for (i=0;i<source->nseg && i<PROG_MAX_SEGMENTS;i++) {
        output->seg[i].vaddr=source->seg[i].vaddr;
        output->seg[i].memsz=source->seg[i].memsz;
        output->seg[i].flags=source->seg[i].flags;
    }
}

LONG kproc_image_policy_capture(const KPROC *source,KPROC_IMAGE_POLICY *output)
{
    KPROC_IMAGE_POLICY policy;
    if (!output) return EINVAL;
    if (!source || !source->references || !mapping_owner_live(source) ||
        source->lost || source->clone_identity_only ||
#if CONF_WITH_EXEC_REPLACE
        /* A replacement staging container is owned by its exact #973
         * replacement ticket; it is not a pending launch image. */
        source->exec_image_staging ||
#endif
        !(source->started ? source->active_space && source->aspace==kaspace_backend(source->active_space) :
            !source->active_space && !source->aspace && source->pending_space &&
            source->pending_as==kaspace_backend(source->pending_space))) return EACCDN;
    bzero(&policy,sizeof(policy));
    policy.has_image=source->has_image;policy.legacy=source->legacy;
#if KPROC_LEGACY_PRG
    policy.legacy_text_recorded=source->legacy_text_recorded;
    policy.legacy_text_bytes=source->legacy_text_bytes;
#endif
    if (source->has_image) image_layout_capture(&source->layout,&policy.program);
    policy.entry=source->has_image?source->layout.entry:source->entry;
#if KPROC_LEGACY_PRG
    if (policy.legacy_text_recorded && !policy.has_image) policy.entry=source->legacy_text_entry;
#endif
    policy.standard_entry=source->standard_entry;
#if CONF_WITH_ELF_SHARED
    if (source->interpreter_layout.nseg || source->interp_entry || source->interp_bytes) {
        ULONG i;
        if (source->interp_entry>=USER_VA_LIMIT) return EACCDN;
        image_layout_capture(&source->interpreter_layout,&policy.interpreter);
        /* The accepted loader stores interpreter entry/accounting separately
         * and leaves the redundant layout entry/end unset. Project that exact
         * trusted metadata; do not inspect PTEs or the loader recipe. */
        policy.interpreter.entry=source->interp_entry;
        policy.interpreter.end=0;
        for (i=0;i<policy.interpreter.nseg && i<PROG_MAX_SEGMENTS;i++) {
            VADDR end=policy.interpreter.seg[i].vaddr+policy.interpreter.seg[i].memsz;
            if (end>policy.interpreter.end) policy.interpreter.end=end;
        }
        policy.entry=source->interp_entry;policy.interpreter_bytes=source->interp_bytes;
    }
#endif
    if (!source->has_image && !policy.legacy_text_recorded) return EINVFN;
    if (!image_policy_valid(&policy)) return EACCDN;
    *output=policy;
    return E_OK;
}

static BOOL image_preparation_ready(const KPROC_IMAGE_PREPARATION *prepared,BOOL committing)
{
    KPROC *target;
    KASPACE_MEMBER *members;
    if (!prepared || prepared->state!=IMAGE_PREPARED) return FALSE;
    target=prepared->target;
    if (target->number!=prepared->number || target->image_preparation!=prepared ||
        !mapping_owner_live(target) || !kproc_clone_target_ready(target,prepared->thread) || target->shared_exec ||
        target->legacy || target->entry || target->image_policy_only ||
        target->aspace || target->pending_as || target->layout.nseg || target->layout.entry || target->layout.end ||
        target->stack_top || target->stack_low ||
#if KPROC_LEGACY_PRG
        target->legacy_text_recorded || target->legacy_text_bytes || target->legacy_text_entry ||
#endif
#if CONF_WITH_ELF_SHARED
        target->interpreter_layout.nseg || target->interp_entry || target->interp_bytes ||
#endif
        target->standard_entry || target->initial_rsp ||
        !kthread_clone_run_ready(prepared->thread) ||
        kthread_tid(prepared->thread)!=prepared->tid ||
        kthread_process(prepared->thread)!=target || kthread_aspace(prepared->thread)!=prepared->space)
        return FALSE;
    /* During rollback the borrowed prepared-member pointer may be in a
     * destructor callback. Never follow it outside its admitted state. */
    if (committing) {
        if (target->mapping_preparation || target->prepared_mapping_members) return FALSE;
        members=target->mapping_members;
    } else {
        if (target->mapping_preparation!=MAPPING_PREPARED || target->mapping_members) return FALSE;
        members=target->prepared_mapping_members;
    }
    return kaspace_member_matches(members,prepared->space,target->number,target);
}

LONG kproc_image_policy_prepare(KPROC *target,KTHREAD *thread,
        const KPROC_IMAGE_POLICY *policy,KPROC_IMAGE_PREPARATION **empty)
{
    KPROC_IMAGE_PREPARATION *prepared;
    if (!empty || *empty || !image_policy_valid(policy)) return EINVAL;
    if (!target || target->image_preparation || !thread || !kproc_clone_target_ready(target,thread)) return EACCDN;
    prepared=kalloc(sizeof(*prepared));
    if (!prepared) return ENSMEM;
    if (image_policy_injected(1)) { kfree(prepared);return ENSMEM; }
    bzero(prepared,sizeof(*prepared));prepared->target=target;prepared->thread=thread;
    prepared->space=kthread_aspace(thread);prepared->number=target->number;
    prepared->tid=kthread_tid(thread);prepared->policy=*policy;
    target->image_preparation=prepared;
    if (!image_preparation_ready(prepared,FALSE)) {
        target->image_preparation=NULL;kfree(prepared);return EACCDN;
    }
    if (!kproc_retain_live(target)) {
        target->image_preparation=NULL;kfree(prepared);return ENSMEM;
    }
    if (image_policy_injected(2)) {
        target->image_preparation=NULL;kproc_release(target);kfree(prepared);return ENSMEM;
    }
    *empty=prepared;
    return E_OK;
}

LONG kproc_image_policy_validate(const KPROC_IMAGE_PREPARATION *prepared)
{ return image_preparation_ready(prepared,FALSE)?E_OK:EACCDN; }

void kproc_image_policy_release(KPROC_IMAGE_PREPARATION **handle)
{
    KPROC_IMAGE_PREPARATION *prepared;
    if (!handle || !*handle) return;
    prepared=*handle;*handle=NULL;
    if (prepared->state==IMAGE_PREPARED) {
        if (prepared->target->image_preparation!=prepared) panic("image policy preparation owner changed");
        prepared->target->image_preparation=NULL;
    }
    kproc_release(prepared->target);kfree(prepared);
}

static void image_policy_cancel(KPROC *target)
{
    if (!target->image_preparation) return;
    target->image_preparation->state=IMAGE_CANCELLED;
    target->image_preparation=NULL;
}

static void image_layout_install(PROG_LAYOUT *target,const KPROC_IMAGE_LAYOUT *source)
{
    ULONG i;
    bzero(target,sizeof(*target));
    target->nseg=source->nseg;target->entry=source->entry;target->end=source->end;
    for (i=0;i<source->nseg;i++) {
        target->seg[i].vaddr=source->seg[i].vaddr;
        target->seg[i].memsz=source->seg[i].memsz;target->seg[i].flags=source->seg[i].flags;
    }
}

static void image_policy_commit(KPROC *target)
{
    KPROC_IMAGE_PREPARATION *prepared=target->image_preparation;
    const KPROC_IMAGE_POLICY *policy;
    if (!prepared) return;
    if (!image_preparation_ready(prepared,TRUE)) panic("unprepared image policy activation");
    policy=&prepared->policy;
    image_layout_install(&target->layout,&policy->program);
    target->has_image=policy->has_image;target->legacy=policy->legacy;target->entry=policy->entry;
#if KPROC_LEGACY_PRG
    target->legacy_text_bytes=policy->legacy_text_bytes;
    target->legacy_text_recorded=policy->legacy_text_recorded;
    target->legacy_text_entry=policy->legacy_text_recorded?policy->entry:0;
#endif
#if CONF_WITH_ELF_SHARED
    image_layout_install(&target->interpreter_layout,&policy->interpreter);
    target->interp_entry=policy->interpreter.entry;target->interp_bytes=policy->interpreter_bytes;
#endif
    target->standard_entry=policy->standard_entry;
    target->image_policy_only=TRUE;
    target->image_preparation=NULL;prepared->state=IMAGE_COMMITTED;
}
#if CONF_WITH_IMAGE_POLICY_TEST
LONG kproc_image_policy_test_query(const KPROC *source,UWORD selector)
{
    KPROC_IMAGE_POLICY policy;
    ULONG hash=2166136261UL,i,j;
    LONG error=kproc_image_policy_capture(source,&policy);
    if (error) return error;
    if (selector==1) return source->image_policy_only?1:0;
    if (selector) return EINVAL;
    /* Hash fields rather than padding: value layout and native widths differ. */
#define IMAGE_HASH(value) do { hash=(hash^(ULONG)(value))*16777619UL; } while (0)
    IMAGE_HASH(policy.has_image);IMAGE_HASH(policy.legacy);IMAGE_HASH(policy.standard_entry);
    IMAGE_HASH(policy.legacy_text_recorded);IMAGE_HASH(policy.legacy_text_bytes);IMAGE_HASH(policy.entry);
    IMAGE_HASH(policy.interpreter_bytes);
    for (j=0;j<2;j++) {
        const KPROC_IMAGE_LAYOUT *layout=j?&policy.interpreter:&policy.program;
        IMAGE_HASH(layout->nseg);IMAGE_HASH(layout->entry);IMAGE_HASH(layout->end);
        for (i=0;i<layout->nseg;i++) {
            IMAGE_HASH(layout->seg[i].vaddr);IMAGE_HASH(layout->seg[i].memsz);IMAGE_HASH(layout->seg[i].flags);
        }
    }
#undef IMAGE_HASH
    return (LONG)(hash&0x7fffffffUL);
}
#endif
#endif

#if CONF_WITH_X86_64_MEMTEST
static UWORD fail_clone_compat;
static BOOL fail_clone_controller;
void kproc_test_fail_clone_controller(void) { fail_clone_controller = TRUE; }
void kproc_test_fail_clone_compat(UWORD stage) { fail_clone_compat = stage; }
#endif
static BOOL clone_borrow_unique(ASPACE *as, VADDR va, VADDR bytes)
{
    VADDR page, end = va + bytes;
    for (page = va & ~(VADDR)(USER_PAGE_SIZE - 1); page < end; page += USER_PAGE_SIZE)
        if (aspace_translate(as, page, NULL, NULL)) return FALSE;
    return aspace_borrow(as, va, bytes);
}
BOOL kproc_clone_prepare_compat(KPROC *p, KTHREAD *thread, KASPACE *space)
{
    if (!kproc_clone_target_ready(p, thread) || p->clone_compat ||
        procmem_gen(p->user_start) != p->tpa_gen || procmem_gen(p->env_start) != p->env_gen) return FALSE;
    p->clone_compat = kaspace_share(space);
    if (!p->clone_compat) return FALSE;
    if (!(p->shared_exec ? aspace_duplicate_borrow(kaspace_backend(space),(VADDR)(uintptr_t)p->user_start,p->user_end-p->user_start) :
          clone_borrow_unique(kaspace_backend(space),(VADDR)(uintptr_t)p->user_start,p->user_end-p->user_start))) goto failed;
    p->clone_maps = 1;
    /* Grant only the separately aligned, zero-initialized runtime page.
     * The PD stays supervisor-only. The TPA pin owns both until retirement. */
    if (p->runtime_page && !aspace_regrant(kaspace_backend(space),
            p->runtime_source, PINFO_RUNTIME_BYTES, ASPACE_PROT_USER | ASPACE_PROT_WRITE))
        goto failed;
#if CONF_WITH_X86_64_MEMTEST
    if (fail_clone_compat == 1) { fail_clone_compat = 0; goto failed; }
#endif
    if (!(p->shared_exec ? aspace_duplicate_borrow(kaspace_backend(space),(VADDR)(uintptr_t)p->env_start,p->env_end-p->env_start) :
          clone_borrow_unique(kaspace_backend(space),(VADDR)(uintptr_t)p->env_start,p->env_end-p->env_start))) goto failed;
    p->clone_maps = 3;
#if CONF_WITH_X86_64_MEMTEST
    if (fail_clone_compat == 2) { fail_clone_compat = 0; goto failed; }
#endif
    return TRUE;
failed:
    kproc_clone_drop_compat(p);
    return FALSE;
}
static void clone_drop_controller(KPROC *p)
{
    if (p->clone_controller_pd) {
#if CONF_WITH_PRIVATE_CLONE
        if (p->clone_controller_borrowed) {
            aspace_unborrow(kaspace_backend(p->clone_compat),
                (VADDR)(uintptr_t)p->clone_controller_pd, sizeof(PD));
            p->clone_controller_borrowed = FALSE;
        }
#endif
        procmem_pin((VADDR)(uintptr_t)p->clone_controller_pd, sizeof(PD), -1);
        p->clone_controller_pd = NULL;
        p->clone_controller_gen = 0;
        kproc_release(p->clone_controller_identity); p->clone_controller_identity = NULL;
    }
}
#if CONF_WITH_X86_64_MEMTEST
void kproc_test_controller_first(KPROC *p) { p->test_controller_first = TRUE; }
#endif
void kproc_clone_drop_compat(KPROC *p)
{
    if (!p) return;
    /* A clone that replaced itself (Pexec(200)) keeps its exit controller
     * without its old compatibility root. */
    clone_drop_controller(p);
    if (!p->clone_compat) return;
    if ((p->clone_maps & 2) && !kaspace_retire_borrow(p->clone_compat,
            (VADDR)(uintptr_t)p->env_start,p->env_end-p->env_start)) panic("held clone environment retirement");
    if ((p->clone_maps & 1) && !kaspace_retire_borrow(p->clone_compat,
            (VADDR)(uintptr_t)p->user_start,p->user_end-p->user_start)) panic("held clone basepage retirement");
    p->clone_maps = 0;
    kaspace_put(p->clone_compat); p->clone_compat = NULL;
}
BOOL kproc_clone_run_ready(KPROC *p, KTHREAD *thread, KASPACE *space)
{
    return kproc_clone_target_ready(p, thread) && p->clone_compat == space && (p->clone_maps & 3) == 3;
}
BOOL kproc_clone_parent_ready(const KPROC *p)
{
    /* The caller's execution owner, rather than an identity-only observer,
     * must retain parent resources throughout this synchronous root call. */
    return kproc_active_space(p) && p->threads != NULL
        && !p->group_exiting
        ;
}
BOOL kproc_clone_prepare_parent(KPROC *p, KPROC *parent)
{
    /* Factory already retained the parent. No new ref acquisition is needed
     * during launch or after publication. */
    return p && parent && kproc_live_pd(parent) &&
        (p->parent_identity==parent || (p->shared_exec && p->shared_exec->parent==parent));
}
/* Distinct from logical parent_identity. The backend guarantees that its root
 * continuation is blocked until the group ends. Own an allocation pin as well
 * as a tracked identity, so a reusable raw PD is never the only controller. */
BOOL kproc_clone_prepare_controller(KPROC *p, PD *controller)
{
    ASPACE *as;
    VADDR page, end;
    KPROC *identity;
    UQUAD generation;
#if CONF_WITH_PRIVATE_CLONE
    BOOL missing = FALSE, present = FALSE;
#endif
    if (!p || !p->clone_compat || p->clone_controller_pd || !controller ||
        !(generation = procmem_gen(controller)) ||
        !procmem_range_live((VADDR)(uintptr_t)controller, sizeof(PD))) return FALSE;
    identity = kproc_find(controller);
    if (identity && !kproc_retain_live(identity)) return FALSE;
    as = kaspace_backend(p->clone_compat);
    page = (VADDR)(uintptr_t)controller & ~(VADDR)(USER_PAGE_SIZE - 1);
    end = ((VADDR)(uintptr_t)controller + sizeof(PD) + USER_PAGE_SIZE - 1) & ~(VADDR)(USER_PAGE_SIZE - 1);
    /* Reuse only an exact existing writable procmem translation. Never replace
     * somebody else's mapping or unborrow a mapping owned by the shared space. */
    for (; page < end; page += USER_PAGE_SIZE) {
        PADDR physical;
        UWORD prot;
        if (!aspace_translate(as, page, &physical, &prot)) {
#if CONF_WITH_PRIVATE_CLONE
            missing = TRUE; continue;
#else
            kproc_release(identity); return FALSE;
#endif
        }
#if CONF_WITH_PRIVATE_CLONE
        present = TRUE;
#endif
        if (physical != procmem_phys_of(page) || !(prot & ASPACE_PROT_WRITE)) {
            kproc_release(identity);
            return FALSE;
        }
    }
#if CONF_WITH_PRIVATE_CLONE
    if (missing) {
        if (present || !p->parent_identity || kproc_active_space(p->parent_identity) == p->clone_compat ||
            !aspace_borrow(as, (VADDR)(uintptr_t)controller, sizeof(PD))) {
            kproc_release(identity); return FALSE;
        }
        p->clone_controller_borrowed = TRUE;
    } else {
        /* The existing translation may belong to another clone which exits
         * first. Retain this exact backend borrow independently of its raw
         * allocation pin, without remapping or granting user access. */
        if (!aspace_duplicate_borrow(as,(VADDR)(uintptr_t)controller,sizeof(PD))) {
            kproc_release(identity); return FALSE;
        }
        p->clone_controller_borrowed = TRUE;
    }
#endif
    procmem_pin((VADDR)(uintptr_t)controller, sizeof(PD), +1);
    p->clone_controller_pd = controller;
    p->clone_controller_gen = generation;
    p->clone_controller_identity = identity;
#if CONF_WITH_X86_64_MEMTEST
    if (fail_clone_controller) { fail_clone_controller = FALSE; return FALSE; }
#endif
    return TRUE;
}
void kproc_clone_commit_run(KPROC *p, KASPACE *space, void *startup, PADDR physical, uintptr_t top, BOOL wait_usage)
{
    /* Impossible-to-fail invariants already proved before the first store;
     * fail-stop on kernel misuse instead of exposing a generic guard bypass. */
    if (!p || !p->threads || !kproc_clone_run_ready(p, p->threads, space) ||
        !startup || !physical || !top) panic("unprepared clone PROCESS activation");
#if CONF_WITH_IMAGE_POLICY_TEST
    image_policy_commit(p);
#endif
#if CONF_WITH_PRIVATE_CLONE
    private_image_commit(p);
#endif
    /* All references and mappings acquired before sealing. No callbacks. */
    if (p->clone_controller_pd) {
        if (procmem_gen(p->clone_controller_pd) != p->clone_controller_gen)
            panic("clone controller identity changed");
        p->parent = p->clone_controller_pd; /* logical identity remains separate */
    }
    if(p->shared_exec) shared_exec_commit(p);
    if(p->shared_inherited) p->shared_inherited->committed=TRUE;
    p->active_space = space; p->aspace = kaspace_backend(space);
    p->clone_guarded = TRUE; p->clone_identity_only = FALSE;
    p->child_usage_at_wait = wait_usage;
    p->clone_startup = startup; p->kstack_phys = physical; p->kstack_top = top;
}
BOOL kproc_clone_sibling_ready(KPROC *p, KTHREAD *thread, KASPACE *space)
{
    KTHREAD *member;
    if (!kproc_thread_start_allowed(p) || !p->started || p->active_space != space ||
        !thread || kthread_process(thread) != p || kthread_aspace(thread) != space)
        return FALSE;
    for (member = p->threads; member; member = *kthread_next_link(member))
        if (member == thread) return TRUE;
    return FALSE;
}
void kproc_clone_commit_sibling(KPROC *p, KTHREAD *thread)
{
    if (!kproc_clone_sibling_ready(p, thread, kthread_aspace(thread)))
        panic("unprepared sibling activation");
    p->threaded = TRUE;
    p->clone_top_stack = owns_top_stack(p);
    p->clone_guarded = TRUE; /* ordinary backend installation stays forbidden */
}
BOOL kproc_clone_execution_bound(KPROC *p, KTHREAD *thread)
{
    if (p && p->threaded && kproc_clone_sibling_ready(p, thread, kthread_aspace(thread)))
        return TRUE;
    return p && p->clone_guarded && p->clone_startup && p->kstack_phys &&
        p->active_space == kthread_aspace(thread) && !p->started && kproc_thread_is_sole(p, thread);
}
void *kproc_clone_startup(PD *pd)
{
    KPROC *p = kproc_find(pd);
    return p ? p->clone_startup : NULL;
}

static BOOL kproc_begin_disposal_owned(KPROC *process, PD **pd)
{
    if (!process || process->user_copies || process->disposal_state == PROCESS_EXIT_HANDOFF ||
        process->disposal_state >= PROCESS_DISPOSING)
        return FALSE;
    if (process->threads) {
        process->disposal_state = PROCESS_DISPOSAL_PENDING;
        return FALSE;
    }
    process->disposal_state = PROCESS_DISPOSING;
    *pd = process->pd;
    return *pd != NULL;
}
BOOL kproc_begin_disposal(KPROC *process, PD **pd)
{
    KOWNER_GUARD owner_guard; kowner_enter(&owner_guard,KOWNER_PROCESS);
    BOOL result=kproc_begin_disposal_owned(process,pd);
    kowner_leave(&owner_guard);
    return result;
}

BOOL kproc_thread_is_sole(KPROC *process, KTHREAD *thread)
{
    return process && thread && process->disposal_state == PROCESS_LIVE &&
        process->pd && !process->completed && process->threads == thread &&
        !*kthread_next_link(thread) && kthread_process(thread) == process;
}

static VADDR elf_user_entry(const KPROC *process)
{
#if CONF_WITH_ELF_SHARED
    if (process->interp_entry)
        return process->interp_entry;
#endif
    return process->layout.entry;
}

/* The initial ELF stack pages are already backed. Respect the inherited
 * limit and extend the mapping downwards when there is no demand paging. */
static BOOL elf_stack_limit(ASPACE *as, VADDR *low, VADDR size)
{
    VADDR bottom = USER_STACK_TOP - size;

    if (*low < bottom || *low >= USER_STACK_TOP)
        return FALSE;
#if CONF_WITH_DEMAND_PAGING
    UNUSED(as);
#else
    if (*low != bottom &&
        !aspace_map_private(as, bottom, *low - bottom, ASPACE_PROT_USER | ASPACE_PROT_WRITE))
        return FALSE;
    *low = bottom;
#endif
    return TRUE;
}

#if CONF_WITH_EXEC_REPLACE
static UQUAD last_exec_replacement_ticket;


static BOOL exec_replacement_source(KPROC *process,KTHREAD *thread,KASPACE *selected,KPROC *image)
{
    KPROC *peer;
    KASPACE *original=kproc_active_space(process);
    if (!original || !selected || original==selected ||
        !kproc_thread_is_sole(process,thread) || !kthread_is_executing(thread) ||
        kthread_aspace(thread)!=original || !process->started || process->pending_space ||
        process->mapping_preparation || process->user_copies || process->exec_committing || process->lost ||
        kaspace_mutation_busy(original) || kaspace_mutation_busy(selected) ||
        !aspace_root(kaspace_backend(selected)) ||
        aspace_root(kaspace_backend(selected))==aspace_root(kaspace_backend(original))) return FALSE;
    if (process->group_exiting) return FALSE;
    for (peer=kproc_list;peer;peer=peer->next) {
        /* Initial replacement policy excludes all source peers. A selected
         * image root is private staging, not another PROCESS's execution or
         * construction, even when its caller retains a root reference. */
        if ((peer!=process && exec_space_associated(peer,original)) ||
            (exec_space_associated(peer,selected) &&
                (peer!=image || !kproc_exec_image_pending(image,selected,FALSE)))) return FALSE;
    }
    return TRUE;
}

LONG kproc_exec_replacement_claim(KPROC *process,KTHREAD *thread,KASPACE *selected,UQUAD *ticket)
{
    if (!ticket || *ticket) return EINVAL;
    if (!exec_replacement_source(process,thread,selected,NULL) || process->exec_replacement_ticket)
        return EACCDN;
    if (last_exec_replacement_ticket==~(UQUAD)0) return EAGAIN;
    *ticket=++last_exec_replacement_ticket;
    process->exec_replacement_ticket=*ticket;
    return E_OK;
}

BOOL kproc_exec_replacement_matches(KPROC *process,KTHREAD *thread,KASPACE *source,
                                  KASPACE *selected,KPROC *image,UQUAD ticket)
{
    return process && ticket && process->exec_replacement_ticket==ticket &&
        process->active_space==source && exec_replacement_source(process,thread,selected,image);
}

void kproc_exec_replacement_drop(KPROC *process,UQUAD ticket)
{
    if (!process || !ticket || process->exec_replacement_ticket!=ticket)
        panic("exec replacement: preparation ticket ownership lost");
    process->exec_replacement_ticket=0;
}

LONG kproc_exec_image_select(KPROC *image,KASPACE *selected)
{
    KASPACE *owned;
    KPROC *peer;
    if (!image || !selected ||
        !kproc_clone_target_ready(image,NULL) || image->exec_image_staging ||
        image->mapping_preparation || image->mapping_members || image->prepared_mapping_members)
        return EACCDN;
    for (peer=kproc_list;peer;peer=peer->next)
        if (exec_space_associated(peer,selected)) return EACCDN;
    owned=kaspace_share(selected);
    if (!owned) return ENSMEM;
    image->exec_image_staging=TRUE;
    image->pending_space=owned;
    return E_OK;
}

/* A staged ELF image lives in the selected root; a classic PRG in the
 * container's own TPA, with its text extent recorded by the loader. */
static BOOL exec_image_loaded(const KPROC *image,const KASPACE *selected)
{
    if (image->has_image) return image->pending_as==kaspace_backend(selected);
#if KPROC_LEGACY_PRG
    return image->legacy && image->legacy_text_recorded && image->legacy_text_bytes;
#else
    return FALSE;
#endif
}

BOOL kproc_exec_image_pending(const KPROC *image,const KASPACE *selected,BOOL complete)
{
    return image && image->pd && !image->completed && image->disposal_state==PROCESS_LIVE &&
        !image->started && !image->active_space && !image->threads && !image->lost &&
        !image->mapping_preparation && !image->mapping_members && !image->prepared_mapping_members &&
        image->exec_image_staging && image->pending_space==selected &&
        (!complete || exec_image_loaded(image,selected));
}

/* Pexec(200) image bundle (doc/exec-replacement.txt). Owns everything the
 * source PROCESS will adopt at commit, including the staging container's
 * basepage, TPA and environment; nothing in the source changes here. */
struct kproc_exec_image {
    KPROC *source, *image;          /* retained identities */
    KASPACE *space;                 /* retained selected root */
    KASPACE_MEMBER *members;        /* source's membership in the new root */
    KASPACE_SCOPE *allocation_scope; /* borrowed from members */
    THREAD_STARTUP_DRAFT *startup;  /* fresh stacks and entry leases for the relaunch */
    ULONG ancestors;
    VADDR entry, stack_top, stack_low, stack_size;
#if CONF_WITH_PRIVATE_CLONE
    /* A private-VM clone's basepage is its logical one (#1003). Read
     * the parent link and load drive there during preparation. */
    BOOL logical;
    USERPTR_T(PD) parent_link;
    char lddrv;
    /* Taken at the commit: the clone's compatibility borrows in the old
     * root, at the old basepage's addresses, released at retirement. */
    KASPACE *compat;
    UBYTE compat_maps;
    VADDR compat_tpa, compat_tpa_bytes, compat_env, compat_env_bytes;
    PD *compat_controller;
#endif
    /* After the commit: what the source PROCESS gave up, retired off-root */
    BOOL committed;
    KASPACE *old_space, *image_space;
    KASPACE_MEMBER *old_members;
};

#if CONF_WITH_EXEC_REPLACEMENT_TEST
static UWORD exec_image_fail_stage;
void kproc_exec_image_test_fail_after(UWORD stage) { exec_image_fail_stage = stage; }
static BOOL exec_image_injected(UWORD stage)
{
    if (exec_image_fail_stage != stage) return FALSE;
    exec_image_fail_stage = 0; return TRUE;
}
#else
#define exec_image_injected(stage) FALSE
#endif

/* The source's own ancestors page, copied into the new root. Exec keeps the
 * parent chain; only the copies' p_env follows the new environment block.
 * A private-VM clone's chain is the one its logical basepage links to: the
 * copy of the page its parent had, whose length it walks (the page is
 * read-only to the program, so the chain is the kernel's own). */
static BOOL exec_image_ancestors(const KPROC *source, ASPACE *as, const UBYTE *env,
                                 BOOL walk, ULONG *count)
{
    /* Owned by this preparation, not static: two PROCESSes may prepare at
     * once if either copy blocks. */
    PD *copy;
    ULONG n = walk ? USER_ANCESTORS : source->ancestors, i;
    BOOL ok;
    *count = 0;
    if (!n) return TRUE;
    if (n > USER_ANCESTORS || !source->aspace) return FALSE;
    copy = kalloc(USER_ANCESTORS * sizeof(PD));
    if (!copy) return FALSE;
    ok = aspace_copy_from_user(source->aspace, copy, USER_ANCESTORS_VA, n * sizeof(PD));
    if (ok && walk)
        for (n = 1; n < USER_ANCESTORS &&
             (VADDR)(uintptr_t)USERPTR_TO_PTR(copy[n - 1].p_parent) ==
             USER_ANCESTORS_VA + n * sizeof(PD); n++)
            ;
    for (i = 0; ok && i < n; i++)
        copy[i].p_env = PTR_TO_USERPTR((char *)env);
    ok = ok && aspace_load_private(as, USER_ANCESTORS_VA, 4096, ASPACE_PROT_USER, copy, n * sizeof(PD));
    kfree(copy);
    if (ok) *count = n;
    return ok;
}

/* A started, single-THREAD private-VM clone (what Pfork/Pvfork create,
 * #1003) replaces itself like any other PROCESS; every other guarded clone
 * shares a root, a THREAD group or compatibility state with a peer. */
static BOOL exec_private_clone(const KPROC *process)
{
#if CONF_WITH_PRIVATE_CLONE
    /* Its compatibility borrows (factory basepage, environment, exit
     * controller) are in its own root, which the replacement retires. */
    return process->clone_guarded && !process->threaded &&
        (!process->clone_compat || process->clone_compat == process->active_space) &&
        !process->shared_exec && !process->shared_inherited &&
        process->private_image && process->private_image->committed && process->logical_context;
#else
    UNUSED(process);
    return FALSE;
#endif
}

/* Sources this PROCESS-local replacement cannot carry into a new image. */
static BOOL exec_image_source_ok(const KPROC *source, const KPROC *image)
{
    int i;
    if (!source || !source->pd || !source->started || !source->active_space || !source->aspace ||
        source->kstack_phys)
        return FALSE;
    if (source->shared_exec || source->shared_inherited ||
        (source->clone_guarded && !exec_private_clone(source)) ||
        (source->clone_compat && !exec_private_clone(source)) || source->clone_startup)
        return FALSE;
#if CONF_WITH_USER_CALLBACKS
    if (user_callback_owner_active(source->pd) || user_callback_owner_failed(source->pd))
        return FALSE;
#endif
    /* A child still being launched; the staging container's own basepage and
     * environment, which its loader borrowed from the source, are not one. */
    for (i = 0; i < KPROC_BORROWS; i++)
        if (source->borrowed[i].bytes &&
            (!image || (source->borrowed[i].va != (VADDR)(uintptr_t)image->user_start &&
                        source->borrowed[i].va != (VADDR)(uintptr_t)image->env_start)))
            return FALSE;
    return TRUE;
}

void kproc_exec_image_abort(KPROC_EXEC_IMAGE **handle)
{
    KPROC_EXEC_IMAGE *b;
    if (!handle || !*handle) return;
    b = *handle;
    if (b->committed) panic("exec image: abort after commit");
    *handle = NULL;
    /* Mappings live in the selected root and go with it; the caller still
     * owns that root and the staging container. */
    thread_startup_abort(&b->startup);
    kaspace_member_release(&b->members);
    kaspace_put(b->space);
    kproc_release(b->image);
    kproc_release(b->source);
    kfree(b);
}

LONG kproc_exec_image_prepare(KPROC *source, KPROC *image, KASPACE *selected, KPROC_EXEC_IMAGE **out)
{
    KPROC_EXEC_IMAGE *b;
    ASPACE *as;
    PD *parent, *exit_parent;
    LONG error = ENSMEM;
    if (!out || *out) return EINVAL;
    if (!selected || !kproc_exec_image_pending(image, selected, TRUE) ||
        !exec_image_source_ok(source, image) || kproc_active_space(source) == selected)
        return EACCDN;
    as = kaspace_backend(selected);
    b = kalloc(sizeof(*b));
    if (!b) return ENSMEM;
    memset(b, 0, sizeof(*b));
    b->source = kproc_retain_live(source);
    b->image = kproc_retain_live(image);
    b->space = kaspace_share(selected);
    if (!b->source || !b->image || !b->space || exec_image_injected(1)) goto failed;
#if CONF_WITH_PRIVATE_CLONE
    if (source->logical_context) {
        PD logical;
        if (!source->logical_basepage ||
            !aspace_copy_from_user(source->aspace, &logical, source->logical_basepage, sizeof(PD)))
            goto failed;
        b->logical = TRUE;
        b->parent_link = logical.p_parent;
        b->lddrv = logical.p_lddrv;
    }
#endif
    /* The loader is done with the container's blocks: drop the source's
     * supervisor-only borrows of them, which would otherwise outlive the
     * commit as stale records of the source. Disposing the container on
     * failure would drop them the same way. */
    kproc_unborrow(image->env_start);
    kproc_unborrow(image->user_start);
    /* 2: the source's membership in the new root, and its scopes. */
    if (kaspace_member_new(selected, source->number, source, &b->members) || exec_image_injected(2))
        goto failed;
    b->allocation_scope = kaspace_member_scope(b->members);
    if (exec_image_injected(3)) goto failed;
    /* 4: the new basepage/TPA and environment: the container's, which the
     * source adopts at commit. An ELF image runs from private pages and its
     * TPA is data; a classic PRG runs from its TPA, with only its recorded
     * text extent executable, exactly as for an ordinary launch. */
    if (!aspace_map_procmem(as, (VADDR)(uintptr_t)image->env_start,
                            (VADDR)(image->env_end - image->env_start),
                            ASPACE_PROT_WRITE | ASPACE_PROT_USER) ||
        !aspace_map_procmem(as, (VADDR)(uintptr_t)image->user_start,
                            (VADDR)(image->user_end - image->user_start),
                            ASPACE_PROT_WRITE | ASPACE_PROT_USER))
        goto failed;
#if KPROC_LEGACY_PRG
    if (image->legacy &&
        !aspace_mark_procmem_text(as, (VADDR)(uintptr_t)image->user_start + sizeof(PD),
                                  image->legacy_text_bytes))
        goto failed;
#endif
    if (exec_image_injected(4)) goto failed;
    /* 5: the PD exit status is written through, as for the original launch. */
    parent = source->parent;
    exit_parent = source->async_parent ? source->async_parent : parent;
    if (!exit_parent ||
        !aspace_map_procmem(as, (VADDR)(uintptr_t)exit_parent, sizeof(PD), ASPACE_PROT_WRITE))
        goto failed;
    if (!source->async_parent && parent != ksched_controller_pd() &&
        !aspace_map_procmem(as, (VADDR)(uintptr_t)ksched_controller_pd(), sizeof(PD), ASPACE_PROT_WRITE))
        goto failed;
    if (exec_image_injected(5)) goto failed;
    /* 6: ancestors and the per-root runtime pages. */
    {
        BOOL walk = FALSE;
#if CONF_WITH_PRIVATE_CLONE
        if (b->logical)
            walk = (VADDR)(uintptr_t)USERPTR_TO_PTR(b->parent_link) == USER_ANCESTORS_VA;
        if (b->logical && !walk) b->ancestors = 0; else
#endif
        if (!exec_image_ancestors(source, as, image->env_start, walk, &b->ancestors))
            goto failed;
    }
#if CONF_WITH_USER_CALLBACKS
    if (!user_callback_image_load(as)) goto failed;
#endif
    if (exec_image_injected(6)) goto failed;
    /* 7: the stack. Keep the PROCESS's Psetlimit() size. A classic PRG
     * starts in its TPA. ELF vector entry uses the loader's initial stack. */
    b->stack_size = source->stack_size;
#if KPROC_LEGACY_PRG
    if (image->legacy) {
        /* the text start the kernel recorded, not the basepage, which
         * is no longer mapped in the space this runs in */
        b->entry = (VADDR)(uintptr_t)image->user_start + sizeof(PD);
        b->stack_top = (VADDR)(uintptr_t)image->user_end & ~(VADDR)3;
        b->stack_low = 0;
    } else
#endif
    {
    if (source->stack_size && USER_STACK_TOP - source->stack_size - USER_PAGE_SIZE <
        ((image->layout.end + USER_PAGE_SIZE - 1) & ~(USER_PAGE_SIZE - 1)) + USER_IMAGE_SLACK)
        goto failed;
    if (image->standard_entry) {
        b->stack_low = image->stack_low;
        if (!elf_stack_limit(as, &b->stack_low, b->stack_size ? b->stack_size : USER_STACK_SIZE))
            goto failed;
        b->entry = elf_user_entry(image);
        b->stack_top = image->initial_rsp;
    } else
    {
        VADDR bytes = b->stack_size ? b->stack_size : USER_STACK_SIZE;
#if CONF_WITH_DEMAND_PAGING
        /* Lazy, as for an ordinary launch, except for the page the entry
         * frame lands in: the relaunch's startup lease needs it resident. */
        bytes = USER_PAGE_SIZE;
#endif
        if (!aspace_map_private(as, USER_STACK_TOP - bytes, bytes, ASPACE_PROT_WRITE | ASPACE_PROT_USER))
            goto failed;
        b->stack_low = USER_STACK_TOP - bytes;
        b->entry = image->layout.entry;
        b->stack_top = USER_STACK_TOP - 8;   /* RSP + 8 divisible by 16 */
    }
    }
    if (!b->entry || exec_image_injected(7)) goto failed;
    /* 8: fresh scheduler/syscall stacks and leases on the new entry and the
     * resident stack; the old ones stay in use until retirement. The lease
     * needs the entry page resident; a file-backed image's is demand-faulted,
     * so materialize it as clone_start_entry() does. */
    error = proc_clone_back_range(selected, b->entry, 1,
                                  ASPACE_PROT_USER | ASPACE_PROT_EXEC);
    if (error) goto failed;
    error = ENSMEM;
    {
        THREAD_STARTUP_ARGS args = {0};
        args.entry = b->entry; args.argument = 0; args.flags = 0;
        if (b->stack_low) {
            args.stack_base = b->stack_low; args.stack_size = (ULONG)(USER_STACK_TOP - b->stack_low);
        } else {    /* a classic PRG: the top of its TPA */
            args.stack_base = (b->stack_top - 256) & ~(VADDR)15; args.stack_size = 256;
        }
        error = thread_startup_prepare_program(selected, &args, &b->startup);
        if (error) goto failed;
        error = ENSMEM;
    }
    if (exec_image_injected(8)) goto failed;
    *out = b;
    return E_OK;
failed:
    kproc_exec_image_abort(&b);
    return error;
}

/* Every precondition of kproc_exec_image_commit(), checked in the masked,
 * no-yield publication window and again by the commit itself. */
BOOL kproc_exec_image_sealable(const KPROC_EXEC_IMAGE *b)
{
    const KPROC *s, *i;
    if (!b || b->committed || !b->source || !b->image || !b->space || !b->members) return FALSE;
    s = b->source; i = b->image;
    return kproc_exec_image_pending(i, b->space, TRUE) &&
        exec_image_source_ok(s, NULL) && s->active_space != b->space &&
        s->disposal_state == PROCESS_LIVE && !s->completed && !s->completion_pending &&
        kproc_exec_generation_capacity(s) &&
        kaspace_member_matches(b->members, b->space, s->number, s) &&
        procmem_gen(s->user_start) == s->tpa_gen && procmem_gen(s->env_start) == s->env_gen &&
        procmem_gen(i->user_start) == i->tpa_gen && procmem_gen(i->env_start) == i->env_gen &&
        procmem_owner(i->user_start) == i->pd && procmem_owner(i->env_start) == i->pd;
}

/* References to a PROCESS's basepage held by other records move with it. */
static void exec_image_rekey(PD *old, PD *new)
{
    KPROC *k;
    for (k = kproc_list; k; k = k->next) {
        if (k->parent == old) k->parent = new;
        if (k->creator == old) k->creator = new;
        if (k->async_parent == old) k->async_parent = new;
    }
}

/* No-fail, no-allocation, no-callback commit, at the quiescent scheduler root
 * (anchor) or in the launcher frame (nested child). As in FreeMiNT, the new
 * program gets its own basepage: the source PROCESS (identity, PID, THREAD,
 * descriptors, directories, parent, children, limits, accounting) adopts the
 * staging container's basepage, TPA, environment, root, image and stack, and
 * the container takes the old basepage, TPA and environment. Every block
 * stays owned by the basepage it is in, so the container's later disposal
 * frees the old program's memory, and the old root goes to the bundle; both
 * are retired off this stack. The scheduler moves its own basepage
 * references (ksched), and the open-file owners move here. */
void kproc_exec_image_commit(KPROC_EXEC_IMAGE *b)
{
    KPROC *s, *i;
    PD *old, *new;
    UBYTE *start, *end;
    UQUAD gen;
    UWORD k;
    if (!kproc_exec_image_sealable(b)) panic("exec image: commit preconditions changed");
    s = b->source; i = b->image; old = s->pd; new = i->pd;
#if CONF_WITH_USER_CALLBACKS
    /* Stop delivery before rekeying the PROCESS. The old basepage's
     * disposal releases the registrations and their queued references. */
    user_callback_revoke(s->callbacks);
    i->callbacks = s->callbacks;
    s->callbacks = NULL;
    s->resume_rsp = 0;
#endif
#if ARCH_M68K
    memset(s->trap_handlers, 0, sizeof(s->trap_handlers));
    s->aes_context = 0;
#endif
#if CONF_WITH_SIGNALS
    ksignal_exec(&s->signals);
#endif
    /* The image has no set-ID authority. Preserve the active identity and
     * groups, and give the new image the usual exec saved-ID baseline. */
    save_effective_ids(s);
    /* The basepage identity: PD, TPA and environment change places. */
    s->pd = new; i->pd = old;
    s->runtime_source = 0; s->runtime_prefix = 0; s->runtime_page = FALSE;
    start = s->user_start; end = s->user_end; gen = s->tpa_gen;
    s->user_start = i->user_start; s->user_end = i->user_end; s->tpa_gen = i->tpa_gen;
    i->user_start = start; i->user_end = end; i->tpa_gen = gen;
    start = s->env_start; end = s->env_end; gen = s->env_gen;
    s->env_start = i->env_start; s->env_end = i->env_end; s->env_gen = i->env_gen;
    i->env_start = start; i->env_end = end; i->env_gen = gen;
    /* Root and memberships: owning references move, none is taken. */
    b->old_space = s->active_space; b->old_members = s->mapping_members;
    s->active_space = b->space; b->space = NULL;
    s->aspace = kaspace_backend(s->active_space);
    s->mapping_members = b->members; b->members = NULL;
    s->allocation_scope = b->allocation_scope;
    s->scoped_mmap = NULL;
    b->allocation_scope = NULL;
    b->image_space = i->pending_space;
    i->pending_space = NULL; i->pending_as = NULL;
    i->exec_image_staging = FALSE;
    /* Image, interpreter and stack. */
    s->layout = i->layout; s->has_image = i->has_image;
    i->has_image = FALSE; memset(&i->layout, 0, sizeof(i->layout));
#if CONF_WITH_ELF_SHARED
    s->image_backed = i->image_backed;
    i->image_backed = FALSE;
#endif
#if CONF_WITH_IMAGE_POLICY_TEST
    s->image_policy_only = FALSE;
#endif
#if CONF_WITH_ELF_SHARED
    s->interpreter_layout = i->interpreter_layout;
    s->interp_entry = i->interp_entry; s->interp_bytes = i->interp_bytes;
    i->interp_entry = i->interp_bytes = 0;
    memset(&i->interpreter_layout, 0, sizeof(i->interpreter_layout));
#endif
    s->standard_entry = i->standard_entry; s->initial_rsp = i->initial_rsp;
    i->standard_entry = FALSE; i->initial_rsp = 0;
    s->legacy = i->legacy; i->legacy = FALSE;
#if KPROC_LEGACY_PRG
    s->legacy_text_bytes = i->legacy_text_bytes; s->legacy_text_recorded = i->legacy_text_recorded;
    i->legacy_text_bytes = 0; i->legacy_text_recorded = FALSE;
#if CONF_WITH_IMAGE_POLICY_TEST
    s->legacy_text_entry = i->legacy_text_entry; i->legacy_text_entry = 0;
#endif
#endif
    s->entry = s->legacy ? 0 : b->entry;   /* a classic PRG starts at its p_tbase */
    s->stack_top = b->stack_top;
    s->stack_low = b->stack_low; s->stack_size = b->stack_size;
    s->ancestors = b->ancestors;
    /* Views of the old root never authenticate mappings of the new one. */
    for (k = 0; k < 5; k++) s->reservation_birth[k] = 0;
    memcpy(s->executable_name, i->executable_name, sizeof(s->executable_name));
    /* Keep the same PROCESS's filesystem state across the image swap. */
    new->p_curdrv = s->curdrive;
#if CONF_WITH_PRIVATE_CLONE
    if (b->logical) {
        /* A private-VM clone's basepage was its logical one; its factory
         * basepage and the snapshot of its parent's image go with the
         * container, and it is no longer a clone of anything. */
        new->p_parent = b->parent_link;
        new->p_lddrv = b->lddrv;
        i->private_image = s->private_image; s->private_image = NULL;
        if (s->clone_compat) {
            b->compat = s->clone_compat; b->compat_maps = s->clone_maps;
            b->compat_tpa = (VADDR)(uintptr_t)i->user_start;
            b->compat_tpa_bytes = (VADDR)(i->user_end - i->user_start);
            b->compat_env = (VADDR)(uintptr_t)i->env_start;
            b->compat_env_bytes = (VADDR)(i->env_end - i->env_start);
            if (s->clone_controller_borrowed) b->compat_controller = s->clone_controller_pd;
            s->clone_controller_borrowed = FALSE;
            s->clone_compat = NULL; s->clone_maps = 0;
        }
        s->logical_context = FALSE;
        s->logical_basepage = s->logical_environment = 0;
        s->logical_bp_bytes = s->logical_env_bytes = 0;
        s->clone_guarded = FALSE; s->clone_top_stack = FALSE;
    } else
#endif
    {
        new->p_parent = old->p_parent;
        new->p_lddrv = old->p_lddrv;
    }
    new->p_xdta = PTR_TO_USERPTR((DTA *)new->p_cmdlin);
    exec_image_rekey(old, new);
    fs_exec_rekey_owner(old, new);
#if CONF_WITH_CUIS
    cuis_exec_rekey(old, new);
#endif
    b->committed = TRUE;
}

/* After the commit, on the relaunched execution's own fresh stack: the old
 * root, with every old mapping, and the old memberships. The container is
 * disposed by its owner, the replacement receipt. */
#if CONF_WITH_EXEC_REPLACEMENT_TEST
KPROC *kproc_test_retain_pid(WORD pid)
{
    KPROC *k;
    for (k = kproc_list; k; k = k->next)
        if (k->pid == pid && k->pd) return kproc_retain(k->pd);
    return NULL;
}
#endif
THREAD_STARTUP_DRAFT *kproc_exec_image_take_startup(KPROC_EXEC_IMAGE *b)
{
    THREAD_STARTUP_DRAFT *startup;
    if (!b || b->committed || !b->startup) return NULL;
    startup = b->startup; b->startup = NULL;
    return startup;
}

void kproc_exec_image_retire(KPROC_EXEC_IMAGE **handle)
{
    KPROC_EXEC_IMAGE *b;
    if (!handle || !*handle) return;
    b = *handle;
    if (!b->committed || b->space || b->members || b->startup)
        panic("exec image: retiring an uncommitted bundle");
    *handle = NULL;
#if CONF_WITH_PRIVATE_CLONE
    /* A clone's compatibility borrows go before the container frees the
     * old basepage and environment, in kproc_clone_drop_compat()'s order.
     * The exit controller's pin stays with the PROCESS. */
    if (b->compat) {
        if (b->compat_controller)
            aspace_unborrow(kaspace_backend(b->compat), (VADDR)(uintptr_t)b->compat_controller, sizeof(PD));
        if ((b->compat_maps & 2) && !kaspace_retire_borrow(b->compat, b->compat_env, b->compat_env_bytes))
            panic("exec image: held clone environment retirement");
        if ((b->compat_maps & 1) && !kaspace_retire_borrow(b->compat, b->compat_tpa, b->compat_tpa_bytes))
            panic("exec image: held clone basepage retirement");
        kaspace_put(b->compat); b->compat = NULL;
    }
#endif
    kaspace_member_release(&b->old_members);
    kaspace_attachment_release_owner(b->old_space, b->source->number, b->source);
    kaspace_put(b->old_space);
    kaspace_put(b->image_space);
    kproc_release(b->image);
    kproc_release(b->source);
    kfree(b);
}
#if CONF_WITH_EXEC_REPLACE
BOOL kproc_exec_handoff_allowed(KPROC *process, KTHREAD *thread, BOOL replacing)
{
    KPROC *peer;
    if (!process || !process->pd || process->disposal_state != PROCESS_LIVE ||
        process->completed || process->completion_pending || !process->started ||
        !process->active_space || process->pending_space || process->kstack_phys ||
        !kproc_thread_is_sole(process, thread) || !kthread_is_executing(thread) ||
        kthread_aspace(thread) != process->active_space || process->lost || process->mapping_preparation ||
        process->user_copies || process->exec_committing || !process->exec_replacement_ticket != !replacing ||
        (process->clone_guarded && (!replacing || !exec_private_clone(process))) ||
        kaspace_mutation_busy(process->active_space)) return FALSE;
#if CONF_WITH_IMAGE_POLICY_TEST
    if (process->image_preparation) return FALSE;
#endif
    if (process->group_exiting) return FALSE;
    for (peer = kproc_list; peer; peer = peer->next)
        if (peer != process && exec_space_associated(peer, process->active_space)) return FALSE;
    return TRUE;
}
#endif
#endif

static BOOL sole_execution_thread(KPROC *process, KTHREAD *thread)
{
    return thread && process->threads == thread &&
        !*kthread_next_link(thread) && kthread_is_executing(thread);
}

static BOOL kproc_prepare_thread_exit_handoff_owned(KPROC *process, KTHREAD *thread)
{
    if (!process || process->disposal_state != PROCESS_LIVE ||
        process->completed || !process->pd)
        return FALSE;
    if (thread && !sole_execution_thread(process, thread)) {
        if (process->threaded && kthread_is_executing(thread) &&
            kproc_clone_sibling_ready(process, thread, kthread_aspace(thread)))
            return TRUE; /* only this execution stops; PROCESS remains live */
        return FALSE;
    }
    /* A copy owned by another execution retains PROCESS resources, not this
     * sibling's continuation. Only the final PROCESS handoff must wait. */
    if (process->user_copies || (!thread && process->threads)) return FALSE;
    process->disposal_state = PROCESS_EXIT_HANDOFF;
#if CONF_WITH_SIGNALS
    ksignal_cancel_timers(&process->signals);
#endif
    return TRUE;
}
BOOL kproc_prepare_thread_exit_handoff(KPROC *process, KTHREAD *thread, BOOL *final, UWORD *status)
{
    KOWNER_GUARD owner_guard;
    BOOL result;

    if (!final || !status)
        return FALSE;
    kowner_enter(&owner_guard, KOWNER_PROCESS);
    result = kproc_prepare_thread_exit_handoff_owned(process, thread);
    if (result) {
        *final = process->disposal_state == PROCESS_EXIT_HANDOFF;
        /* Commit the status with the handoff so an IRQ cannot change the
         * final PROCESS's exit reason after the caller snapshots it. */
        (void)kproc_group_status_owned(process, status);
    }
    kowner_leave(&owner_guard);
    return result;
}

static BOOL kproc_finish_thread_handoff_owned(KPROC *process, KTHREAD *thread)
{
    if (!process || !kthread_is_executing(thread)) return FALSE;
    if (process->disposal_state == PROCESS_EXIT_HANDOFF && sole_execution_thread(process, thread)) {
        process->threads = NULL;
        return TRUE;
    }
    if (process->threaded && process->disposal_state == PROCESS_LIVE &&
        kproc_clone_sibling_ready(process, thread, kthread_aspace(thread))) {
        kproc_thread_detach(process, thread, *kthread_next_link(thread));
        return TRUE;
    }
    return FALSE;
}
BOOL kproc_finish_thread_handoff(KPROC *process, KTHREAD *thread)
{
    KOWNER_GUARD owner_guard; kowner_enter(&owner_guard,KOWNER_PROCESS);
    BOOL result=kproc_finish_thread_handoff_owned(process,thread);
    kowner_leave(&owner_guard);
    return result;
}

static BOOL kproc_exit_handoff_pending_owned(const KPROC *process)
{
    return process && process->disposal_state == PROCESS_EXIT_HANDOFF;
}
BOOL kproc_exit_handoff_pending(const KPROC *process)
{
    KOWNER_GUARD owner_guard; kowner_enter(&owner_guard,KOWNER_PROCESS);
    BOOL result=kproc_exit_handoff_pending_owned(process);
    kowner_leave(&owner_guard);
    return result;
}

static BOOL kproc_commit_exit_handoff_owned(KPROC *process, PD **pd)
{
    if (!process || process->disposal_state != PROCESS_EXIT_HANDOFF ||
        process->threads || !process->pd)
        return FALSE;
    process->disposal_state = PROCESS_DISPOSING;
    *pd = process->pd;
    return TRUE;
}
BOOL kproc_commit_exit_handoff(KPROC *process, PD **pd)
{
    KOWNER_GUARD owner_guard; kowner_enter(&owner_guard,KOWNER_PROCESS);
    BOOL result=kproc_commit_exit_handoff_owned(process,pd);
    kowner_leave(&owner_guard);
    return result;
}

BOOL kproc_begin_exit(PD *pd)
{
    PD *claimed;
    return kproc_begin_disposal(kproc_find(pd), &claimed) && claimed == pd;
}

static BOOL kproc_request_completion_owned(KPROC *process, KTHREAD *thread, UWORD status)
{
    if (!process || !process->started || !thread || process->threads != thread ||
        *kthread_next_link(thread) || !kthread_is_stopped(thread) ||
        process->completed || process->disposal_state != PROCESS_LIVE)
        return FALSE;
    process->completion_pending = TRUE;
    process->pending_status = status;
    process->disposal_state = PROCESS_DISPOSAL_PENDING;
    return TRUE;
}
BOOL kproc_request_completion(KPROC *process, KTHREAD *thread, UWORD status)
{
    KOWNER_GUARD owner_guard; kowner_enter(&owner_guard,KOWNER_PROCESS);
    BOOL result=kproc_request_completion_owned(process,thread,status);
    kowner_leave(&owner_guard);
    return result;
}

static BOOL kproc_pending_completion_owned(const KPROC *process, UWORD *status)
{
    if (!process || !process->completion_pending)
        return FALSE;
    if (status)
        *status = process->pending_status;
    return TRUE;
}
BOOL kproc_pending_completion(const KPROC *process, UWORD *status)
{
    KOWNER_GUARD owner_guard; kowner_enter(&owner_guard,KOWNER_PROCESS);
    BOOL result=kproc_pending_completion_owned(process,status);
    kowner_leave(&owner_guard);
    return result;
}

void kproc_require_exit_thread(PD *pd, KTHREAD *thread)
{
    KPROC *process = kproc_find(pd);
    if (process && process->threads && !sole_execution_thread(process, thread)) {
        if (process->threaded && kthread_is_executing(thread) &&
            kproc_clone_sibling_ready(process, thread, kthread_aspace(thread))) return;
        panic("xterm: unsupported attached threads");
    }
}

void kproc_require_no_threads(PD *pd)
{
    KPROC *process = kproc_find(pd);
    if (process && process->threads)
        panic("xterm: attached non-runnable threads");
}

static BOOL kproc_thread_detach_owned(KPROC *process, KTHREAD *thread, KTHREAD *next)
{
    KTHREAD **link;

    for (link = &process->threads; *link; link = kthread_next_link(*link))
        if (*link == thread) {
            *link = next;
            return !process->threads && process->disposal_state == PROCESS_DISPOSAL_PENDING;
        }
    panic("kproc_thread_detach: not a member");
}
BOOL kproc_thread_detach(KPROC *process, KTHREAD *thread, KTHREAD *next)
{
    KOWNER_GUARD owner_guard; kowner_enter(&owner_guard,KOWNER_PROCESS);
    BOOL result=kproc_thread_detach_owned(process,thread,next);
    kowner_leave(&owner_guard);
    return result;
}

static void retire_process_borrows(KPROC *process)
{
    ULONG i;
    for(i=0;i<KPROC_BORROWS;i++) if(process->borrowed[i].bytes) {
        VADDR address=process->borrowed[i].va,bytes=process->borrowed[i].bytes;
        if(!process->active_space || process->borrowed[i].generation!=
                procmem_gen((void *)(uintptr_t)address))
            panic("retiring PROCESS borrow incarnation changed");
        /* The backend owns the exact original pin; a different PROCESS's
         * duplicate remains independent. Consume before cleanup can reenter. */
        process->borrowed[i].bytes=0;
        if(!kaspace_retire_borrow(process->active_space,address,bytes))
            panic("retiring PROCESS borrow has no cleanup owner");
    }
}

static KPROC *kproc_claim_destroy(PD *pd)
{
    KPROC *process;
    KOWNER_GUARD guard; kowner_enter(&guard,KOWNER_PROCESS);
    process=kproc_find(pd);
    if(process && (process->destroying_pd==pd || process->user_copies))process=NULL;
    if(process) {
        if(process->threads)panic("kproc_destroy: attached non-runnable threads");
        /* Close live retain/THREAD admission before the first service callback.
         * Observer identity and cleanup lookup remain available until detach. */
        process->disposal_state=PROCESS_DISPOSING;
        process->destroying_pd=pd;
        process->file_cleanup_started=TRUE;
#if CONF_WITH_SIGNALS
        ksignal_cancel_timers(&process->signals);
        if (process->started || process->job_published) job_membership_changed(process,&process->job);
#endif
    }
    kowner_leave(&guard);
    return process;
}
void kproc_destroy(PD *pd)
{
    KPROC *kproc=kproc_claim_destroy(pd);
    if(!kproc)return;
    {
            KPROC *launcher = kproc->parent_identity;
            if (launcher && !launcher->pd) launcher = NULL;

            if (kproc->threads)
                panic("kproc_destroy: attached non-runnable threads");
            kproc->file_cleanup_started=TRUE;
#if CONF_WITH_SIGNALS && CONF_WITH_VOLUMEFS
            if (kproc->job.session == kproc->number)
                pty_session_hangup(kproc->job.session);
#endif
#if CONF_WITH_IMAGE_POLICY_TEST
            image_policy_cancel(kproc);
#endif

#if CONF_WITH_CUIS
            cuis_process_exit(pd);
#endif
#if CONF_WITH_USER_CALLBACKS
            user_callback_process_exit(pd);
#endif
            kthread_forget_completions(kproc);
            /* The live-registry cursor must be detached before child cleanup
             * can reenter. Preserve closed admission through that cleanup and
             * the later payload wipe; this address owns no PD resource. */
            kproc->destroying_pd=pd;
            {
                KPROC **link;
                KOWNER_GUARD guard; kowner_enter(&guard,KOWNER_PROCESS);
                /* Early service callbacks can retire preceding registry nodes.
                 * Find the retained identity afresh; carry no cursor across them. */
                for(link=&kproc_list;*link && *link!=kproc;link=&(*link)->next) { }
                if(!*link)panic("PROCESS destroy lost lookup ownership");
                *link=kproc->next;
                kproc->next=retired_processes;retired_processes=kproc;
                kowner_leave(&guard);
            }
            /* Close callbacks can destroy this or a preceding PROCESS. The
             * live cursor is detached and lookup ownership still pins self. */
            process_files_retire(&kproc->files);
            /* A shared root may outlive this record. Root destruction cannot
             * stand in for disposing this PROCESS's construction pin rights. */
            retire_process_borrows(kproc);
            /* Registry cursor is detached; the lookup reference still owns
             * this identity. Child teardown cannot invalidate an outer link. */
            proc_exec_owner_exit(kproc);
#if CONF_WITH_X86_64_MEMTEST
            if (kproc->test_controller_first) clone_drop_controller(kproc);
#endif
            /* Identity-only construction/cancellation consumed no child CPU
             * lifetime. Preserve classic accounting outside user-ASPACE. */
            if (launcher
                && kproc->started
                /* Active clones keep logical parent identity: their usage
                 * is credited by existing Pwait, never also at retirement. */
                && !kproc->child_usage_at_wait
            )
                launcher->child_ticks += (ULONG)hz_200 - kproc->start_tick;
            kproc_load_leave();             /* (a disk error jumped out of a load) */
            kproc_clone_drop_compat(kproc);
#if CONF_WITH_SHARED_VM_PEXEC || CONF_WITH_PRIVATE_CLONE
            kproc_shared_exec_abort(kproc);
#endif
            kaspace_member_release(&kproc->mapping_members);
            kproc->allocation_scope=NULL;
            kproc->scoped_mmap=NULL;
            kaspace_attachment_release_owner(kproc->active_space,kproc->number,kproc);
            kaspace_put(kproc->pending_space);
            /* Unlinked first, so the record is gone before its address
             * space is torn down: a second kproc_destroy() for the same
             * PD finds nothing and cannot free either twice. */
            kaspace_put(kproc->active_space);
            kstack_free(kproc->kstack_phys);
#if CONF_WITH_PRIVATE_CLONE
            if (kproc->private_image) {
                kfree(kproc->private_image);
            }
#endif
#if CONF_WITH_SIGNALS
            kfree(kproc->signals.actions);
            memset(&kproc->signals, 0, sizeof(kproc->signals));
#endif
            /* Only immutable identity and completion survive. In particular,
             * no retained reference may dereference the now-releasable PD. */
            {
                KPROC *next;
                KPROC *parent_identity;
                KOWNER_GUARD guard; kowner_enter(&guard,KOWNER_PROCESS);
                next=kproc->next;
                parent_identity=kproc->parent_identity;
#if CONF_WITH_SIGNALS
                if (kproc->completed && parent_identity && !kproc->suppress_child_exit)
                    kproc->signal_parent = parent_identity->number;
#endif
                /* IRQ readiness can inspect a retained identity during cleanup.
                 * Never zero its identity/completion prefix and restore it later. */
                bzero((UBYTE *)kproc + offsetof(KPROC,pd),
                      sizeof(*kproc) - offsetof(KPROC,pd));
#if CONF_WITH_USER_CALLBACKS
                kproc->callbacks = NULL; kproc->resume_rsp = 0;
#endif
                kproc->next = next;
                kproc->disposal_state = PROCESS_RETIRED;
                __asm__ volatile ("" : : : "memory");
                kproc->retired = TRUE;
                kowner_leave(&guard);
                kproc_release(parent_identity);
            }
            kproc->destroying_pd=NULL; /* No callback/PD access after this point. */
            kproc_release(kproc); /* drop the lookup's ownership */
            return;
        }
}


WORD kproc_pid(PD *pd)
{
    KPROC *kproc = kproc_find(pd);

    return kproc ? kproc->pid : 0;
}

void kproc_set_executable_name(PD *pd, const char *path)
{
    KPROC *k = kproc_find(pd);
    const char *base = path, *p;
    UWORD i;
    if (!k) return;
    for (p = path; *p; p++) if (*p == '\\' || *p == '/' || *p == ':') base = p + 1;
    for (i = 0; i < 32 && base[i]; i++) k->executable_name[i] = base[i];
    k->executable_name[i] = 0;
}
LONG kproc_ref_name(const KPROC *process, char *name, ULONG capacity)
{
    ULONG length;
    if (!process) return EFILNF;
    for (length = 0; process->executable_name[length]; length++) ;
    if (capacity <= length) return ERANGE;
    memcpy(name, process->executable_name, length + 1);
    return (LONG)length;
}

#if CONF_WITH_VOLUMEFS
/* Only published, live processes expose proc metadata. */
static BOOL procfs_visible(const KPROC *process)
{
    return process && process->pid > 0 && process->started && kproc_live_pd(process);
}

static KPROC *procfs_find_process(const PROCFS_ID *id, BOOL next)
{
    KPROC *process, *selected = NULL;

    if (!next && !id->pid) {
        process = kproc_find(run);
        return procfs_visible(process) ? process : NULL;
    }
    for (process = kproc_list; process; process = process->next) {
        if (!procfs_visible(process)) continue;
        if (!next) {
            if ((ULONG)process->pid == id->pid && (!id->process || process->number == id->process))
                return process;
        } else if (process->number > id->process && (!selected || process->number < selected->number))
            selected = process;
    }
    return selected;
}

LONG kproc_procfs_process(PROCFS_ID *id, BOOL next, char name[33])
{
    KOWNER_GUARD guard;
    KPROC *process;

    kowner_enter(&guard,KOWNER_PROCESS);
    process = procfs_find_process(id,next);
    if (process) {
        id->pid = process->pid;
        id->process = process->number;
        if (name) (void)kproc_ref_name(process,name,33);
    }
    kowner_leave(&guard);
    return process ? E_OK : next ? ENMFIL : EFILNF;
}

LONG kproc_procfs_thread(PROCFS_ID *id, BOOL next, const char **state)
{
    KOWNER_GUARD guard;
    KPROC *process;
    KTHREAD *thread, *selected = NULL;

    kowner_enter(&guard,KOWNER_PROCESS);
    process = procfs_find_process(id,FALSE);
    if (process && !next && !id->tid) {
        thread = ksched_exit_thread(run);
        if (thread && kthread_process(thread) == process) selected = thread;
    } else if (process) {
        for (thread = process->threads; thread; thread = *kthread_next_link(thread)) {
            UQUAD number = kthread_procfs_identity(thread);

            if (!kthread_is_executing(thread)) continue;
            if (!next) {
                if (kthread_tid(thread) == id->tid && (!id->thread || number == id->thread)) {
                    selected = thread;
                    break;
                }
            } else if (number > id->thread && (!selected || number < kthread_procfs_identity(selected)))
                selected = thread;
        }
    }
    if (selected) {
        id->tid = kthread_tid(selected);
        id->thread = kthread_procfs_identity(selected);
        if (state) *state = ksched_thread_state(selected);
    }
    kowner_leave(&guard);
    return selected ? E_OK : next && process ? ENMFIL : EFILNF;
}
#endif

WORD kproc_parent_pid(PD *pd)
{
    KPROC *kproc = kproc_find(pd);

    if (kproc && kproc->parent_identity)
        return kproc->parent_identity->pd ? kproc->parent_identity->pid : 0;
    return 0; /* an untracked parent had no PID at association */
}

SBYTE kproc_get_prio(PD *pd)
{
    KPROC *kproc = kproc_find(pd);

    return kproc ? kproc->prio : 0;
}

void kproc_set_prio(PD *pd, SBYTE prio)
{
    KPROC *kproc = kproc_find(pd);

    if (kproc)
        kproc->prio = prio;
}

/*
 * Prusage(), after FreeMiNT's (sys/k_resource.c), times in milliseconds: [0] the
 * system time, [1] the user time, [2] and [3] the same of the processes it
 * launched, [4] the memory used, [5..7] 0.  The system does not tell kernel from
 * program time: a process's time is the time since it was made less what its
 * children used (they run while it waits, one at a time), all of it counted as
 * user time; the system times are 0.  The memory is the private pages it has.
 */
void kproc_usage(PD *pd, ULONG r[8])
{
    KPROC *kproc = kproc_find(pd);
    ULONG elapsed, i;

    for (i = 0; i < 8; i++)
        r[i] = 0;
    if (!kproc)
        return;
    elapsed = (ULONG)hz_200 - kproc->start_tick;
    if (elapsed < kproc->child_ticks)
        elapsed = kproc->child_ticks;
    r[1] = (elapsed - kproc->child_ticks) * (1000UL / CLOCKS_PER_SEC);
    r[3] = kproc->child_ticks * (1000UL / CLOCKS_PER_SEC);
    if (kproc->aspace)
        r[4] = aspace_private_pages(kproc->aspace) * (ULONG)USER_PAGE_SIZE;
}

/* The tables of a process with a record are in it; the few without one (the
 * boot-time basepages, which only ring 0 ever touches) keep them in the PD. */
SBYTE *kproc_uft(PD *pd)
{
    KPROC *kproc = kproc_find(pd);

    return kproc ? kproc->uft : pd->p_uft;
}

/* Diagnostic only: residual file references are owned by the SFT service,
 * never by this retained identity. The first error survives PD retirement. */
static KPROC *file_admission_owner(PD *pd)
{
    KPROC *p=kproc_find(pd);
    if (p || !pd) return p;
    for (p=retired_processes;p;p=p->next)
        if (p->destroying_pd==pd) return p;
    return NULL;
}
BOOL kproc_begin_file_cleanup(PD *pd)
{
    KPROC *p=file_admission_owner(pd);
    if (!p) return TRUE; /* Trusted boot PD has no USER_ASPACE identity. */
    if (p->file_cleanup_started) return FALSE;
    p->file_cleanup_started=TRUE;
    return TRUE;
}
BOOL kproc_file_references_allowed(PD *pd)
{
    KPROC *p=file_admission_owner(pd);
    return !p || !p->file_cleanup_started;
}
PROCESS_FILES *kproc_files(PD *pd)
{
    KPROC *p=file_admission_owner(pd);
    return p ? &p->files : NULL;
}
PROCESS_FILES *kproc_ref_files(KPROC *p) { return p ? &p->files : NULL; }
LONG kproc_files_test_count(UWORD field)
{
    KPROC *p;
    ULONG count=0;
    for (p=kproc_list;p;p=p->next) {
        if (field==3) count+=p->references;
        if (field==4) count++;
        if (field == 0) {
            PROCESS_FD fd = PROCESS_FILES_BEFORE_FIRST;
            const PROCESS_FILE_BINDING *binding;

            while (process_files_next(&p->files, &fd, &binding))
                if (binding->file)
                    count++;
        }
        if (field==1 && p->files.snapshot) count++;
        if (field==2) count+=p->files.operations;
    }
    for (p=retired_processes;p;p=p->next) {
        if (field==3) count+=p->references;
        if (field==4) count++;
        if (field==1 && p->files.snapshot) count++;
        if (field==2) count+=p->files.operations;
    }
    return (LONG)count;
}
void kproc_files_shutdown(void)
{
    KPROC *p;
    /* No backend callback can publish another managed binding after this
     * first pass. Retirement itself uses exact operation-owned references. */
    for (p=kproc_list;p;p=p->next) p->file_cleanup_started=TRUE;
    for (;;) {
        for (p=kproc_list;p && p->files.retiring;p=p->next) { }
        if (!p) break;
        p=kproc_retain_identity(p);
        if (!p) panic("shutdown descriptor identity saturation");
        process_files_retire(&p->files);
        kproc_release(p);
    }
}
void kproc_note_file_cleanup(PD *pd, LONG error, BOOL transferred)
{
    KPROC *p=kproc_find(pd);
    if (!p) return;
    if (!p->cleanup_error && error<0) p->cleanup_error=error;
    if (transferred) {
        if (p->cleanup_transferred==~(ULONG)0) panic("file cleanup count exhausted");
        p->cleanup_transferred++;
    }
}
void kproc_note_file_owner_cleanup(KPROC *p,LONG error,BOOL transferred)
{
    if (!p) return;
    if (!p->cleanup_error && error<0) p->cleanup_error=error;
    if (transferred) {
        if (p->cleanup_transferred==~(ULONG)0) panic("file cleanup count exhausted");
        p->cleanup_transferred++;
    }
}
LONG kproc_ref_file_cleanup(const KPROC *p, ULONG *transferred)
{
    if (!p) return EINVAL;
    if (transferred) *transferred=p->cleanup_transferred;
    return p->cleanup_error;
}
void kproc_file_owner_invalidate(FTAB *owner)
{
    KPROC *p;
    WORD handle = fs_owner_legacy_handle(owner);
    WORD i;

    for (p = kproc_list; p; p = p->next)
        process_files_invalidate(&p->files, owner);
    if (handle >= NUMSTD && run && !kproc_find(run))
        for (i = 0; i < NUMSTD; i++)
            if (run->p_uft[i] == handle)
                run->p_uft[i] = get_default_handle(i);
}
void kproc_standard_file_refs(ULONG *references)
{
    KPROC *kproc;

    bzero(references,OPNFILES*sizeof(*references));
    for (kproc = kproc_list; kproc; kproc = kproc->next)
        {
            PROCESS_FD fd = PROCESS_FILES_BEFORE_FIRST;
            const PROCESS_FILE_BINDING *binding;

            while (process_files_next(&kproc->files, &fd, &binding)) {
                WORD handle = binding->file ? fs_owner_legacy_handle(binding->file) : 0;

                if (handle >= NUMSTD && handle < NUMHANDLES)
                    references[handle - NUMSTD]++;
            }
        }
}

UBYTE *kproc_curdir(PD *pd)
{
    KPROC *kproc = kproc_find(pd);

    return kproc ? kproc->curdir : pd->p_curdir;
}

UBYTE *kproc_curdrive(PD *pd)
{
    KPROC *kproc = kproc_find(pd);

    return kproc ? &kproc->curdrive : &pd->p_curdrv;
}

/* TRUE for a record whose process was never launched: it still holds the
 * references init_pd_files() took, which nothing else will release. */
BOOL kproc_prepare_discard(KPROC *process)
{
    const void *tpa_owner,*env_owner;
    if (!process || !process->pd || process->started || process->completed ||
        process->disposal_state>=PROCESS_DISPOSING) return FALSE;
    tpa_owner=procmem_owner(process->user_start);env_owner=procmem_owner(process->env_start);
    if (!procmem_cleanup_allowed(process->user_start,process->tpa_gen,tpa_owner,process) ||
        !procmem_cleanup_allowed(process->env_start,process->env_gen,env_owner,process)) return FALSE;
    /* Cooperative, no-yield/no-callback pair commit. Future owner locking must
     * cover both checks and both stores, never merely mask local interrupts. */
    if (!procmem_cleanup_transfer(process->user_start,process->tpa_gen,tpa_owner,process) ||
        !procmem_cleanup_transfer(process->env_start,process->env_gen,env_owner,process))
        panic("discard allocation owner changed after preflight");
    return TRUE;
}
static void retire_discard_borrow(void *block)
{
    KPROC *owner;
    ULONG i;
    for (owner=kproc_list;owner;owner=owner->next)
        for (i=0;i<KPROC_BORROWS;i++)
            if (owner->borrowed[i].bytes && owner->borrowed[i].va==(VADDR)(uintptr_t)block) {
                VADDR bytes=owner->borrowed[i].bytes;
                if (owner->borrowed[i].generation!=procmem_gen(block)) panic("discard borrow incarnation changed");
                if (owner->active_space && !kaspace_retire_borrow(owner->active_space,(VADDR)(uintptr_t)block,bytes))
                    panic("discarded allocation borrow has no cleanup owner");
                owner->borrowed[i].bytes=0;
                return;
            }
}
void kproc_finish_discard_allocations(KPROC *process)
{
    /* The caller's retained identity (or earlier THREAD membership) owns this
     * finalizer. No resource keyed by its former PD survives only for cleanup. */
    procmem_free_owned(process,retire_discard_borrow);
}

BOOL kproc_unlaunched(PD *pd)
{
    KPROC *kproc = kproc_find(pd);

    return kproc && !kproc->started;
}

void kproc_set_parent(PD *pd, PD *parent)
{
    KOWNER_GUARD guard; kowner_enter(&guard,KOWNER_PROCESS);
    KPROC *kproc=kproc_find(pd);
    KPROC *old;
    if(!kproc)panic("missing PROCESS parent owner");
    old=kproc->parent_identity;
    {
        KPROC *record=parent && parent!=pd?kproc_find(parent):NULL;
        kproc->parent_identity=record?kproc_reference(record):NULL;
        kproc->parent_untracked=parent && parent!=pd && !record;
        kproc->parent_gen=kproc->parent_untracked?procmem_gen(parent):0;
    }
    kproc->parent=parent;
    kowner_leave(&guard);
    kproc_release(old);
}

PD *kproc_notification_parent(PD *pd)
{
    KPROC *process = kproc_find(pd);
    if (!process)
        return NULL;
    if (process->parent_identity)
        return process->parent_identity->pd;
    if (!process->parent_untracked || kproc_find(process->parent))
        return NULL;
    if (process->parent_gen && procmem_gen(process->parent) != process->parent_gen)
        return NULL;
    return process->parent;
}

PD *kproc_get_parent(PD *pd)
{
    KPROC *kproc = kproc_find(pd);

    /* pd->p_parent lives in the basepage, which the owning process can
     * write: Pterm() must never steer where the kernel writes the exit
     * code (and then continues running) by it.  The launcher recorded here
     * is the only trusted value. */
    if (!kproc || !kproc->parent) {
        KINFO(("Missing parent for process record %p\n", pd));
        halt();
    }
    return kproc->parent;
}

static void kproc_mark_started_owned(PD *pd)
{
    KPROC *kproc = kproc_find(pd);

    if (kproc)
        kproc->started = TRUE;
}
void kproc_mark_started(PD *pd)
{
    KOWNER_GUARD owner_guard; kowner_enter(&owner_guard,KOWNER_PROCESS);
    kproc_mark_started_owned(pd);
    kowner_leave(&owner_guard);
}

static void publish_discarded_identity(void *token)
{
    KPROC *process = token;
    kproc_publish_observers(process);
    kproc_release(process);
}

/* Basepage disposal precedes allocator release. Keep only its canonical
 * metadata until the allocation's final pin and ownership are gone. */
void kproc_discard_after_free(PD *pd)
{
    KPROC *process = kproc_unlaunched(pd) ? kproc_retain(pd) : NULL;
    if (process && !procmem_on_free(pd, publish_discarded_identity, process)) {
        kproc_release(process);
        panic("discarded PROCESS allocation has no completion owner");
    }
    kproc_discard(pd);
}

BOOL kproc_discard(PD *pd)
{
    KPROC *kproc = kproc_find(pd);
    BOOL unstarted = kproc && !kproc->started;

    kproc_destroy(pd);
    return unstarted;
}

/*
 * The ancestors page (include/procmem.h): `parent`'s basepage, then the copies
 * its own page holds, each scrubbed of what must not leak or be believed --
 * the file and directory tables, the parent's DTA pointer and the saved
 * registers -- with p_env redirected to the process's own environment and
 * p_parent chained to the next copy.  FALSE only if memory ran out.
 */
static BOOL build_ancestors(KPROC *kproc, ASPACE *as, PD *parent)
{
    static UBYTE page[USER_ANCESTORS * sizeof(PD)];
    PD *copy = (PD *)page;
    KPROC *pk = kproc_find(parent);
    ULONG n = 1, i;

    memcpy(&copy[0], parent, sizeof(PD));
    if (pk && pk->aspace && pk->ancestors) {
        ULONG take = pk->ancestors;

        if (take > USER_ANCESTORS - 1)
            take = USER_ANCESTORS - 1;
        if (!aspace_copy_from_user(pk->aspace, &copy[1],
                                          USER_ANCESTORS_VA,
                                          take * sizeof(PD)))
            return FALSE;
        n += take;
    }
    for (i = 0; i < n; i++) {
        bzero(copy[i].p_uft, sizeof copy[i].p_uft);
        bzero(copy[i].p_curdir, sizeof copy[i].p_curdir);
        copy[i].p_xdta = 0;
        bzero(copy[i].p_1fill, sizeof copy[i].p_1fill);
        bzero(copy[i].p_2fill, sizeof copy[i].p_2fill);
        bzero(copy[i].p_3fill, sizeof copy[i].p_3fill);
        bzero(copy[i].p_dreg, sizeof copy[i].p_dreg);
        bzero(copy[i].p_areg, sizeof copy[i].p_areg);
        copy[i].p_env = PTR_TO_USERPTR((char *)kproc->env_start);
        copy[i].p_parent = (i + 1 < n) ?
            PTR_TO_USERPTR_UNCHECKED((PD *)(uintptr_t)(USER_ANCESTORS_VA + (i + 1) * sizeof(PD))) :
            PTR_TO_USERPTR_UNCHECKED((PD *)NULL);
    }
    if (!aspace_load_private(as, USER_ANCESTORS_VA,
                                    4096, ASPACE_PROT_USER,
                                    page, n * sizeof(PD)))
        return FALSE;
    kproc->ancestors = n;
    return TRUE;
}

static VADDR stack_bytes(const KPROC *kproc);

/* A launch that cannot be completed: the address space is gone.  One that was
 * made at load time holds the program's only copy, so there is nothing left
 * to launch (`lost`): the basepage can only be freed. */
static BOOL prepare_failed(KPROC *kproc, KASPACE *owner)
{
    if (owner == kproc->pending_space) {
        kproc->pending_as = NULL;
        kproc->pending_space = NULL;
        kproc->has_image = FALSE;
        kproc->lost = TRUE;
    }
    kaspace_member_release(&kproc->mapping_members);
    kproc->allocation_scope=NULL;
    kproc->scoped_mmap=NULL;
    kaspace_put(owner);
    if (kproc->kstack_phys)
        kstack_free(kproc->kstack_phys);
    kproc->kstack_phys = 0;
    kproc->entry = 0;
    return FALSE;
}

void kproc_add_child_usage(PD *pd, ULONG milliseconds)
{
    KPROC *kproc = kproc_find(pd);
    if (kproc) kproc->child_ticks += milliseconds / (1000UL / CLOCKS_PER_SEC);
}

void kproc_suppress_child_exit(KPROC *process)
{
    process->suppress_child_exit = TRUE;
}

void kproc_commit_async(PD *pd)
{
    KPROC *kproc = kproc_find(pd);
    /* Preparation has validated these allocation identities. Revoke the
     * loader's mappings before it can run alongside the child or rewrite
     * the child's basepage/environment after ownership is transferred. */
    kproc->creator = NULL;
    if (!procmem_set_owner(kproc->env_start, pd) || !procmem_set_owner(kproc->user_start, pd))
        panic("preflighted async allocation ownership changed");
    kproc_unborrow(kproc->env_start);
    kproc_unborrow(kproc->user_start);
}

BOOL kproc_prepare_async_thread(PD *pd, PD *parent, PD *controller, KTHREAD **thread)
{
    KPROC *kproc = kproc_find(pd);
    if (thread) *thread = NULL;
    if (!kproc || kproc->started || kproc->aspace) return FALSE;
    {
        KPROC *identity=kproc_find(parent), *retained=NULL;
        PD *old=kproc->async_parent;
        /* A detached kernel launch may have no logical parent. A non-NULL
         * parent must be tracked: the controller is never a substitute PPID. */
        if (!controller || (parent && !identity) ||
            (identity && !(retained=kproc_retain_live(identity)))) return FALSE;
        kproc->async_parent=controller;
        if (!kproc_prepare_user_thread(pd,parent,thread)) {
            kproc->async_parent=old; kproc_release(retained); return FALSE;
        }
        /* Logical parent identity and execution controller have separate lives.
         * All fallible reference acquisition preceded the image transfer. */
        kproc_release(kproc->parent_identity);
        kproc->parent_identity=retained;
        kproc->parent_untracked=FALSE;
        kproc->parent_gen=0;
        kproc->parent=controller;
        return TRUE;
    }
}

BOOL kproc_prepare_async(PD *pd, PD *parent, PD *controller)
{
    return kproc_prepare_async_thread(pd, parent, controller, NULL);
}

#if CONF_WITH_SIGNALS
static void inherit_launch_signals(KPROC *child, PD *parent, KTHREAD *thread)
{
    KPROC *source = parent ? kproc_find(parent) : NULL;
    KTHREAD *caller = parent ? ksched_exit_thread(parent) : NULL;

    if (!source || source == child)
        return;
    /* A new image inherits ignored dispositions without allocating a table. */
    child->signals.ignored = source->signals.ignored;
    if (thread && caller)
        kthread_signals(thread)->mask = kthread_signals(caller)->mask;
}
#endif

BOOL kproc_prepare_user_thread(PD *pd, PD *parent, KTHREAD **thread_result)
{
    KPROC *kproc = kproc_find(pd);
    KTHREAD *thread = NULL;
    ASPACE *as;
    KASPACE *owner;
    VADDR env, tpa, hitpa;
    ULONG envbytes;
    UWORD tpa_prot = ASPACE_PROT_USER | ASPACE_PROT_WRITE;

    if (thread_result) *thread_result = NULL;
    if (!kproc || kproc->lost || kproc->mapping_preparation)
        return FALSE;
    if (kproc->aspace) {
        /* Already prepared -- but a process that has been launched has handed
         * its kernel stack to gouser(), and cannot be launched a second time
         * (Pexec(PE_GO) of its own basepage, from ring 3): refuse, where the
         * launch can still fail cleanly. */
        if (!kproc->kstack_phys) return FALSE;
        if (thread_result) {
            *thread_result = proc_clone_prepare_loaded_thread(pd, kproc->active_space);
            if (!*thread_result)
                return FALSE;
#if CONF_WITH_SIGNALS
            inherit_launch_signals(kproc, parent, *thread_result);
#endif
        }
        inherit_launch_credentials(kproc, parent);
        return TRUE;
    }
    /* Isolated launch may transfer/revoke both compatibility allocations.
     * Reject the whole set before adopting a root or moving any image. */
    if (!procmem_mutation_allowed(kproc->env_start,kproc->env_gen,0,procmem_size(kproc->env_start)) ||
        !procmem_mutation_allowed(kproc->user_start,kproc->tpa_gen,0,procmem_size(kproc->user_start)))
        return FALSE;
    if (!kproc_allocation_disposal_allowed(pd) || !kproc_allocation_disposal_allowed(kproc->env_start)) return FALSE;
    env = (VADDR)(uintptr_t)kproc->env_start;
    tpa = (VADDR)(uintptr_t)kproc->user_start;
    hitpa = (VADDR)(uintptr_t)kproc->user_end;
    envbytes = (ULONG)(kproc->env_end - kproc->env_start);
    /* Map only what was recorded when the basepage was made.  The public
     * fields may have been rewritten since (PE_BASEPAGE/PE_LOAD hand the
     * caller a writable basepage), so they must still agree with it:
     * otherwise a launch could map a neighbouring allocation. */
    if (!envbytes || hitpa <= tpa ||
        !kproc->env_gen || !kproc->tpa_gen ||
        procmem_gen(kproc->env_start) != kproc->env_gen ||
        procmem_gen(kproc->user_start) != kproc->tpa_gen ||
        (VADDR)pd->p_env != env || (VADDR)pd->p_hitpa > hitpa ||
        (VADDR)pd->p_hitpa <= tpa)
        return FALSE;

    /* a program loaded from a file already has its address space, with its
     * image in it (kproc_load_begin()) */
    owner = kproc->pending_space;
    if (owner) {
        as = kaspace_backend(owner);
    } else {
        as = aspace_create();
        if (!as) return FALSE;
        owner = kaspace_adopt(as);
        if (!owner) { aspace_destroy(as); return FALSE; }
    }
    if (kaspace_member_new(owner,kproc->number,kproc,&kproc->mapping_members)) {
        if (owner!=kproc->pending_space) kaspace_put(owner);
        return FALSE;
    }
    kproc->allocation_scope=kaspace_member_scope(kproc->mapping_members);
#if CONF_WITH_X86_64_MEMTEST || CONF_WITH_EXIT_HANDOFF_TEST || CONF_WITH_PRIVATE_CLONE_TEST
    if (fail_kernel_stack) { fail_kernel_stack = FALSE; kproc->kstack_phys = 0; } else
#endif
    kproc->kstack_phys = kstack_alloc(&kproc->kstack_top);
    if (!kproc->kstack_phys) {
        kaspace_member_release(&kproc->mapping_members);
        kproc->allocation_scope=NULL;
        if (owner != kproc->pending_space)
            kaspace_put(owner);
        return FALSE;
    }

    if (!kproc->has_image
#if KPROC_LEGACY_PRG
        && !kproc->legacy_text_recorded
#endif
    ) tpa_prot |= ASPACE_PROT_EXEC;
    /*
     * The process's own environment block and its basepage + TPA + stack
     * (the PD is the first thing in the TPA allocation, p_hitpa its end):
     * two separate allocations, wherever the window put them.  The environment
     * is user read/write.  The TPA is user read/write too, and also execute
     * only for a process without an image of its own, whose code (put there
     * by the caller of Pexec(PE_BASEPAGE)) is in it; a process with an image
     * runs that, from private pages mapped further down, and its TPA is data.
     * Then its parent's basepage, kernel-only: xterm() writes
     * the exit code through it from ring 0 while this address space is
     * still loaded.  Any failure unwinds the whole address space.
     */
    if (!aspace_map_procmem(as, env, envbytes,
                                   ASPACE_PROT_WRITE | ASPACE_PROT_USER) ||
        !aspace_map_procmem(as, tpa, hitpa - tpa,
                                   tpa_prot) ||
        !aspace_map_procmem(as, (VADDR)(uintptr_t)
                                   (kproc->async_parent ? kproc->async_parent : parent),
                                   sizeof(PD),
                                   ASPACE_PROT_WRITE)) {
        return prepare_failed(kproc, owner);
    }
#if KPROC_LEGACY_PRG
    /* A file-loaded PRG has a trusted text extent even though its TPA remains
     * physically writable and the m68k CPU has no NX. Publish only those
     * pages as logically executable. No extra pin or PROCESS lookup survives. */
    if (kproc->legacy_text_recorded && kproc->legacy_text_bytes &&
        !aspace_mark_procmem_text(as, tpa + sizeof(PD), kproc->legacy_text_bytes))
        return prepare_failed(kproc, owner);
#endif
    /* The kernel controller mapping belongs to the ASPACE, not whichever
     * PROCESS first launches through it. It survives all shared-VM peers. */
    if (!kproc->async_parent && parent!=ksched_controller_pd() &&
        !aspace_map_procmem(as,(VADDR)(uintptr_t)ksched_controller_pd(),sizeof(PD),ASPACE_PROT_WRITE))
        return prepare_failed(kproc,owner);
    if (!build_ancestors(kproc, as, parent)) {
        return prepare_failed(kproc, owner);
    }
#if CONF_WITH_USER_CALLBACKS
    if (!user_callback_image_load(as))
        return prepare_failed(kproc, owner);
#endif
    /* the limits of Psetlimit() are the launcher's at this moment (a stack
     * that would run into the image the loader put in the heap stays the
     * default).  Decided before the image is moved below, so that the stack
     * can be mapped first where it is not lazy; the moved image is the only
     * heap block the process will have, at the place it has in the loader's
     * heap. */
    {
        KPROC *pk = kproc_find(parent);

        if (pk && pk != kproc) {
            kproc->lim_core = pk->lim_core;
            kproc->lim_data = pk->lim_data;
            kproc->stack_size = 0;
            if (pk->stack_size && pk->aspace) {
                VADDR highest = USER_HEAP_BASE;

                if (kproc->has_image) {
                    VADDR end = ((kproc->layout.end + USER_PAGE_SIZE - 1) &
                                 ~(USER_PAGE_SIZE - 1)) + USER_IMAGE_SLACK;
                    if (end > highest) highest = end;
                }
                if (USER_STACK_TOP - pk->stack_size - USER_PAGE_SIZE >= highest)
                    kproc->stack_size = pk->stack_size;
            }
        }
    }
    if (kproc->standard_entry) {
        if (!elf_stack_limit(as, &kproc->stack_low, stack_bytes(kproc)))
            return prepare_failed(kproc, owner);
    } else
    {
#if !CONF_WITH_DEMAND_PAGING
    /* Without demand paging the stack is mapped now, all of it, and before the
     * move below.  (A classic PRG has its stack in its TPA.) */
    if (!kproc->legacy &&
        !aspace_map_private(as, USER_STACK_TOP - stack_bytes(kproc), stack_bytes(kproc),
                            ASPACE_PROT_WRITE | ASPACE_PROT_USER)) {
        return prepare_failed(kproc, owner);
    }
    if (!kproc->legacy)
        kproc->stack_low = USER_STACK_TOP - stack_bytes(kproc);
#endif
    }
    /* The constructor retains this explicit construction space. Keep the
     * PROCESS's active-space view unpublished until preparation commits. */
    if (thread_result) {
        thread = proc_clone_prepare_loaded_thread(pd, owner);
        if (!thread)
            return prepare_failed(kproc, owner);
    }
    /*
     * A built-in image gets its segments as private pages at the fixed
     * addresses of include/procmem.h's layout (one loaded from a file has them
     * already).  The private stack (a TPA is no stack: the image of a program
     * loaded into it, or the code a caller put there, is not something to push
     * onto) is lazy with CONF_WITH_DEMAND_PAGING: nothing is mapped for it, its
     * pages come with the first touch; without it, it was mapped above.
     */
    if (kproc->has_image && !kproc->pending_as && !layout_load(as, &kproc->layout)) {
        kthread_destroy(thread);
        return prepare_failed(kproc, owner);
    }
    if (kproc->legacy)
        /* In the TPA, the program sets its own stack. As FreeMiNT's
         * exec_region() does, the initial sp (stack_top - 8) is
         * p_hitpa - 0x28, the basepage at 4(sp). */
        kproc->stack_top = (hitpa - 0x20) & ~3UL;
    else
        kproc->stack_top = USER_STACK_TOP - 8;   /* RSP + 8 divisible by 16 */
    if (kproc->has_image)
        kproc->entry = kproc->layout.entry;
    if (kproc->standard_entry) {
        kproc->entry = elf_user_entry(kproc);
        kproc->stack_top = kproc->initial_rsp;
    }
    kproc->active_space = owner;
    kproc->aspace = as;
    kproc->pending_as = NULL;               /* (the address space is the process's now) */
    kproc->pending_space = NULL;            /* transfer, not an additional reference */
    inherit_launch_credentials(kproc, parent);
#if CONF_WITH_SIGNALS
    inherit_launch_signals(kproc, parent, thread);
#endif
    if (thread_result) *thread_result = thread;
    return TRUE;
}

BOOL kproc_prepare_user(PD *pd, PD *parent)
{
    return kproc_prepare_user_thread(pd, parent, NULL);
}

void kproc_invalidate_file_snapshots(void)
{
    KPROC *process;
    for(process=kproc_list;process;process=process->next) {
        process_files_invalidate_epoch(&process->files);
    }
    for(process=retired_processes;process;process=process->next)
        process_files_invalidate_epoch(&process->files);
}

VADDR kproc_ancestors_va(PD *pd)
{
    KPROC *kproc = kproc_find(pd);

    return kproc && kproc->aspace && kproc->ancestors ? USER_ANCESTORS_VA : 0;
}

BOOL kproc_set_image(PD *pd, const PROG_IMAGE *image)
{
    KPROC *kproc = kproc_find(pd);

    if (!kproc || kproc->aspace || kproc->has_image ||
        !image_layout(image, &kproc->layout))
        return FALSE;
    kproc->has_image = TRUE;
    return TRUE;
}

/*
 * A program Pexec() loads from a file (mode 0, and PE_LOAD by a caller with no
 * address space of its own) is read straight into pages of the address space
 * that will be the new process's.  kproc_load_begin() makes that address space
 * and maps [va, va + bytes) in it, the image and the startup area after it
 * (USER_IMAGE_SLACK: zeroed read/write memory for the startup code to
 * build argv and environ in); kproc_load_enter() makes it the one in use, so
 * the loader can address the pages by their user addresses, and
 * kproc_load_leave() puts the previous one back.  The record owns the address
 * space until the launch adopts it (kproc_prepare_user()), or it is destroyed.
 * Leaving is also done by destroying the record, which is what a disk error
 * that jumps past the loader gets.
 */
static ASPACE_ROOT load_prev_root;
static KPROC *load_active;

static BOOL kproc_load_begin_map(PD *pd, VADDR va, VADDR bytes, BOOL eager)
{
    KPROC *kproc = kproc_find(pd);
    ASPACE *as;
    KASPACE *owner;

    if (!kproc || kproc->aspace || kproc->pending_as || kproc->has_image || kproc->lost ||
        !user_layout_range(va, bytes, USER_ALLOC_LIMIT))
        return FALSE;
#if CONF_WITH_EXEC_REPLACE
    if (kproc->exec_image_staging) {
        owner=kproc->pending_space;
        if (!owner) return FALSE;
        as=kaspace_backend(owner);
    } else
#endif
    {
        as = aspace_create();
        if (!as) return FALSE;
        owner = kaspace_adopt(as);
        if (!owner) { aspace_destroy(as); return FALSE; }
    }
    if (eager && !aspace_map_private(as, va, bytes, ASPACE_PROT_WRITE | ASPACE_PROT_USER)) {
#if CONF_WITH_EXEC_REPLACE
        if (!kproc->exec_image_staging)
#endif
        kaspace_put(owner);
        return FALSE;
    }
    kproc->pending_as = as;
    kproc->pending_space = owner;
    return TRUE;
}

BOOL kproc_load_begin(PD *pd, VADDR va, VADDR bytes)
{
    return kproc_load_begin_map(pd, va, bytes, TRUE);
}

#if CONF_WITH_ELF_SHARED
BOOL kproc_load_begin_backed(PD *pd, VADDR va, VADDR bytes)
{
    return kproc_load_begin_map(pd, va, bytes, FALSE);
}
#endif

void kproc_load_enter(PD *pd)
{
    KPROC *kproc = kproc_find(pd);

    if (kproc && kproc->pending_as && !load_active) {
        load_prev_root = aspace_enter(kproc->pending_as);
        load_active = kproc;
    }
}

void kproc_load_leave(void)
{
    if (load_active) {
        load_active = NULL;
        aspace_leave(load_prev_root);
    }
}

/*
 * The file is in the pages kproc_load_begin() mapped, relocated if it had to
 * be, and laid out as `layout`: each segment gets its own permissions now.
 * FALSE if the layout does not satisfy layout_valid(), leaves no
 * mapped room for the whole startup area, or the process has
 * no pending address space; the record's destruction frees the pages.
 */
static BOOL protect_layout(ASPACE *as, const PROG_LAYOUT *layout)
{
    ULONG i;

    for (i = 0; i < layout->nseg; i++) {
        const PROG_SEGMENT *s = &layout->seg[i];
        VADDR first = s->vaddr & ~(USER_PAGE_SIZE - 1);
        VADDR end = (s->vaddr + s->memsz + USER_PAGE_SIZE - 1) & ~(USER_PAGE_SIZE - 1);
        UWORD prot = ASPACE_PROT_USER;

        if (s->flags & 2)                   /* PF_W */
            prot |= ASPACE_PROT_WRITE;
        if (s->flags & 1)                   /* PF_X */
            prot |= ASPACE_PROT_EXEC;
        if (!aspace_protect_private(as, first, end - first, prot))
            return FALSE;
    }
    return TRUE;
}

BOOL kproc_set_loaded_image(PD *pd, const PROG_LAYOUT *layout)
{
    KPROC *kproc = kproc_find(pd);

    if (!kproc || kproc->aspace || !kproc->pending_as || kproc->has_image ||
        !layout_valid(layout, FALSE) ||
        !aspace_user_range_ok(kproc->pending_as,
            (layout->end + USER_PAGE_SIZE - 1) & ~(USER_PAGE_SIZE - 1),
            USER_IMAGE_SLACK, TRUE) ||
        !protect_layout(kproc->pending_as, layout))
        return FALSE;
    kproc->layout = *layout;
    kproc->has_image = TRUE;
    return TRUE;
}

BOOL kproc_standard_entry(PD *pd)
{
    KPROC *kproc = kproc_find(pd);
    return kproc && kproc->standard_entry;
}

#if CONF_WITH_LIBAES
/* Provide a classic shell view when the vector arguments fit exactly. */
static void shell_tail(UBYTE tail[128], const DL_START_VECTORS *vectors)
{
    ULONG i, at = 1;

    for (i = 1; i < vectors->argc; i++) {
        const char *arg = vectors->argv[i], *p;
        BOOL quote = !*arg;
        for (p = arg; *p; p++) {
            if (*p == '\r' || *p == '\n') goto unavailable;
            if (*p == ' ' || *p == '\t' || *p == '\'' || *p == '"') quote = TRUE;
        }
        if (i > 1) {
            if (at == 127) goto unavailable;
            tail[at++] = ' ';
        }
        if (quote) {
            if (at == 127) goto unavailable;
            tail[at++] = '\'';
        }
        for (; *arg; arg++) {
            if (at == 127) goto unavailable;
            tail[at++] = *arg;
            if (quote && *arg == '\'') {
                if (at == 127) goto unavailable;
                tail[at++] = '\'';
            }
        }
        if (quote) {
            if (at == 127) goto unavailable;
            tail[at++] = '\'';
        }
    }
    tail[0] = at-1;
    return;
unavailable:
    tail[0] = 128; /* internal sentinel, not a GEMDOS tail */
}
#endif

/* Both ELF entry paths publish only the copied stack in the pending root. */
static LONG set_elf_stack(KPROC *process, const char *filename,
                          const DL_START_VECTORS *vectors, DL_START_INFO info)
{
    ULONG fnsize = 0;
    BOOL capture_path = CONF_WITH_LIBAES || (vectors && vectors->original);
    const ULONG capacity = capture_path ? DL_START_CAPACITY : 131072UL;
    ULONG bytes = capacity;
    uint32_t rsp, used;
    VADDR first;
    UBYTE *stack;
    const DL_LAUNCH *launch = NULL;
#if CONF_WITH_LEGACY_ELF_ARGS
    ULONG envsize = 0, slots = 0;
    LEGACY_START_ARGS arguments;
#endif
#if CONF_WITH_LIBAES
    DL_LAUNCH compat = {0};
#endif
    LONG rc;
    int status;

    while (fnsize < 1024 && filename[fnsize]) fnsize++;
    if (fnsize == 1024)
        return ERANGE;
#if CONF_WITH_LEGACY_ELF_ARGS
    if (!vectors) {
        envsize = process->env_end - process->env_start;
        if (envsize < 2 || envsize > LEGACY_START_ENV_MAX)
            return EPLFMT;
        slots = LEGACY_START_SLOTS(envsize);
        bytes += slots * sizeof(char *);
    }
#endif
#if CONF_WITH_BINFMT || CONF_WITH_LIBAES
    if (capture_path)
        bytes += PEXECVE_PATH_MAX;
#endif
    stack = kalloc(bytes);
    if (!stack)
        return ENSMEM;
#if CONF_WITH_BINFMT || CONF_WITH_LIBAES
    if (capture_path) {
        char *qualified = (char *)(stack + bytes - PEXECVE_PATH_MAX);

        /* run is still the launcher. The child's optional directory
         * override happens after the image and its stack are prepared. */
        rc = exec_qualify_path(filename, qualified, PEXECVE_PATH_MAX, NULL);
        if (rc < 0)
            goto done;
        info.launch_path = qualified;
    }
#endif
#if CONF_WITH_LEGACY_ELF_ARGS
    if (!vectors) {
        status = legacy_start_vectors(&arguments, filename,
                           (const UBYTE *)process->pd->p_cmdlin, sizeof(process->pd->p_cmdlin),
                           process->env_start, envsize,
                           (const char **)(stack + capacity), slots);
        if (status != DL_OK) {
            rc = status == DL_NO_SPACE ? ENSMEM : EPLFMT;
            goto done;
        }
        vectors = &arguments.vectors;
#if CONF_WITH_LIBAES
        compat.environment = (ULONG)(uintptr_t)process->env_start;
        compat.environment_size = envsize;
        memcpy(compat.tail, process->pd->p_cmdlin, sizeof(compat.tail));
#endif
    }
#endif
#if CONF_WITH_LIBAES
    if (!compat.environment) {
        if (vectors->classic_tail)
            memcpy(compat.tail, vectors->classic_tail, sizeof(compat.tail));
        else
            shell_tail(compat.tail, vectors->original ? vectors->original : vectors);
    }
    launch = &compat;
#endif
    info.pagesz = USER_PAGE_SIZE;
    info.basepage = (ULONG)(uintptr_t)process->pd;
    info.bootdrive = bootdev;
    status = dl_start_stack(stack, capacity, USER_STACK_TOP, filename, fnsize + 1,
                            vectors, &info, launch, &rsp, &used);
    if (status != DL_OK) {
        rc = status == DL_NO_SPACE ? ENSMEM : EPLFMT;
        goto done;
    }
    first = rsp & ~(VADDR)(USER_PAGE_SIZE - 1);
    if (!aspace_load_private(process->pending_as, first, USER_STACK_TOP - first,
                             ASPACE_PROT_USER | ASPACE_PROT_WRITE,
                             stack + capacity - (USER_STACK_TOP - first),
                             (ULONG)(USER_STACK_TOP - first))) {
        rc = ENSMEM;
        goto done;
    }
    process->initial_rsp = rsp;
    process->stack_low = first;
    process->standard_entry = TRUE;
    rc = E_OK;
done:
    kfree(stack);
    return rc;
}

LONG kproc_set_static_elf_entry(PD *pd, const char *filename,
                               const DL_START_VECTORS *vectors, const DL_START_INFO *info)
{
    KPROC *process = kproc_find(pd);

    if (!process || !process->pending_as || process->aspace || process->started ||
        !process->has_image || process->legacy || process->standard_entry ||
        !filename || (!vectors && !CONF_WITH_LEGACY_ELF_ARGS) ||
        !info || info->base || info->entry != process->layout.entry)
        return EPLFMT;
    return set_elf_stack(process, filename, vectors, *info);
}

#if CONF_WITH_ELF_SHARED
#define INTERPRETER_BASE  0x0f000000UL
#define INTERPRETER_LIMIT 0x0ffc0000UL

/*
 * File-backed private image mappings (#1102). Each validated PT_LOAD becomes
 * one or more canonical mappings of the pending address space: the segment's
 * whole file pages map the retained backing at its aligned offset, the page
 * holding a partial final file page is a private page filled with those
 * bytes and zeroed past them, and whole BSS pages stay anonymous and
 * zero-filled on demand. Unmapped gaps fault. Clean file pages are shared
 * with every other user of the same backing and offset; the first write
 * takes a private copy.
 */
static UWORD image_protection(uint32_t flags)
{
    UWORD prot = ASPACE_PROT_USER;

    if (flags & DL_PF_W) prot |= ASPACE_PROT_WRITE;
    if (flags & DL_PF_X) prot |= ASPACE_PROT_EXEC;
    return prot;
}

static ULONG image_file_pages(const DL_LOAD *s)
{
    const ULONG page = USER_PAGE_SIZE;
    const ULONG delta = s->address & (page - 1);

    return s->filesz ? (ULONG)(((UQUAD)s->filesz + delta + page - 1) / page) : 0;
}

static ULONG image_total_pages(const DL_LOAD *s)
{
    const ULONG page = USER_PAGE_SIZE;
    const ULONG delta = s->address & (page - 1);

    return (ULONG)(((UQUAD)s->memsz + delta + page - 1) / page);
}

/* The page holding a segment's partial final file bytes, if any. Such a
 * page is a private page, and admitted segments may share it, so every
 * contribution to it is composed before it is installed once. */
static BOOL image_tail_page(const DL_LOAD *s, ULONG bias, VADDR *tail)
{
    const ULONG page = USER_PAGE_SIZE;
    const ULONG delta = s->address & (page - 1);

    if (!s->filesz || !((delta + s->filesz) & (page - 1)))
        return FALSE;
    *tail = (VADDR)((s->address + s->filesz - 1) & ~(page - 1)) + bias;
    return TRUE;
}

/* Pages composed from several segments' contributions: partial tail pages,
 * and full file pages sharing a page with another segment's zero-fill. */
static BOOL image_shared_page(const DL_IMAGE *plan, ULONG bias, VADDR va)
{
    const ULONG page = USER_PAGE_SIZE;
    const VADDR un = va - bias;
    ULONG i, j;

    for (i = 0; i < plan->nload; i++) {
        VADDR tail;

        if (image_tail_page(&plan->loads[i], bias, &tail) && tail == va)
            return TRUE;
    }
    for (i = 0; i < plan->nload; i++) {
        const DL_LOAD *s = &plan->loads[i];

        if (!s->filesz || un < (VADDR)(s->address & ~(page - 1)) ||
            un + page > (VADDR)(s->address + s->filesz))
            continue;
        for (j = 0; j < plan->nload; j++) {
            const DL_LOAD *t = &plan->loads[j];
            const VADDR tfirst = (VADDR)(t->address & ~(page - 1));

            if (j != i && t->memsz > t->filesz &&
                un >= tfirst + image_file_pages(t) * page &&
                un < tfirst + image_total_pages(t) * page)
                return TRUE;
        }
    }
    return FALSE;
}

/* Insert one run of whole pages, excepting shared pages; those are installed
 * by the composition pass instead. */
static LONG image_insert_run(KPROC *kproc, const DL_IMAGE *plan, ULONG bias,
                             VADDR start, ULONG pages, UWORD prot,
                             FILE_BACKING *backing, ULONG offset)
{
    const ULONG page = USER_PAGE_SIZE;
    ULONG begin = 0, j;
    LONG rc = E_OK;

    for (j = 0; j <= pages && !rc; j++) {
        BOOL boundary = j < pages &&
                        image_shared_page(plan, bias, start + j * page);

        if (j == pages || boundary) {
            if (j > begin)
                rc = kaspace_mmap_insert_image(kproc->pending_space,
                                               start + begin * page,
                                               (j - begin) * page, prot, backing,
                                               backing ? offset + begin * page : 0);
            begin = j + 1;
        }
    }
    return rc;
}

static BOOL image_page_composed(KPROC *kproc, VADDR va)
{
    KASPACE_MMAP *mmap = kaspace_mmap(kproc->pending_space);
    MMAP_REGION *region;

    if (!aspace_translate(kproc->pending_as, va, NULL, NULL))
        return FALSE;
    for (region = mmap->regions; region; region = region->next)
        if (region->address == (ULONG)va && region->length == USER_PAGE_SIZE &&
            !region->backing)
            return TRUE;
    return FALSE;
}

static LONG image_compose_page(KPROC *kproc, FILE_BACKING *backing,
                               const DL_IMAGE *plan, ULONG bias, VADDR tail)
{
    const ULONG page = USER_PAGE_SIZE;
    const VADDR un = tail - bias;
    UBYTE *buf;
    UWORD prot = 0;
    ULONG i;
    LONG rc = E_OK;

    buf = kalloc(page);
    if (!buf)
        return ENSMEM;
    memset(buf, 0, page);
    for (i = 0; i < plan->nload && !rc; i++) {
        const DL_LOAD *s = &plan->loads[i];
        const VADDR unfirst = (VADDR)(s->address & ~(page - 1));
        VADDR lo, hi;

        if (un < unfirst || un >= unfirst + image_total_pages(s) * page)
            continue;
        prot |= image_protection(s->flags);
        if (!s->filesz)
            continue;
        /* Only this segment's own file bytes, so disjoint segments sharing
         * the page keep each contribution and the zero padding. */
        lo = un >= (VADDR)s->address ? un : (VADDR)s->address;
        hi = un + page <= (VADDR)(s->address + s->filesz) ?
             un + page : (VADDR)(s->address + s->filesz);
        if (lo < hi)
            rc = fileback_read_image(backing, s->offset + (ULONG)(lo - s->address),
                                    buf + (ULONG)(lo - un), (ULONG)(hi - lo));
    }
    if (!rc) {
        rc = kaspace_mmap_insert_image(kproc->pending_space, tail, page, prot, NULL, 0);
        if (!rc && !aspace_load_private(kproc->pending_as, tail, page, prot, buf, page))
            rc = ENSMEM;
    }
    kfree(buf);
    return rc;
}

static LONG image_map_backed(KPROC *kproc, FILE_BACKING *backing, const DL_IMAGE *plan,
                             ULONG bias, BOOL record_filesz, PROG_LAYOUT *layout)
{
    ULONG i, j;
    LONG rc = E_OK;

    layout->nseg = plan->nload;
    for (i = 0; i < plan->nload; i++) {
        PROG_SEGMENT *s = &layout->seg[i];

        s->vaddr = plan->loads[i].address + bias;
        s->filesz = record_filesz ? plan->loads[i].filesz : 0;
        s->memsz = plan->loads[i].memsz;
        s->flags = plan->loads[i].flags;
        s->src = NULL;                 /* the mappings carry the image */
    }
    for (i = 0; i < plan->nload && !rc; i++) {
        const DL_LOAD *s = &plan->loads[i];
        const VADDR first = (VADDR)(s->address & ~(USER_PAGE_SIZE - 1)) + bias;
        const ULONG file_pages = image_file_pages(s);
        const ULONG total = image_total_pages(s);
        UWORD prot = image_protection(s->flags);
        ULONG full = file_pages;
        VADDR tail;

        if (image_tail_page(s, bias, &tail))
            full = file_pages - 1;
        if (full)
            rc = image_insert_run(kproc, plan, bias, first, full, prot, backing,
                                  s->offset & ~(USER_PAGE_SIZE - 1));
        if (!rc && total > file_pages)
            rc = image_insert_run(kproc, plan, bias,
                                  first + file_pages * USER_PAGE_SIZE,
                                  total - file_pages, prot, NULL, 0);
    }
    for (i = 0; i < plan->nload && !rc; i++) {
        const DL_LOAD *s = &plan->loads[i];
        VADDR tail;

        if (image_tail_page(s, bias, &tail) && !image_page_composed(kproc, tail))
            rc = image_compose_page(kproc, backing, plan, bias, tail);
        if (rc || !s->filesz)
            continue;
        for (j = 0; j < plan->nload && !rc; j++) {
            const DL_LOAD *t = &plan->loads[j];
            const VADDR tfirst = (VADDR)(t->address & ~(USER_PAGE_SIZE - 1));
            const VADDR first = (VADDR)(s->address & ~(USER_PAGE_SIZE - 1));
            VADDR lo, hi, va;

            if (j == i || t->filesz == t->memsz)
                continue;
            lo = tfirst + image_file_pages(t) * USER_PAGE_SIZE;
            hi = tfirst + image_total_pages(t) * USER_PAGE_SIZE;
            if (lo < first)
                lo = first;
            hi = hi < first + image_file_pages(s) * USER_PAGE_SIZE ?
                 hi : first + image_file_pages(s) * USER_PAGE_SIZE;
            for (va = lo & ~(VADDR)(USER_PAGE_SIZE - 1); va < hi && !rc;
                 va += USER_PAGE_SIZE) {
                if (va >= lo && !image_page_composed(kproc, va + bias))
                    rc = image_compose_page(kproc, backing, plan, bias,
                                            va + bias);
            }
        }
    }
    return rc;
}

LONG kproc_set_interpreter(PD *pd, const DL_IMAGE *program, FILE_BACKING *program_backing,
                           const DL_IMAGE *interpreter, FILE_BACKING *interp_backing,
                           const char *filename, const DL_START_VECTORS *vectors)
{
    KPROC *kproc = kproc_find(pd);
    ULONG bias = 0, ibias, i;
    DL_START_INFO info = {0};
    LONG rc;

    if (!kproc || kproc->has_image || kproc->pending_as || kproc->aspace ||
        program->nload > PROG_MAX_SEGMENTS || interpreter->nload > PROG_MAX_SEGMENTS ||
        (program->type == 3 && program->base > USER_IMAGE_BASE) ||
        interpreter->base > INTERPRETER_BASE)
        return EPLFMT;
    if (program->type == 3)
        bias = USER_IMAGE_BASE - program->base;
    ibias = INTERPRETER_BASE - interpreter->base;
    ibias = (ibias + interpreter->align - 1) & ~(interpreter->align - 1);
    if (program->size > USER_ALLOC_LIMIT - USER_IMAGE_SLACK ||
        bias % program->align ||
        !user_layout_range((VADDR)program->base + bias, program->size + USER_IMAGE_SLACK, USER_ALLOC_LIMIT) ||
        (UQUAD)interpreter->base + ibias < INTERPRETER_BASE ||
        (UQUAD)interpreter->base + ibias + interpreter->size > INTERPRETER_LIMIT)
        return EPLFMT;
    if (!kproc_load_begin_backed(pd, program->base + bias, program->size))
        return ENSMEM;
    rc = image_map_backed(kproc, program_backing, program, bias, TRUE, &kproc->layout);
    if (!rc)
        rc = image_map_backed(kproc, interp_backing, interpreter, ibias, FALSE,
                              &kproc->interpreter_layout);
    if (rc)
        return rc;
#if ARCH_M68K
    if (mcpu == 30) {
        const MMAP_REGION *region;

        /* Match LD.SO's 68030 workaround for cross-page BSR restarts.
         * Both images are in this pending root; executable file pages
         * materialized here still use the clean page cache. */
        for (region = kaspace_mmap(kproc->pending_space)->regions; region; region = region->next) {
            VADDR page, end = (VADDR)region->address + region->length;

            if (!(region->prot & ASPACE_PROT_EXEC))
                continue;
            for (page = region->address; page < end; page += USER_PAGE_SIZE) {
                if (aspace_translate(kproc->pending_as, page, NULL, NULL))
                    continue;
                rc = kaspace_mmap_demand_page(kproc->pending_space, page, ASPACE_PROT_EXEC);
                if (rc != 1)
                    return rc == 2 ? ENSMEM : rc == 3 ? EREADF : EIMBA;
            }
        }
    }
#endif
    info.phdr = program->phdr + bias;
    info.phent = 32;
    info.phnum = program->phnum;
    info.entry = program->entry + bias;
    info.base = ibias;
    info.load_bias = bias;
    rc = set_elf_stack(kproc, filename, vectors, info);
    if (rc != E_OK)
        return rc;
    kproc->layout.entry = info.entry;
    kproc->layout.end = program->base + bias + program->size;
    for (i = 0; i < interpreter->nload; i++)
        kproc->interp_bytes += kproc->interpreter_layout.seg[i].memsz;
    kproc->has_image = TRUE;
    kproc->image_backed = TRUE;
    kproc->interp_entry = interpreter->entry + ibias;
    pd->p_tbase = PTR_TO_USERPTR_UNCHECKED((UBYTE *)(uintptr_t)info.entry);
    pd->p_tlen = program->size;
    pd->p_dbase = pd->p_bbase = PTR_TO_USERPTR_UNCHECKED((UBYTE *)(uintptr_t)kproc->layout.end);
    pd->p_dlen = pd->p_blen = 0;
    return E_OK;
}
#endif

void kproc_set_creator(PD *pd, PD *creator)
{
    KPROC *kproc = kproc_find(pd);

    if (kproc)
        kproc->creator = creator;
}




/*
 * Pexec(PE_GO, PE_GOTHENFREE) from ring 3.  The basepage the caller passes is
 * only a request: it must be one the kernel made for this caller and has not
 * launched, and its public fields, which the caller may have rewritten, must
 * still describe memory that basepage owns.  Returns E_OK, EIMBA for a
 * basepage that is not (or no longer) the caller's, EPLFMT for fields out of
 * bounds.  See doc/x86_64-address-space.txt, "Basepages in ring 3".
 */

BOOL kproc_allocation_disposal_allowed(const void *base)
{
    KPROC *owner;
    ULONG i;
    for (owner=kproc_list;owner;owner=owner->next)
        if (owner->aspace)
            for (i=0;i<KPROC_BORROWS;i++)
                if (owner->borrowed[i].bytes && owner->borrowed[i].va==(VADDR)(uintptr_t)base &&
                    !kaspace_mapping_can_change(owner->aspace,owner->borrowed[i].va,owner->borrowed[i].bytes))
                    return FALSE;
    return TRUE;
}


#if KPROC_LEGACY_PRG
BOOL kproc_record_legacy_text(PD *pd, ULONG text_bytes)
{
    KPROC *kproc = kproc_find(pd);
    VADDR text = (VADDR)(uintptr_t)(pd + 1);
    if (!kproc) return FALSE;
    if (!kproc->legacy) return TRUE;
    if (kproc->aspace || kproc->has_image ||
        kproc->legacy_text_recorded || (ULONG)pd->p_tlen != text_bytes ||
        (VADDR)pd->p_tbase != text || text < (VADDR)(uintptr_t)kproc->user_start ||
        text > (VADDR)(uintptr_t)kproc->user_end ||
        (VADDR)text_bytes > (VADDR)(uintptr_t)kproc->user_end - text) return FALSE;
    kproc->legacy_text_bytes = text_bytes;
#if CONF_WITH_IMAGE_POLICY_TEST
    kproc->legacy_text_entry=text;
#endif
    kproc->legacy_text_recorded = TRUE;
    return TRUE;
}

void kproc_mark_legacy(PD *pd)
{
    KPROC *kproc = kproc_find(pd);

    if (kproc)
        kproc->legacy = TRUE;
}

/*
 * Mshrink() of the TPA of a basepage the caller owns: the pages after the first
 * `len` bytes go back to the window.  They are unmapped from every address
 * space that has them (the process's own, and the launcher's loan) first, so
 * that nothing keeps reaching memory that somebody else is about to be given.
 * Rounded up to whole pages, as the stack that is just below the new end must
 * stay.  p_hitpa of a process that has run stays what it was, as on TOS.
 */
LONG kproc_shrink_tpa(PD *caller, void *blk, long len)
{
    KPROC *kproc = kproc_find((PD *)blk), *k;
    ULONG old, keep;
    int i;

    if (!kproc || kproc->user_start != (UBYTE *)blk)
        return EIMBA;
    /* the block of the caller, or the TPA the caller runs in: a PE_GO process
     * does not own the block its launcher loaded with PE_LOAD */
    if (procmem_owner(blk) != (const void *)caller && blk != (void *)caller)
        return EACCDN;
    old = procmem_size(blk);
    if (len < (long)sizeof(PD))
        return EIMBA;
    keep = ((ULONG)len + USER_PAGE_SIZE - 1) & ~(USER_PAGE_SIZE - 1);
    if (keep > old)
        return EGSBF;
    if (keep == old)
        return E_OK;
    if (!procmem_mutation_allowed(blk,procmem_gen(blk),keep,old-keep)) return EACCDN;
    /* All adopted roots must admit the tail mutation before ANY root or
     * borrowed-size metadata changes. Checking does not revoke leases. */
    for (k = kproc_list; k; k = k->next)
        if (k->aspace && !kaspace_mapping_can_change(k->aspace,
                (VADDR)(uintptr_t)blk+keep,old-keep)) return EACCDN;
    for (k = kproc_list; k; k = k->next) {
        if (k->aspace)
            aspace_shrink_procmem(k->aspace, (VADDR)(uintptr_t)blk, keep);
        for (i = 0; i < KPROC_BORROWS; i++)
            if (k->borrowed[i].bytes && k->borrowed[i].va == (VADDR)(uintptr_t)blk)
                k->borrowed[i].bytes = keep;
    }
    if (!procmem_shrink(blk, keep)) panic("preflighted TPA shrink refused");
    if (kproc->user_end > (UBYTE *)blk + keep) {
        kproc->user_end = (UBYTE *)blk + keep;
        if (!kproc->aspace)             /* not launched yet: the launch checks p_hitpa against the block */
            ((PD *)blk)->p_hitpa = PTR_TO_USERPTR_UNCHECKED(kproc->user_end);
    }
    return E_OK;
}
#endif

BOOL kproc_borrow(PD *launcher, void *block)
{
    KPROC *kproc = kproc_find(launcher);
    VADDR va = (VADDR)(uintptr_t)block;
    VADDR bytes = procmem_size(block);
    UQUAD generation=procmem_gen(block);
    int i;

    if (!kproc || !kproc->aspace)
        return TRUE;                /* a ring-0 launcher reaches all of it */
    if (!bytes || !generation)
        return FALSE;
    for (i = 0; i < KPROC_BORROWS; i++)
        if (!kproc->borrowed[i].bytes) {
            if (!aspace_borrow(kproc->aspace, va, bytes))
                return FALSE;
            kproc->borrowed[i].va = va;
            kproc->borrowed[i].bytes = bytes;
            kproc->borrowed[i].generation=generation;
            kproc->borrowed[i].reservation=0;
            return TRUE;
        }
    return FALSE;
}

/* How many times `launcher` holds the block borrowed: pins that are its to
 * give back, as opposed to somebody else's loan or a live process's own
 * mapping. */
ULONG kproc_borrow_count(PD *launcher, void *block)
{
    VADDR va = (VADDR)(uintptr_t)block;
    KPROC *kproc;
    ULONG n = 0;
    int i;

    kproc = kproc_find(launcher);
    if (kproc && kproc->aspace)
        for (i = 0; i < KPROC_BORROWS; i++)
            if (kproc->borrowed[i].bytes && kproc->borrowed[i].va == va)
                n++;
    return n;
}

void kproc_unborrow(void *block)
{
    VADDR va = (VADDR)(uintptr_t)block;
    KPROC *kproc;
    int i;

    for (kproc = kproc_list; kproc; kproc = kproc->next)
        for (i = 0; i < KPROC_BORROWS; i++)
            if (kproc->borrowed[i].bytes && kproc->borrowed[i].va == va) {
                if (kproc->borrowed[i].generation!=procmem_gen(block)) panic("borrow incarnation changed");
                if (kproc->aspace)
                    aspace_unborrow(kproc->aspace, va, kproc->borrowed[i].bytes);
                kproc->borrowed[i].bytes = 0;
                return;
            }
}

PADDR kproc_take_kernel_stack(PD *pd, uintptr_t *top)
{
    KPROC *kproc = kproc_find(pd);
    PADDR phys;

    if (!kproc || !kproc->kstack_phys)
        return 0;
    phys = kproc->kstack_phys;
    *top = kproc->kstack_top;
    kproc->kstack_phys = 0;         /* the launcher frees it, after the exit */
    kproc->clone_startup = NULL; /* borrowed first-thread draft ends at launch */
    return phys;
}

/*
 * Malloc() memory of a ring-3 process: private pages of its own address space
 * in [USER_HEAP_BASE, USER_HEAP_LIMIT), a whole number of pages
 * per block, placed first fit.  The kernel's own pool (the window the
 * basepage and environment come from) is not where a process's Malloc()
 * memory is: that window is small and shared by every process, and its
 * addresses are the kernel's.  The pages go back with the address space
 * when the process ends; Mfree() and Mshrink() give them back sooner.
 */
BOOL kproc_has_heap(PD *pd)
{
    KPROC *kproc = kproc_find(pd);

    return kproc && kproc->aspace;
}

static VADDR stack_bytes(const KPROC *kproc)
{
    return kproc->stack_size ? kproc->stack_size : USER_STACK_SIZE;
}
/* Shared-loader execution has a separately owned guarded heap stack. Its
 * inherited limit is policy, never authority to invent a top-of-VA stack. */
static BOOL owns_top_stack(const KPROC *kproc)
{
    return !kproc->shared_exec && (!kproc->clone_guarded || kproc->clone_top_stack);
}

#if CONF_WITH_USER_CALLBACKS
USER_CALLBACK_STATE *kproc_callbacks_get(PD *pd)
{
    KPROC *k = kproc_find(pd);
    return k ? k->callbacks : NULL;
}

BOOL kproc_callbacks_set(PD *pd, USER_CALLBACK_STATE *state)
{
    KPROC *k = kproc_find(pd);
    if (!k)
        return FALSE;
    k->callbacks = state;
    return TRUE;
}

UQUAD kproc_resume_rsp(PD *pd)
{
    KPROC *k = kproc_find(pd);
    return k ? (k->resume_rsp ? k->resume_rsp : k->stack_top) : 0;
}

void kproc_record_rsp(PD *pd, UQUAD rsp)
{
    KPROC *k = kproc_find(pd);
    if (k)
        k->resume_rsp = rsp;
}

UQUAD kproc_stack_bottom(PD *pd)
{
    KPROC *k = kproc_find(pd);
    return k ? USER_STACK_TOP - stack_bytes(k) : 0;
}
UQUAD kproc_stack_top(PD *pd)
{
    KPROC *k = kproc_find(pd);
    return k ? USER_STACK_TOP : 0;
}
#endif

/* where the Malloc() memory ends: the stack's address space starts, less a guard
 * page that belongs to neither (a stack that outgrows its limit faults) */
static VADDR heap_limit(const KPROC *kproc)
{
    return USER_STACK_TOP - stack_bytes(kproc) - USER_PAGE_SIZE;
}

/* Every allocator consults the same reservations, including lazy areas
 * which do not yet have page-table entries.  The image includes startup
 * space after its last page; gaps between its segments are reserved too. */
static BOOL image_reservation(const KPROC *kproc, VADDR *first, VADDR *end)
{
    ULONG i;

    if (!kproc->has_image || !kproc->layout.nseg)
        return FALSE;
    *first = USER_VA_LIMIT;
    for (i = 0; i < kproc->layout.nseg; i++)
        if (kproc->layout.seg[i].vaddr < *first)
            *first = kproc->layout.seg[i].vaddr;
    *first &= ~(USER_PAGE_SIZE - 1);
    *end = ((kproc->layout.end + USER_PAGE_SIZE - 1) & ~(USER_PAGE_SIZE - 1)) + USER_IMAGE_SLACK;
    return TRUE;
}

#if CONF_WITH_MMAP
static void reservation_candidate(VADDR lo, VADDR hi, VADDR at, VADDR limit,
                                    VADDR *first, VADDR *end)
{
    if (hi <= at || lo >= limit)
        return;
    if (lo < at) lo = at;
    if (hi > limit) hi = limit;
    if (lo < *first) { *first = lo; *end = hi; }
    else if (lo == *first && hi > *end) *end = hi;
}

#if CONF_WITH_MMAP
/* Mapping reservations belong to the address space. A PROCESS that has none
 * yet (still loading) simply has no mappings. */
static MMAP_REGION *mapping_first(const KPROC *kproc)
{
    KASPACE_MMAP *mmap = kaspace_mmap(kproc->active_space);

    return mmap ? mmap->regions : NULL;
}
#endif

static void next_reservation(const KPROC *kproc, VADDR at, VADDR limit, BOOL mappings,
                            VADDR *first, VADDR *end)
{
    VADDR lo, hi;
    ULONG i;
    const KASPACE_HEAP *heap = kaspace_heap(kproc->active_space);
#if CONF_WITH_MMAP
    const MMAP_REGION *region;
#endif

    *first = *end = limit;
    reservation_candidate(USER_SYSTEM_BASE, USER_SYSTEM_LIMIT, at, limit, first, end);
    if (image_reservation(kproc, &lo, &hi))
        reservation_candidate(lo, hi, at, limit, first, end);
#if CONF_WITH_PRIVATE_CLONE
    if (kproc->logical_context) {
        reservation_candidate(kproc->logical_basepage,kproc->logical_basepage+kproc->logical_bp_bytes,at,limit,first,end);
        reservation_candidate(kproc->logical_environment,kproc->logical_environment+kproc->logical_env_bytes,at,limit,first,end);
    }
#endif
    /* Malloc() blocks live in the address space. */
    if (heap)
        for (i = 0; i < heap->count; i++)
            reservation_candidate(heap->blocks[i].va,
                heap->blocks[i].va + (VADDR)heap->blocks[i].pages * USER_PAGE_SIZE,
                at, limit, first, end);
#if CONF_WITH_MMAP
    if (mappings)
        for (region = mapping_first(kproc); region; region = region->next)
            reservation_candidate(region->address, (VADDR)region->address + region->length,
                                  at, limit, first, end);
#else
    (void)mappings;
#endif
}

static BOOL reservation_clear(const KPROC *kproc, VADDR at, VADDR bytes, BOOL mappings)
{
    VADDR first, end;

    if (!user_layout_range_from(at, bytes, PTOS_MMAP_FIXED_MIN, heap_limit(kproc)))
        return FALSE;
    next_reservation(kproc, at, at + bytes, mappings, &first, &end);
    return first == at + bytes;
}

static BOOL reservation_free(const KPROC *kproc, VADDR at, VADDR bytes)
{
    return reservation_clear(kproc, at, bytes, TRUE);
}
#endif

/* Free space between two reservations. The heap must also stay out of ranges
 * held by captured snapshots; automatic mmap placement has never consulted
 * them and keeps its behavior. */
static VADDR held_heap_gap(const KPROC *owner, VADDR at, VADDR end, VADDR bytes, VADDR *largest);

static VADDR gap_candidate(const KPROC *kproc, VADDR at, VADDR end, VADDR bytes,
                           VADDR *largest, BOOL honor_held)
{
    if (honor_held)
        return held_heap_gap(kproc, at, end, bytes, largest);
    if (end - at > *largest)
        *largest = end - at;
    return bytes && end - at >= bytes ? at : 0;
}

static VADDR reservation_gap(const KPROC *kproc, VADDR at, VADDR limit,
                            VADDR bytes, VADDR *largest, BOOL honor_held)
{
    VADDR first, end, found = 0, candidate;
    VADDR image_first = 0, image_end = 0;
    ULONG ordinary = 0;
#if CONF_WITH_PRIVATE_CLONE
    BOOL basepage_pending=kproc->logical_context && kproc->logical_bp_bytes;
    BOOL environment_pending=kproc->logical_context && kproc->logical_env_bytes;
#endif
    BOOL system_pending = TRUE;
    BOOL image_pending = image_reservation(kproc, &image_first, &image_end);
    const KASPACE_HEAP *heap = kaspace_heap(kproc->active_space);
#if CONF_WITH_MMAP
    const MMAP_REGION *region = mapping_first(kproc);
#endif

    /* Merge the sorted allocation lists (address-space Malloc() blocks and
     * mappings) and the fixed intervals. Each reservation
     * is consumed once, including overlaps with the image, so Malloc(-1) and
     * first-fit allocation remain linear in the list sizes. */
    *largest = 0;
    while (at < limit) {
        enum { GAP_END, GAP_SYSTEM, GAP_IMAGE, GAP_ORDINARY, GAP_MAPPING, GAP_BASEPAGE, GAP_ENVIRONMENT } source = GAP_END;

        first = end = limit;
        if (system_pending && USER_SYSTEM_BASE < first) {
            first = USER_SYSTEM_BASE;
            end = USER_SYSTEM_LIMIT;
            source = GAP_SYSTEM;
        }
        if (image_pending && image_first < first) {
            first = image_first;
            end = image_end;
            source = GAP_IMAGE;
        }
#if CONF_WITH_PRIVATE_CLONE
        if (basepage_pending && kproc->logical_basepage<first) {
            first=kproc->logical_basepage;end=first+kproc->logical_bp_bytes;source=GAP_BASEPAGE;
        }
        if (environment_pending && kproc->logical_environment<first) {
            first=kproc->logical_environment;end=first+kproc->logical_env_bytes;source=GAP_ENVIRONMENT;
        }
#endif
        if (heap && ordinary < heap->count && heap->blocks[ordinary].va < first) {
            first = heap->blocks[ordinary].va;
            end = first + (VADDR)heap->blocks[ordinary].pages * USER_PAGE_SIZE;
            source = GAP_ORDINARY;
        }
#if CONF_WITH_MMAP
        if (region && region->address < first) {
            first = region->address;
            end = first + region->length;
            source = GAP_MAPPING;
        }
#endif
        switch (source) {
#if CONF_WITH_PRIVATE_CLONE
        case GAP_BASEPAGE: basepage_pending=FALSE;break;
        case GAP_ENVIRONMENT: environment_pending=FALSE;break;
#else
        case GAP_BASEPAGE: case GAP_ENVIRONMENT: break;
#endif
        case GAP_SYSTEM: system_pending = FALSE; break;
        case GAP_IMAGE: image_pending = FALSE; break;
        case GAP_ORDINARY: ordinary++; break;
#if CONF_WITH_MMAP
        case GAP_MAPPING: region = region->next; break;
#endif
        default: break;
        }
        if (first > at) {
            candidate = gap_candidate(kproc, at, first, bytes, largest, honor_held);
            if (!found && candidate) found = candidate;
        }
        if (end > at)
            at = end;
    }
    return found;
}

/* how many bytes of Malloc()/Mmap() blocks the process holds, and how big its image is
 * (what Psetlimit()'s limits 3 and 2 count) */
static VADDR heap_malloc_bytes(const KPROC *kproc)
{
    VADDR bytes = 0;
    ULONG i;
    KASPACE_HEAP *heap = kaspace_heap(kproc->active_space);

    if (heap)
        for (i = 0; i < heap->count; i++)
            bytes += (VADDR)heap->blocks[i].pages * USER_PAGE_SIZE;
#if CONF_WITH_MMAP
    if (kproc->active_space) {
        KASPACE_MMAP *mmap = kaspace_mmap(kproc->active_space);

        bytes += mmap->bytes - mmap->image_bytes;
    }
#endif
    return bytes;
}

static VADDR image_bytes(const KPROC *kproc)
{
    VADDR bytes = 0;
    ULONG i;

    if (kproc->has_image)
        for (i = 0; i < kproc->layout.nseg; i++)
            bytes += kproc->layout.seg[i].memsz;
#if CONF_WITH_ELF_SHARED
    bytes += kproc->interp_bytes;
#endif
    return bytes;
}

/* how many more bytes the limits of Psetlimit() let the process Malloc() */
static VADDR alloc_room(const KPROC *kproc)
{
    VADDR used = heap_malloc_bytes(kproc), room = ~(VADDR)0, r;

    if (kproc->lim_data) {
        r = kproc->lim_data > used ? kproc->lim_data - used : 0;
        if (r < room)
            room = r;
    }
    if (kproc->lim_core) {
        VADDR all = used + image_bytes(kproc);

        r = kproc->lim_core > all ? kproc->lim_core - all : 0;
        if (r < room)
            room = r;
    }
    return room;
}

#if CONF_WITH_MMAP
static LONG mapping_length(UQUAD *length)
{
    if (!*length)
        return EINVAL;
    if (*length > USER_ALLOC_LIMIT - PTOS_MMAP_FIXED_MIN)
        return EIMBA;
    *length = (*length + USER_PAGE_SIZE - 1) & ~(USER_PAGE_SIZE - 1);
    return E_OK;
}

static BOOL mapping_range(UQUAD address, UQUAD length)
{
    return !(address & (USER_PAGE_SIZE - 1)) &&
           address >= PTOS_MMAP_FIXED_MIN && address < USER_ALLOC_LIMIT &&
           length <= USER_ALLOC_LIMIT - address;
}

static LONG mapping_protection(UQUAD flags, UWORD *prot)
{
    if (flags & ~(UQUAD)(PROT_READ | PROT_WRITE | PROT_EXEC))
        return EINVAL;
    if ((flags & PROT_WRITE) && (flags & PROT_EXEC))
        return EACCDN;
    *prot = flags ? ASPACE_PROT_USER : 0;  /* NONE: supervisor-only, NX */
    if (flags & PROT_WRITE)
        *prot |= ASPACE_PROT_WRITE;
    if (flags & PROT_EXEC)
        *prot |= ASPACE_PROT_EXEC;
    return E_OK;
}

/* Sorted per-process reservations; a hint may fall back to first fit, an
 * exact no-replace request may not.  No existing mapping is ever removed. */
static MMAP_REGION **mapping_slot(KPROC *kproc, UQUAD *address,
                                 UQUAD length, BOOL exact)
{
    MMAP_REGION **link;
    VADDR at, largest, limit = heap_limit(kproc);

    if (limit > USER_ALLOC_LIMIT)
        limit = USER_ALLOC_LIMIT;

    if ((!exact && *address < PTOS_MMAP_MIN) || !mapping_range(*address, length) ||
        !reservation_free(kproc, (VADDR)*address, (VADDR)length)) {
        if (exact)
            return NULL;
        at = reservation_gap(kproc, PTOS_MMAP_BASE, PTOS_MMAP_LIMIT, (VADDR)length, &largest, FALSE);
        if (!at)
            at = reservation_gap(kproc, PTOS_MMAP_MIN, limit, (VADDR)length, &largest, FALSE);
        if (!at)
            return NULL;
        *address = at;
    }
    for (link = &kaspace_mmap(kproc->active_space)->regions;
         *link && (*link)->address < *address; link = &(*link)->next)
        ;
    return link;
}

static BOOL mapping_owned_range(KPROC *p,VADDR address,VADDR bytes)
{
    MMAP_REGION *region;
    for (region=kaspace_mmap(p->active_space)->regions;region;region=region->next) {
        VADDR first=address>region->address?address:region->address;
        VADDR end=address+bytes<(UQUAD)region->address+region->length?
                    address+bytes:(VADDR)region->address+region->length;
        if (first<end && !kaspace_mapping_owned(p->active_space,p->number,p,region->reservation,first,end-first))
            return FALSE;
    }
    return TRUE;
}

static LONG do_mmap(PD *pd, UQUAD address, UQUAD length, UQUAD protection,
                UQUAD flags, UQUAD fd, UQUAD offset)
{
    KPROC *kproc = kproc_find(pd);
    MMAP_REGION **link, *region;
    UWORD prot;
    LONG rc;
    BOOL exact = (flags & MAP_FIXED_NOREPLACE) != 0;
    KASPACE_SCOPE *selected;
    BOOL shared = (flags & MAP_SHARED) != 0;
    BOOL scoped = (flags & MAP_SCOPED) != 0;
    UQUAD allowed = MAP_SHARED | MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE | MAP_SCOPED;

    if (!kproc || !kproc->aspace || !kproc->allocation_scope || !mapping_owner_live(kproc))
        return EACCDN;
    if ((flags & ~allowed) || shared == ((flags & MAP_PRIVATE) != 0) ||
        (shared && (flags & MAP_ANONYMOUS)))
        return EOPNOTSUPP;
    if (shared && (offset & (USER_PAGE_SIZE - 1))) return EINVAL;
    if (shared && (protection & PROT_EXEC)) return EACCDN;
    selected=kproc->allocation_scope;
    if (!selected) return EACCDN;
    if ((flags & MAP_ANONYMOUS) ? offset != 0 : offset > INT32_MAX)
        return EINVAL;
    if (address > 0xffffffffULL)
        return EIMBA;
    rc = mapping_length(&length);
    if (rc)
        return rc;
    rc = mapping_protection(protection, &prot);
    if (rc)
        return rc;
    if (exact) {
        if (address & (USER_PAGE_SIZE - 1))
            return EINVAL;
        if (!mapping_range(address, length))
            return EIMBA;
    } else {
        address &= ~(USER_PAGE_SIZE - 1);  /* ordinary hint, not MAP_FIXED */
    }
    link = mapping_slot(kproc, &address, length, exact);
    if (!link)
        return exact ? EACCDN : ENSMEM;
    if (length > alloc_room(kproc))
        return ENSMEM;
    region = kalloc(sizeof(*region));
    if (!region)
        return ENSMEM;
#if ARCH_M68K
    region->block_id = region->block_parent = 0;
    region->block_base = region->block_end = 0;
#endif
    region->backing = NULL; region->offset = 0; region->image = FALSE;
    if (!(flags & MAP_ANONYMOUS)) {
        if (fd > INT32_MAX) { kfree(region); return EIHNDL; }
        rc = shared ? fileback_get_shared((LONG)fd,(prot & ASPACE_PROT_WRITE) != 0,&region->backing) :
                      fileback_get((LONG)fd,&region->backing);
        if (rc) { kfree(region); return rc; }
        /* Each virtual page must start at a readable byte. The last page
         * can extend beyond EOF, where fileback_read supplies zeroes. */
        if (offset + length - USER_PAGE_SIZE >= fileback_size(region->backing) ||
            offset + length - USER_PAGE_SIZE > INT32_MAX) {
            fileback_put(region->backing); kfree(region); return EIMBA;
        }
        region->offset = (ULONG)offset;
    }
    if (!(region->reservation=kaspace_reservation_next())) {
        fileback_put(region->backing); kfree(region); return ENSMEM;
    }
    /* Backing acquisition may finish deferred file cleanup. Revalidate the
     * live owner, shared budget and placement after all fallible preparation;
     * no raw list cursor survives a callback. */
    if (!mapping_owner_live(kproc) ||
        selected!=kproc->allocation_scope) {
        fileback_put(region->backing);kfree(region);return EACCDN;
    }
    if (length>alloc_room(kproc)) { fileback_put(region->backing);kfree(region);return ENSMEM; }
    link=mapping_slot(kproc,&address,length,exact);
    if (!link || !kaspace_mapping_change(kproc->aspace,(VADDR)address,(VADDR)length)) {
        fileback_put(region->backing);kfree(region);return EACCDN;
    }
    if (scoped) {
        if (!kproc->scoped_mmap) {
            rc=kaspace_member_add_scope(kproc->active_space,kproc->number,kproc,
                                        &kproc->mapping_members,&kproc->scoped_mmap);
            if (rc) { fileback_put(region->backing);kfree(region);return rc; }
        }
        selected=kproc->scoped_mmap;
    }
    region->address = (ULONG)address;
    region->length = (ULONG)length;
    region->prot = prot;
    region->scope=selected;
    region->next = *link;
    *link = region;
    kaspace_mmap(kproc->active_space)->bytes += length;
    return (LONG)address;
}

LONG kproc_mmap(PD *pd,UQUAD address,UQUAD length,UQUAD protection,UQUAD flags,UQUAD fd,UQUAD offset)
{
    MAPPING_MUTATION mutation;
    LONG result=EACCDN;
    KSCHED_CLEANUP_SCOPE scope={0};
    ksched_cleanup_begin(&scope);
    if (mapping_open(pd,&mutation)) {
        result=do_mmap(pd,address,length,protection,flags,fd,offset);mapping_close(&mutation);
    }
    ksched_cleanup_end(&scope);
    return result;
}

/* Shutdown never returns to user code. Drop file views before flushing the
 * filesystem so unlinked chains do not become orphans on a normal reset.
 * Keep address spaces and kernel stacks intact while the syscall finishes. */
void kproc_shutdown_file_mappings(void)
{
    kaspace_shutdown_file_mappings();
}

/* The canonical regions protect the image for every member of this root. */
static BOOL mapped_image_touched(const KPROC *kproc, UQUAD address, UQUAD end)
{
    const MMAP_REGION *region;

    for (region = kaspace_mmap(kproc->active_space)->regions;
         region && region->address < end; region = region->next)
        if (region->image && address < (UQUAD)region->address + region->length)
            return TRUE;
    return FALSE;
}

static LONG do_munmap(PD *pd, UQUAD address, UQUAD length, ULONG block_base, ULONG companion, BOOL preflight)
{
    KPROC *kproc = kproc_find(pd);
    MMAP_REGION **link, *region, *tail;
    UQUAD end, first, last, region_end;
    LONG rc;

    if (!kproc || !kproc->aspace)
        return EACCDN;
    if (address & (USER_PAGE_SIZE - 1))
        return EINVAL;
    rc = mapping_length(&length);
    if (rc)
        return rc;
    if (address >= USER_VA_LIMIT)
        return EIMBA;
    end = address + length;
    if (mapped_image_touched(kproc, address, end))
        return EACCDN;
    if (!mapping_range(address, length) ||
        !reservation_clear(kproc, (VADDR)address, (VADDR)length, FALSE))
        return EIMBA;
    if (!mapping_owned_range(kproc,(VADDR)address,(VADDR)length)) return EACCDN;
    if (!kaspace_mapping_can_change(kproc->aspace, address, length)) return EACCDN;
#if !ARCH_M68K
    (void)block_base; (void)companion;
#endif
    /* Validate EVERY affected reservation before changing the first. A late
     * unexpected borrowed/device leaf cannot leave a partially unmapped prefix. */
    for (region=kaspace_mmap(kproc->active_space)->regions;region;region=region->next) {
        region_end=(UQUAD)region->address+region->length;
        if (region->address>=end) break;
        if (region_end<=address) continue;
#if ARCH_M68K
        if (region->block_base != block_base && (!companion || region->block_base != companion)) return EACCDN;
#endif
        first=address>region->address ? address : region->address;
        last=end<region_end ? end : region_end;
        if (!aspace_release_lazy_allowed(kproc->aspace,first,last-first)) return EINTRN;
    }
    if (preflight) return E_OK;
    if (!kaspace_mapping_change(kproc->aspace,address,length)) return EACCDN;
    for (link = &kaspace_mmap(kproc->active_space)->regions; *link;) {
        region = *link;
        region_end = (UQUAD)region->address + region->length;
        if (region->address >= end)
            break;
        if (region_end <= address) {
            link = &region->next;
            continue;
        }
        first = address > region->address ? address : region->address;
        last = end < region_end ? end : region_end;
        tail = NULL;
        if (first > region->address && last < region_end) {
            /* A middle cut is the only case needing metadata. Allocate it
             * before touching pages; this case intersects just one region. */
            tail = kalloc(sizeof(*tail));
            if (!tail)
                return ENSMEM;
            tail->address = (ULONG)last;
            tail->length = (ULONG)(region_end - last);
#if ARCH_M68K
            tail->block_id = tail->block_parent = 0;
            tail->block_base = tail->block_end = 0; /* only unbound regions accept middle cuts */
#endif
            tail->prot = region->prot;
            tail->reservation = region->reservation;
            tail->scope=region->scope;
            tail->backing = region->backing;
            tail->image = region->image;
            tail->offset = region->offset + (ULONG)(last - region->address);
            tail->next = region->next;
        }
        if (!aspace_release_lazy(kproc->aspace, first, last - first)) {
            kfree(tail);
            return EINTRN;              /* ledger and ownership disagree */
        }
        if (tail) fileback_hold(tail->backing);
        kaspace_mmap(kproc->active_space)->bytes -= last - first;
        if (first == region->address && last == region_end) {
            *link = region->next;
            kaspace_mmap_adjust_scan(region, region->next);
            fileback_put(region->backing);
            kfree(region);
        } else if (first == region->address) {
            region->offset += (ULONG)(last - region->address);
            region->address = (ULONG)last;
            region->length = (ULONG)(region_end - last);
            link = &region->next;
        } else {
            region->length = (ULONG)(first - region->address);
            if (tail)
                region->next = tail;
            link = &region->next;
        }
    }
    return E_OK;                       /* unmapped holes are harmless */
}

LONG kproc_munmap(PD *pd,UQUAD address,UQUAD length)
{
    MAPPING_MUTATION mutation;
    LONG result=EACCDN;
    KSCHED_CLEANUP_SCOPE scope={0};
    ksched_cleanup_begin(&scope);
    if (mapping_open(pd,&mutation)) { result=do_munmap(pd,address,length,0,0,FALSE);mapping_close(&mutation); }
    ksched_cleanup_end(&scope);
    return result;
}

#if ARCH_M68K
static MMAP_REGION *first_fragment(KPROC *p, ULONG base)
{
    ULONG page = base & ~(ULONG)(USER_PAGE_SIZE - 1);
    MMAP_REGION *r;
    for (r = mapping_first(p); r && r->address < page; r = r->next) { }
    return r && r->address == page ? r : NULL;
}

#if CONF_WITH_PRIVATE_CLONE
/* Reserve the source mutation after private snapshot validation. Publication
 * either aborts without edits or drops the complete preflighted runs outside
 * scheduler exclusion. No user return or second source actor intervenes. */
LONG kproc_block_move_prepare(PD *pd, ULONG base, ULONG companion, KPROC_BLOCK_MOVE *move)
{
    MMAP_REGION *first, *peer;
    ULONG end;
    LONG rc = EIMBA;
    if (!mapping_open(pd, &move->mutation)) return EACCDN;
    first = first_fragment(move->mutation.process, base);
    peer = first_fragment(move->mutation.process, companion);
    if (base && companion && first && peer && first->block_base == base &&
        peer->block_base == companion && peer->block_parent == first->block_id &&
        (peer->block_end + USER_PAGE_SIZE - 1) / USER_PAGE_SIZE == first->address / USER_PAGE_SIZE) {
        end = (first->block_end + USER_PAGE_SIZE - 1) & ~(ULONG)(USER_PAGE_SIZE - 1);
        move->start = peer->address;
        move->length = end - peer->address;
        move->base = base;
        move->companion = companion;
        rc = do_munmap(pd, move->start, move->length, base, companion, TRUE);
    }
    if (rc) mapping_close(&move->mutation);
    return rc;
}
void kproc_block_move_finish(KPROC_BLOCK_MOVE *move, BOOL commit)
{
    if (!move->mutation.space) return;
    if (commit && do_munmap(move->mutation.process->pd, move->start, move->length,
                            move->base, move->companion, FALSE))
        panic("preflighted clone block transfer failed");
    mapping_close(&move->mutation);
}
#endif

static LONG mapped_block(PD *pd, ULONG base, LONG size, ULONG related, BOOL resize)
{
    MAPPING_MUTATION mutation;
    MMAP_REGION *first, *peer, *r;
    ULONG start, end, cursor;
    UQUAD identity;
    LONG rc = resize ? EINVFN : EIMBA;

    if (!base || base >= USER_VA_LIMIT) return rc;
    if (!mapping_open(pd, &mutation)) return EACCDN;
    first = first_fragment(mutation.process, base);
    if (!first) goto out;
    peer = related ? first_fragment(mutation.process, related) : NULL;
    if (related && (!peer || peer->block_base != related)) goto out;
    start = first->address;
    if (first->block_base == base) {
        ULONG old_end = first->block_end;
        end = (old_end + USER_PAGE_SIZE - 1) & ~(ULONG)(USER_PAGE_SIZE - 1);
        rc = EACCDN;
        if (!mapping_owned_range(mutation.process, start, end - start)) goto out;
        if (!resize) {
            if ((!peer || first->block_parent == peer->block_id) &&
                (size == MBLOCK_SIZE || (size == MBLOCK_IDLE_SIZE &&
                 kaspace_mapping_can_change(mutation.process->aspace, start, end - start)))) {
                rc = (LONG)(old_end - base);
            }
            goto out;
        }
        if (size < 0) { rc = ERANGE; goto out; }
        if ((ULONG)size > old_end - base) { rc = EGSBF; goto out; }
        /* The caller can trim the tail while using its own bootstrap stack.
         * All other live leases protect the entire bound allocation. The
         * ordinary unmap below still checks every page actually released. */
        if (!kaspace_mapping_can_resize(mutation.process->aspace, start, end - start,
                kthread_stack_hold(ksched_exit_thread(pd))
                )) goto out;
        cursor = size ? (base + size + USER_PAGE_SIZE - 1) & ~(ULONG)(USER_PAGE_SIZE - 1) : start;
        rc = cursor < end ? do_munmap(pd, cursor, end - cursor, base, 0, FALSE) : E_OK;
        if (!rc && size) first->block_end = base + size;
    } else if (!resize && size > 0 && (ULONG)size <= USER_VA_LIMIT - base) {
        end = (base + size + USER_PAGE_SIZE - 1) & ~(ULONG)(USER_PAGE_SIZE - 1);
        if (related && (peer->address != end || peer->block_parent || peer->image ||
            !mapping_owned_range(mutation.process, end, peer->length))) goto out;
        cursor = start;
        for (r = first; r && cursor < end; r = r->next) {
            if (r->address != cursor || r->block_base || r->image ||
                r->scope != mutation.process->allocation_scope || r->length > end - cursor)
                goto out;
            cursor += r->length;
        }
        if (cursor != end || !mapping_owned_range(mutation.process, start, end - start) ||
            !kaspace_mapping_change(mutation.process->aspace, start, end - start)) goto out;
        identity = kaspace_reservation_next();
        if (!identity) { rc = EAGAIN; goto out; }
        for (r = first; r && r->address < end; r = r->next) {
            r->block_base = base;
            r->block_id = identity;
            r->block_parent = peer ? peer->block_id : 0;
        }
        first->block_end = base + size;
        rc = E_OK;
    }
out:
    mapping_close(&mutation);
    return rc;
}
static LONG mapped_identity(PD *pd, ULONG address, ULONG request_address)
{
    ULONG request[3];
    KASPACE_RESERVATION_INFO info;
    MAPPING_MUTATION mutation = {0};
    LONG rc = kproc_copy_from_user_checked(request, request_address, sizeof(request));
    UQUAD identity = 0;
    if (rc) return rc;
    if (!request[0]) return EINVAL;
    if (!mapping_open(pd, &mutation)) return EACCDN;
    if (kproc_user_access(pd, address, request[0], TRUE)) {
        MMAP_REGION *region;
        for (region = mapping_first(mutation.process); region && region->address <= address;
             region = region->next)
            if (address - region->address < region->length) break;
        if (region && region->address <= address && region->block_base) {
            MMAP_REGION *first = first_fragment(mutation.process, region->block_base);
            if (first && first->block_id == region->block_id && address >= first->block_base &&
                address < first->block_end && request[0] <= first->block_end - address)
                identity = first->block_id;
        } else {
            ULONG end = address + request[0];
            /* Pieces of one mmap reservation may have been bound separately. */
            for (; region && region->address < end; region = region->next)
                if (region->block_base) break;
            if ((!region || region->address >= end) &&
                (kaspace_reservation_info(mutation.space, address, request[0], &info) ||
                 kproc_reservation_info(pd, address, request[0], &info) == E_OK))
                identity = info.identity;
        }
    }
    mapping_close(&mutation);
    if (!identity) return EIMBA;
    request[1] = (ULONG)(identity >> 32);
    request[2] = (ULONG)identity;
    return kproc_copy_to_user_checked(request_address, request, sizeof(request));
}
static LONG mapped_operation(PD *pd, ULONG base, LONG size, ULONG related, BOOL resize)
{
    LONG rc;
    KSCHED_CLEANUP_SCOPE scope = {0};
    ksched_cleanup_begin(&scope);
    if (!resize && size == MBLOCK_IDENTITY) rc = mapped_identity(pd, base, related);
    else rc = mapped_block(pd, base, size, related, resize);
    ksched_cleanup_end(&scope);
    return rc;
}
LONG kproc_bind_alloc(PD *pd, ULONG base, LONG bytes, ULONG related)
{
    return mapped_operation(pd, base, bytes, related, FALSE);
}
LONG kproc_resize_bound(PD *pd, ULONG base, LONG size)
{
    return mapped_operation(pd, base, size, 0, TRUE);
}
#endif

/* Split a reservation at an interior boundary using preallocated metadata. */
static void mapping_split(MMAP_REGION *region, UQUAD at, MMAP_REGION *tail)
{
    *tail = *region;
    fileback_hold(tail->backing);
    tail->offset += (ULONG)(at - region->address);
    tail->address = (ULONG)at;
    tail->length = region->length - (ULONG)(at - region->address);
    region->length = (ULONG)(at - region->address);
    region->next = tail;
}

#if CONF_WITH_ELF_SHARED
/* Dynamic image permissions are owned by kernel layouts, not writable PD
 * fields. Only actual segment pages are eligible; holes and other images
 * cannot be claimed by extending the requested range. */
static BOOL standard_image_range(const KPROC *kproc, UQUAD address, UQUAD length)
{
    UQUAD page;
    ULONG which, i;
    if (!kproc->standard_entry || !kproc->interpreter_layout.nseg ||
#if CONF_WITH_IMAGE_POLICY_TEST
        kproc->image_policy_only ||
#endif
        address > USER_VA_LIMIT || length > USER_VA_LIMIT - address)
        return FALSE;
    for (page = address; page < address + length; page += USER_PAGE_SIZE) {
        BOOL found = FALSE;
        for (which = 0; which < 2; which++) {
            const PROG_LAYOUT *layout = which ? &kproc->interpreter_layout : &kproc->layout;
            for (i = 0; i < layout->nseg; i++) {
                UQUAD first = layout->seg[i].vaddr & ~(USER_PAGE_SIZE - 1);
                UQUAD end = (layout->seg[i].vaddr + layout->seg[i].memsz + USER_PAGE_SIZE - 1)
                            & ~(USER_PAGE_SIZE - 1);
                if (page >= first && page < end) found = TRUE;
            }
        }
        if (!found) return FALSE;
    }
    return TRUE;
}
#endif

static LONG do_mprot(PD *pd, UQUAD address, UQUAD length, UQUAD protection)
{
    KPROC *kproc = kproc_find(pd);
    MMAP_REGION *region, *first = NULL, *last = NULL;
    MMAP_REGION *left = NULL, *right = NULL;
    UQUAD at = address, end;
    UWORD prot;
    LONG rc;

    if (!kproc || !kproc->aspace)
        return EACCDN;
    if (address & (USER_PAGE_SIZE - 1))
        return EINVAL;
#ifdef __m68k__
    if (protection == PROT_M68K_TEXTDATA && length != USER_PAGE_SIZE)
        return EINVAL;
#endif
    rc = mapping_length(&length);
    if (rc)
        return rc;
#ifdef __m68k__
    if (protection == PROT_M68K_TEXTDATA)
        prot = ASPACE_PROT_USER | ASPACE_PROT_WRITE | ASPACE_PROT_EXEC;
    else
#endif
    {
        rc = mapping_protection(protection, &prot);
        if (rc)
            return rc;
    }
    if (mapping_range(address,length) && !mapping_owned_range(kproc,(VADDR)address,(VADDR)length)) return EACCDN;
    if (!kaspace_mapping_change(kproc->aspace, address, length)) return EACCDN;
#if CONF_WITH_ELF_SHARED
    if (standard_image_range(kproc, address, length)) {
        if (protection == PROT_M68K_TEXTDATA)
            return EACCDN;
        /* A demand-paged image changes its canonical mapping protections
         * like any other private file mapping; eager pages stay leaf-private. */
        if (!kproc->image_backed)
            return aspace_protect_private(kproc->aspace, address, length, prot) ? E_OK : EINTRN;
    }
#endif
    if (!mapping_range(address, length))
        return EIMBA;
    end = address + length;
    /* Check full coverage first, including pages not physically backed. */
    for (region = kaspace_mmap(kproc->active_space)->regions; region && at < end; region = region->next) {
        if ((UQUAD)region->address + region->length <= at)
            continue;
        if (region->address > at)
            return EIMBA;
        if (region->image && protection == PROT_M68K_TEXTDATA)
            return EACCDN;
        if (fileback_is_shared(region->backing) &&
            ((prot & ASPACE_PROT_EXEC) ||
             ((prot & ASPACE_PROT_WRITE) && !fileback_shared_writable(region->backing))))
            return EACCDN;
        if (!first)
            first = region;
        last = region;
        at = (UQUAD)region->address + region->length;
    }
    if (at < end)
        return EIMBA;
    /* At most two boundary splits are needed. Reserve both nodes before
     * changing any permission, so allocation failure is atomic. */
    if (address > first->address) {
        left = kalloc(sizeof(*left));
        if (!left)
            return ENSMEM;
    }
    if (end < (UQUAD)last->address + last->length) {
        right = kalloc(sizeof(*right));
        if (!right) {
            kfree(left);
            return ENSMEM;
        }
    }
    if (!aspace_protect_lazy(kproc->aspace, address, length, prot)) {
        kfree(left);
        kfree(right);
        return EINTRN;
    }
    if (left) {
        mapping_split(first, address, left);
        if (last == first)
            last = left;
    }
    if (right)
        mapping_split(last, end, right);
    for (region = kaspace_mmap(kproc->active_space)->regions; region; region = region->next)
        if (region->address >= address && region->address < end)
            region->prot = prot;
    /* Repeated permission changes should not accumulate redundant nodes. */
    for (region = kaspace_mmap(kproc->active_space)->regions; region && region->next;) {
        MMAP_REGION *next = region->next;

        if ((UQUAD)region->address + region->length == next->address &&
#if ARCH_M68K
            region->block_id == next->block_id &&
#endif
            region->reservation == next->reservation &&
            region->scope == next->scope && region->image == next->image &&
            kaspace_mapping_same_owners(kproc->active_space,region->reservation,region->address,region->length,
                                        next->address,next->length) &&
            region->prot == next->prot && region->backing == next->backing &&
            (!region->backing || (UQUAD)region->offset + region->length == next->offset)) {
            region->length += next->length;
            region->next = next->next;
            kaspace_mmap_adjust_scan(next, region);
            fileback_put(next->backing);
            kfree(next);
        } else {
            region = next;
        }
    }
    return E_OK;
}
LONG kproc_mprot(PD *pd,UQUAD address,UQUAD length,UQUAD protection)
{
    MAPPING_MUTATION mutation;
    LONG result=EACCDN;
    KSCHED_CLEANUP_SCOPE scope={0};
    ksched_cleanup_begin(&scope);
    if (mapping_open(pd,&mutation)) { result=do_mprot(pd,address,length,protection);mapping_close(&mutation); }
    ksched_cleanup_end(&scope);
    return result;
}
#endif

static BOOL ordinary_heap_room(KPROC *kproc)
{
    KASPACE_HEAP *heap = kaspace_heap(kproc->active_space);
    KASPACE_HEAP_BLOCK *grown;
    ULONG cap;

    if (!heap) return FALSE;
    if (heap->count < heap->capacity) return TRUE;
    cap = heap->capacity ? heap->capacity * 2 : 16;
    grown = kalloc(cap * sizeof(*grown));
    if (!grown) return FALSE;
    if (heap->blocks) {
        memcpy(grown, heap->blocks, heap->count * sizeof(*grown));
        kfree(heap->blocks);
    }
    heap->blocks = grown;
    heap->capacity = cap;
    return TRUE;
}

/* Captured views and deferred staging are already recorded in the owning
 * KASPACE lease list. Subtract them from gaps without a second mapping table. */
static VADDR held_heap_gap(const KPROC *owner,VADDR at,VADDR end,VADDR bytes,VADDR *largest)
{
    VADDR found=0;
    while (at<end) {
        VADDR first,limit;
        BOOL held=kaspace_next_held(owner->active_space,at,end,&first,&limit);
        VADDR free_end=held?first:end;
        if (free_end>at) {
            if (free_end-at>*largest) *largest=free_end-at;
            if (!found && bytes && free_end-at>=bytes) found=at;
        }
        if (!held) break;
        at=limit;
    }
    return found;
}

static VADDR heap_gap(const KPROC *kproc, VADDR bytes, VADDR *largest)
{
    return reservation_gap(kproc, USER_HEAP_BASE, heap_limit(kproc), bytes, largest, TRUE);
}

/* Malloc(): a lazy (with demand paging) block in the address-space heap */
static VADDR heap_alloc(KPROC *kproc, ULONG bytes)
{
    VADDR va, largest, size;
    UQUAD reservation = 0;
    KASPACE_HEAP *heap;
    ULONG index;

    if (!kproc || !kproc->aspace || !bytes ||
        bytes > heap_limit(kproc) - USER_HEAP_BASE)
        return 0;
#if CONF_WITH_PRIVATE_CLONE_TEST
    if (mapping_pause_actor && mapping_pause_actor==ksched_context_id()) {
        mapping_pause_actor=0;
        (void)ksched_yield(); /* real cooperative contention with root guard held */
    }
#endif
    if (!kproc->allocation_scope || !mapping_owner_live(kproc)) return 0;
    size = ((VADDR)bytes + USER_PAGE_SIZE - 1) & ~(USER_PAGE_SIZE - 1);
    if (size > alloc_room(kproc))
        return 0;                       /* over a Psetlimit() limit */
    if (!ordinary_heap_room(kproc))
        return 0;
    va = heap_gap(kproc, size, &largest);
    /* A different PROCESS can own a captured image in this shared root.
     * Lazy publication must obey the same barrier as an eager leaf mutation. */
    if (!va || !kaspace_mapping_can_change(kproc->aspace,va,size)) return 0;
    if (!(reservation=kaspace_reservation_next())) return 0;
    if (!kaspace_mapping_change(kproc->aspace,va,size) ||
        (!CONF_WITH_DEMAND_PAGING && !aspace_map_private(kproc->aspace, va, size,
                                                ASPACE_PROT_WRITE | ASPACE_PROT_USER)))
        return 0;
    heap = kaspace_heap(kproc->active_space);
    for (index = 0; index < heap->count && heap->blocks[index].va < va; index++) ;
    memmove(&heap->blocks[index + 1], &heap->blocks[index],
            (heap->count - index) * sizeof(heap->blocks[0]));
    heap->blocks[index].va = va;
    heap->blocks[index].pages = (ULONG)(size / USER_PAGE_SIZE);
    heap->blocks[index].reservation = reservation;
    heap->blocks[index].flags = 0;
    heap->blocks[index].scope=kproc->allocation_scope;
    heap->count++;
    return va;
}

/*
 * Demand paging. The stack, Malloc() blocks and anonymous mappings reserve
 * address space, but have no physical page until first touch. This is the fault
 * handler's question (and the kernel's, before it reads or writes a user buffer):
 * is `va` in such an area, and if so, back its page now.  FALSE: it is not (a
 * real fault), or no physical page could be had (the process is terminated).
 */
static BOOL lazy_area(const KPROC *kproc, VADDR va, UWORD *prot)
{
#if CONF_WITH_DEMAND_PAGING
    *prot = ASPACE_PROT_USER | ASPACE_PROT_WRITE;
#if CONF_WITH_MMAP
    if (kaspace_mmap_protection(kproc->active_space, va, prot))
        return TRUE;
#endif
    if (owns_top_stack(kproc) && va >= USER_STACK_TOP - stack_bytes(kproc) && va < USER_STACK_TOP)
        return TRUE;
    if (kaspace_heap_protection(kproc->active_space,va,prot))
        return (*prot&ASPACE_PROT_USER)!=0;
#else
    UNUSED(kproc);
    UNUSED(va);
    UNUSED(prot);
#endif
#if CONF_WITH_DEMAND_PAGING
    if (kaspace_retained_lazy_protection(kproc->active_space,va,prot)) return TRUE;
#endif
    return FALSE;               /* (without demand paging nothing is lazy) */
}

#if CONF_WITH_USER_PAGE_FAULTS
/* Resolve COW or back a lazy page and remember the stack's low page. */
static int back_page(KPROC *kproc, VADDR va, UWORD access)
{
#if !CONF_WITH_MMAP && !CONF_WITH_PRIVATE_CLONE
    UNUSED(access);
#endif
#if CONF_WITH_DEMAND_PAGING
    UWORD prot;
#endif

#if CONF_WITH_PRIVATE_CLONE
    /* Syscall copyout must split the same shared anonymous leaf as a user
     * write fault, including image pages and already-dirtied file mappings. */
    {
        int rc = aspace_cow_fault(kproc->aspace, va, access);
        if (rc >= 0) return rc;
    }
#endif
#if CONF_WITH_MMAP
    {
        int rc = kaspace_mmap_fault(kproc->active_space, va, access);
        if (rc >= 0) return rc;
    }
#endif
#if CONF_WITH_DEMAND_PAGING
    if (!lazy_area(kproc, va, &prot) || !(prot & ASPACE_PROT_USER)) return 0;
    if (!aspace_fault_in(kproc->aspace, va, prot)) return 2;
    va &= ~(USER_PAGE_SIZE - 1);
    if (owns_top_stack(kproc) && va >= USER_STACK_TOP - stack_bytes(kproc) && va < USER_STACK_TOP &&
        (!kproc->stack_low || va < kproc->stack_low))
        kproc->stack_low = va;
    return TRUE;
#else
    return 0;
#endif
}

#endif

static int demand_page(PD *pd, VADDR va, UWORD access)
{
#if CONF_WITH_USER_PAGE_FAULTS
    KPROC *kproc = kproc_find(pd);
#if CONF_WITH_DEMAND_PAGING
    UWORD prot;
#endif

    if (!kproc || !kproc->aspace)
        return 0;
#if CONF_WITH_PRIVATE_CLONE
    {
        int result = aspace_cow_fault(kproc->aspace, va, access);
        if (result >= 0) return result;
    }
#endif
#if CONF_WITH_DEMAND_PAGING
#if CONF_WITH_MMAP
    {
        int rc = kaspace_mmap_demand_page(kproc->active_space, va, access);
        if (rc >= 0) return rc;
    }
#endif
    {
        int rc = kaspace_heap_demand_page(kproc->active_space, va, access);
        if (rc >= 0) return rc;
    }
    if (!lazy_area(kproc, va, &prot) ||
        !(prot & ASPACE_PROT_USER) || (access & ~prot))
        return 0;
    if (aspace_translate(kproc->aspace, va, NULL, NULL)) {
        return 0;
    }
    return back_page(kproc, va, access);
#else
    return 0;
#endif
#else
    UNUSED(pd);
    UNUSED(va);
    UNUSED(access);
    return 0;                   /* nothing is lazy: a fault is a fault */
#endif
}

int kproc_demand_page(PD *pd,VADDR va,UWORD access)
{
#if CONF_WITH_USER_PAGE_FAULTS
    KPROC_USER_COPY operation={0};
    LONG error;
    int result;
    error=user_operation_begin(&operation,pd,va&~(VADDR)(USER_PAGE_SIZE-1),USER_PAGE_SIZE,
                               (access&ASPACE_PROT_WRITE)!=0,FALSE);
    if(error)return error==ENSMEM?2:0;
    result=demand_page(pd,va,access);
    kproc_user_copy_end(&operation);
    return result;
#else
    return demand_page(pd,va,access);
#endif
}

#if CONF_WITH_USER_PAGE_FAULTS
/* A kernel copy needs backing and no physical page is left: the
 * same end as a touch of the page by the process itself, not a bad pointer. */
static void lazy_oom(void)
{
    kcprintf("process: no physical page left for its memory\n");
#if CONF_WITH_X86_64_MEMTEST && CONF_WITH_USER_CALLBACKS
    x86_64_memtest_callback_lazy_oom();
#endif
    ksched_fault(run, 9); /* SIGKILL, as for a user-mode paging failure */
#if CONF_WITH_USER_CALLBACKS
    user_callback_fault();
#endif
    xterm((UWORD)-1);
}
#endif

/* Whether the process may read (or write) [address, address + size), the pages
 * of its lazy areas that are not there yet included: a range with a gap, or a
 * page the access is not allowed on, is not.  Changes nothing. */
static BOOL range_allowed(KPROC *kproc, VADDR address, ULONG size, BOOL write)
{
    VADDR first = address & ~(USER_PAGE_SIZE - 1);
    VADDR last = (address + size - 1) & ~(USER_PAGE_SIZE - 1), page;

    for (page = first; page <= last; page += USER_PAGE_SIZE) {
        UWORD prot;

        if (aspace_translate(kproc->aspace, page, NULL, &prot)) {
            if (!(prot & ASPACE_PROT_USER)) return FALSE;
            if (write && !(prot & ASPACE_PROT_WRITE)) {
#if CONF_WITH_PRIVATE_CLONE
                if (aspace_logical_protection(kproc->aspace, page, &prot) &&
                    (prot & ASPACE_PROT_USER) && (prot & ASPACE_PROT_WRITE)) continue;
#endif
#if CONF_WITH_MMAP
                if (aspace_file_cow(kproc->aspace, page) &&
                    kaspace_mmap_protection(kproc->active_space, page, &prot) &&
                    (prot & ASPACE_PROT_USER) && (prot & ASPACE_PROT_WRITE)) continue;
#endif
                return FALSE;
            }
        } else if (!lazy_area(kproc, page, &prot) ||
                   !(prot & ASPACE_PROT_USER) || (write && !(prot & ASPACE_PROT_WRITE))) {
            return FALSE;
        }
    }
    return TRUE;
}

/* Check the range and resolve COW for writes, including on eager kernels.
 * For lazy areas, supply the physical pages a user access would fault in.
 * The first pass rejects a range before any page is backed.  A range that is
 * fine but cannot be backed returns its precise error to the owning wrapper. */
static LONG back_user_range(KPROC *kproc, VADDR address, ULONG size, BOOL write, BOOL *backing_failed)
{
#if CONF_WITH_USER_PAGE_FAULTS
    VADDR first = address & ~(USER_PAGE_SIZE - 1);
    VADDR last = (address + size - 1) & ~(USER_PAGE_SIZE - 1), page;

    if (!range_allowed(kproc, address, size, write))
        return EIMBA;
    for (page = first; page <= last; page += USER_PAGE_SIZE) {
        UWORD prot;
        int rc;
        if (aspace_translate(kproc->aspace, page, NULL, &prot) &&
            (!write || (prot & ASPACE_PROT_WRITE))) continue;
        rc = back_page(kproc, page, write ? ASPACE_PROT_WRITE : 0);
        if (rc != 1) {
            if (backing_failed) *backing_failed=TRUE;
            return rc==0 ? EIMBA : rc==3 ? EREADF : ENSMEM;
        }
    }
    return E_OK;
#else
    UNUSED(backing_failed);
    return range_allowed(kproc, address, size, write) ? E_OK : EIMBA;   /* all of it is there */
#endif
}

/* The ordinary user-copy fault policy, called after releasing copy and file
 * owners. Only failures while supplying valid backing reach this function. */
void kproc_user_backing_fault(LONG error)
{
#if CONF_WITH_USER_PAGE_FAULTS
    if (error==EREADF) {
        kcprintf("process: file mapping I/O error\n");
        ksched_fault(run,10);
        xterm((UWORD)-1);
    }
    lazy_oom();
#else
    UNUSED(error);
#endif
}

static BOOL demand_range(KPROC *kproc, VADDR address, ULONG size, BOOL write)
{
    BOOL backing_failed=FALSE;
    LONG error=back_user_range(kproc,address,size,write,&backing_failed);

    if (backing_failed) kproc_user_backing_fault(error);
    return error == E_OK;
}

/*
 * Psetlimit(), after MiNT's (sys/k_resource.c): the limit `mode` of the process
 * is set to `value` (0: none; negative: not changed), and the old value is
 * returned.  A limit is inherited by the processes it launches later; memory
 * it already holds is not taken back.  Modes 2 and 3 are MiNT's: the process's
 * memory in total (image and Malloc() blocks) and what it Malloc()s, in bytes.
 * Mode 1, CPU time, is not kept on this port (EINVFN).  The stack is this
 * port's own mode, PSETLIMIT_STACK: how many bytes of address space the stack
 * may grow to (0: the default, USER_STACK_SIZE).  It takes that space
 * from the Malloc() memory, so it fails (ENSMEM) if a block is in the way, and
 * (ERANGE) if the stack has already grown further than the new size or the size
 * is below USER_STACK_MIN.
 */
LONG kproc_psetlimit(PD *pd, WORD mode, LONG value)
{
    KPROC *kproc = kproc_find(pd);
    VADDR old, size, highest, first, end;
#if CONF_WITH_MMAP
    const MMAP_REGION *region;
#endif

    if (!kproc || !kproc->aspace)
        return EINVFN;
    switch (mode) {
    case PSETLIMIT_CORE:
        old = kproc->lim_core;
        if (value >= 0)
            kproc->lim_core = (VADDR)value;
        return (LONG)old;
    case PSETLIMIT_DATA:
        old = kproc->lim_data;
        if (value >= 0)
            kproc->lim_data = (VADDR)value;
        return (LONG)old;
    case PSETLIMIT_STACK:
        old = stack_bytes(kproc);
        if (value < 0)
            return (LONG)old;
        if (value == 0) {
            size = USER_STACK_SIZE;
        } else {
            if ((VADDR)value < USER_STACK_MIN)
                return ERANGE;
            size = ((VADDR)value + USER_PAGE_SIZE - 1) & ~(USER_PAGE_SIZE - 1);
        }
        /* This stack is resident and sealed in a shared root. A scalar limit
         * update cannot relocate it or manufacture an unrelated lazy stack. */
        if (kproc->shared_exec)
            return size == old ? (LONG)old : EACCDN;
        if (size + USER_PAGE_SIZE > USER_STACK_TOP - USER_HEAP_BASE)
            return ENSMEM;
        highest = USER_HEAP_BASE;
        {
            KASPACE_HEAP *heap = kaspace_heap(kproc->active_space);
            if (heap && heap->count) {
                const KASPACE_HEAP_BLOCK *b = &heap->blocks[heap->count - 1];
                VADDR heap_end = b->va + (VADDR)b->pages * USER_PAGE_SIZE;
                if (heap_end > highest) highest = heap_end;
            }
        }
        if (image_reservation(kproc, &first, &end) && end > highest)
            highest = end;
#if CONF_WITH_MMAP
        for (region = mapping_first(kproc); region; region = region->next)
            if ((VADDR)region->address + region->length > highest)
                highest = (VADDR)region->address + region->length;
#endif
        if (USER_STACK_TOP - size - USER_PAGE_SIZE < highest)
            return ENSMEM;
        if (kproc->stack_low && USER_STACK_TOP - size > kproc->stack_low)
            return ERANGE;
#if CONF_WITH_MMAP
        if (size>old) {
            const MMAP_REGION *region;
            VADDR first=USER_STACK_TOP-size-USER_PAGE_SIZE,end=USER_STACK_TOP-old;
            for (region=kaspace_mmap(kproc->active_space)->regions;region;region=region->next)
                if (first<region->address+region->length && region->address<end) return ENSMEM;
        }
#endif
        if (size < old && !kaspace_mapping_can_change(kproc->aspace,
                USER_STACK_TOP-old,old-size)) return EACCDN;
        /* Lazy growth publishes a new reservation even before any fault.
         * Include the new guard page and the former guard becoming stack;
         * retired staging/foreign views can outlive the heap metadata above. */
        if (size > old && !kaspace_mapping_can_change(kproc->aspace,
                USER_STACK_TOP-size-USER_PAGE_SIZE,size-old+USER_PAGE_SIZE)) return EACCDN;
#if !CONF_WITH_DEMAND_PAGING
        /* the stack is mapped, all of it: a bigger one gets its pages now (and
         * a smaller one was refused above, every page counting as touched) */
        if (USER_STACK_TOP - size < kproc->stack_low) {
            if (!aspace_map_private(kproc->aspace, USER_STACK_TOP - size,
                                    kproc->stack_low - (USER_STACK_TOP - size),
                                    ASPACE_PROT_WRITE | ASPACE_PROT_USER))
                return ENSMEM;
            kproc->stack_low = USER_STACK_TOP - size;
        }
#endif
        kproc->stack_size = size == USER_STACK_SIZE ? 0 : size;
        return (LONG)old;
    default:
        return EINVFN;
    }
}

/*
 * The native heap always allocates private pages. Treat the MiNT global
 * selector as the default for compatibility and ignore bit 3, as MiNT does.
 * Validate the full protection field since its selectors overlap.
 */
LONG kproc_uheap_mode(WORD mode)
{
    UWORD protection = (UWORD)mode & MXMODE_PROT;

    if (mode & MXMODE_KEEP)
        return EINVFN;
    if (protection != 0 && protection != MXMODE_PROTP && protection != MXMODE_PROTG)
        return EINVFN;
    return E_OK;
}

/*
 * Maccess(addr, size, mode), MiNT's: 0 if the caller may use the range (mode 0:
 * read and write, 1: read only), else EINVAL, also for any other mode.
 */
LONG kproc_maccess(PD *pd, VADDR address, LONG size, WORD mode)
{
    if ((mode != 0 && mode != 1) || size <= 0)
        return EINVAL;
    return kproc_user_access(pd, address, (ULONG)size, mode == 0) ? E_OK : EINVAL;
}

/*
 * Mvalidate(pid, addr, size, flags), MiNT's: whether the range is memory of the
 * process, and in `flags` (a LONG of the caller, if not NULL) its protection
 * bits and map: private memory, in the one kind of RAM, is 0.  Only the
 * caller's own memory (pid 0, or its own pid) can be asked about: another
 * process's pages are not a thing this one can reach.
 */
LONG kproc_mvalidate(PD *pd, WORD pid, VADDR address, LONG size, UQUAD flags)
{
    ULONG zero = 0;

    if (pid != 0 && pid != kproc_pid(pd))
        return ESRCH;
    if (size <= 0 || !kproc_user_access(pd, address, (ULONG)size, FALSE))
        return EINVAL;
    if (flags && !kproc_copy_to_user(flags, &zero, sizeof(zero)))
        return EINVAL;
    return E_OK;
}

/* Malloc(): the address of `bytes` of fresh zeroed memory, 0 if there is none */
VADDR kproc_uheap_alloc(PD *pd, ULONG bytes)
{
    MAPPING_MUTATION mutation;
    VADDR result=0;
    KSCHED_CLEANUP_SCOPE scope={0};
    ksched_cleanup_begin(&scope);
    if (mapping_open(pd,&mutation)) {
        result=heap_alloc(mutation.process,bytes);mapping_close(&mutation);
    }
    ksched_cleanup_end(&scope);
    return result;
}

/* Malloc(-1): the size of the largest block that could be allocated */
static ULONG do_heap_largest(PD *pd)
{
    KPROC *kproc = kproc_find(pd);
    VADDR largest;

    if (!kproc || !kproc->aspace)
        return 0;
    heap_gap(kproc, 0, &largest);
    /* (Malloc() rounds a request up to whole pages: what is left, down to them) */
    if (largest > (alloc_room(kproc) & ~(USER_PAGE_SIZE - 1)))
        largest = alloc_room(kproc) & ~(USER_PAGE_SIZE - 1);
    /* without demand paging a block is backed when it is handed out: no more
     * than there is memory for.  The table of blocks is grown first if the
     * next Malloc() would have to (heap_room()), so that the memory it takes
     * is not counted as the block's: the answer is then what that Malloc()
     * gets. */
    if (!CONF_WITH_DEMAND_PAGING) {
        if (!ordinary_heap_room(kproc))
            return 0;
        if (largest > aspace_mappable_bytes())
            largest = aspace_mappable_bytes();
    }
    return (ULONG)largest;
}
ULONG kproc_uheap_largest(PD *pd)
{
    MAPPING_MUTATION mutation;
    ULONG result=0;
    KSCHED_CLEANUP_SCOPE scope={0};
    ksched_cleanup_begin(&scope);
    if (mapping_open(pd,&mutation)) { result=do_heap_largest(pd);mapping_close(&mutation); }
    ksched_cleanup_end(&scope);
    return result;
}

static KASPACE_HEAP_BLOCK *ordinary_heap_find(KPROC *kproc, VADDR va)
{
    KASPACE_HEAP *heap = kaspace_heap(kproc->active_space);
    ULONG i;
    if (!heap) return NULL;
    for (i = 0; i < heap->count; i++)
        if (heap->blocks[i].va == va) return &heap->blocks[i];
    return NULL;
}

/* unmaps and frees private pages of the process: lazy ones, some of which may
 * never have been touched, or, without demand paging, pages that are all there */
static BOOL release_pages(ASPACE *as, VADDR va, VADDR bytes)
{
#if CONF_WITH_DEMAND_PAGING
    return aspace_release_lazy(as, va, bytes);
#else
    return aspace_unmap_private(as, va, bytes);
#endif
}

#if CONF_WITH_USER_CALLBACKS
BOOL kproc_callback_mfree_allowed(PD *pd, UQUAD address)
{
    KPROC *kproc = kproc_find(pd);

    return kproc && kproc->aspace && ordinary_heap_find(kproc, address);
}

BOOL kproc_callback_stack_stable(PD *pd, UQUAD address, ULONG size)
{
    KPROC *kproc = kproc_find(pd);
    ULONG i;

    if (!kproc || !kproc->aspace)
        return FALSE;
    /* Child basepage/environment grants have an independent lifetime, even
     * though they are writable in the caller. */
    for (i = 0; i < KPROC_BORROWS; i++)
        if (kproc->borrowed[i].bytes &&
            address < kproc->borrowed[i].va + kproc->borrowed[i].bytes &&
            kproc->borrowed[i].va < address + size)
            return FALSE;
    return TRUE;
}
#endif

/* Mfree(): E_OK, or EIMBA if va is not the start of a block of this process */
static LONG do_heap_free(PD *pd, VADDR va)
{
    KPROC *kproc = kproc_find(pd);
    KASPACE_HEAP_BLOCK *ordinary;
    KASPACE_HEAP *heap;

    if (!kproc || !kproc->aspace)
        return EIMBA;
    ordinary = ordinary_heap_find(kproc, va);
    if (!ordinary) return EIMBA;
#if CONF_WITH_USER_CALLBACKS
    if (user_callback_pinned(pd, va, (UQUAD)ordinary->pages * USER_PAGE_SIZE))
        return EACCDN;
#endif
    heap = kaspace_heap(kproc->active_space);
    if (!kaspace_mapping_owned(kproc->active_space,kproc->number,kproc,ordinary->reservation,
                              va,(VADDR)ordinary->pages*USER_PAGE_SIZE)) return EACCDN;
    if (!release_pages(kproc->aspace, va, (VADDR)ordinary->pages * USER_PAGE_SIZE))
        return ERR;
    memmove(ordinary, ordinary + 1,
            (heap->count - 1 - (ULONG)(ordinary - heap->blocks)) * sizeof(*ordinary));
    heap->count--;
    return E_OK;
}

LONG kproc_uheap_free(PD *pd,VADDR va)
{
    MAPPING_MUTATION mutation;
    LONG result=EIMBA;
    KSCHED_CLEANUP_SCOPE scope={0};
    ksched_cleanup_begin(&scope);
    if (mapping_open(pd,&mutation)) { result=do_heap_free(pd,va);mapping_close(&mutation); }
    ksched_cleanup_end(&scope);
    return result;
}

/* Mshrink(): keeps the first `len` bytes of the block (rounded up to whole
 * pages); EGSBF if that would make it bigger, EIMBA if va is no block */
static LONG do_heap_shrink(PD *pd, VADDR va, long len)
{
    KPROC *kproc = kproc_find(pd);
    KASPACE_HEAP_BLOCK *ordinary;
    ULONG pages;
    VADDR keep;

    if (!kproc || !kproc->aspace)
        return EIMBA;
    ordinary = ordinary_heap_find(kproc, va);
    if (!ordinary) return EIMBA;
    pages = ordinary->pages;
    if (!kaspace_mapping_owned(kproc->active_space,kproc->number,kproc,ordinary->reservation,
                                          va,(VADDR)ordinary->pages*USER_PAGE_SIZE)) return EACCDN;
    if (len < 0)
        return ERANGE;
    if (len == 0)
        return do_heap_free(pd, va);
    keep = ((VADDR)len + USER_PAGE_SIZE - 1) / USER_PAGE_SIZE;
    if (keep > pages)
        return EGSBF;
    if (keep == pages)
        return E_OK;
#if CONF_WITH_USER_CALLBACKS
    if (user_callback_pinned(pd, va + keep * USER_PAGE_SIZE,
                            (VADDR)(pages - keep) * USER_PAGE_SIZE))
        return EACCDN;
#endif
    if (!release_pages(kproc->aspace, va + keep * USER_PAGE_SIZE,
                                     (VADDR)(pages - keep) * USER_PAGE_SIZE))
        return ERR;
    ordinary->pages = (ULONG)keep;
    return E_OK;
}
LONG kproc_uheap_shrink(PD *pd,VADDR va,long len)
{
    MAPPING_MUTATION mutation;
    LONG result=EIMBA;
    KSCHED_CLEANUP_SCOPE scope={0};
    ksched_cleanup_begin(&scope);
    if (mapping_open(pd,&mutation)) { result=do_heap_shrink(pd,va,len);mapping_close(&mutation); }
    ksched_cleanup_end(&scope);
    return result;
}


VADDR kproc_user_stack(PD *pd)
{
    KPROC *kproc = kproc_find(pd);

    return (kproc && kproc->aspace) ? kproc->stack_top : 0;
}

VADDR kproc_user_entry(PD *pd)
{
    KPROC *kproc = kproc_find(pd);

    return (kproc && kproc->aspace) ? kproc->entry : 0;
}

ASPACE *kproc_user_aspace(PD *pd)
{
    KPROC *kproc = kproc_find(pd);

    return kproc ? kproc->aspace : NULL;
}

ASPACE_ROOT kproc_user_root(PD *pd)
{
    KPROC *kproc = kproc_find(pd);

    return (kproc && kproc->aspace) ? aspace_root(kproc->aspace) : 0;
}

/* True iff [address, address + size) lies inside [start, end). */
static BOOL range_within(VADDR address, ULONG size, const UBYTE *start_p, const UBYTE *end_p)
{
    VADDR start = (VADDR)(uintptr_t)start_p;
    VADDR end = (VADDR)(uintptr_t)end_p;

    if (!start || end > USER_VA_LIMIT || end < start || end - start < size)
        return FALSE;
    return address >= start && address <= end - size;
}

static BOOL validate_user(VADDR address, ULONG size, BOOL write, BOOL materialize)
{
    KPROC *kproc = kproc_find(run);

    /* No user address reaches USER_VA_LIMIT (the 32-bit ABI's limit on
     * x86-64, the end of the user half on a 32-bit MMU).  Test the
     * subtraction, rather than address + size, so an attacker cannot wrap
     * the range. */
    if (!kproc || !size || address >= USER_VA_LIMIT || size > USER_VA_LIMIT - address)
        return FALSE;

    /* A ring-3 process: valid means mapped, user-accessible (and writable
     * for a write) in THIS process's own page tables -- not merely a number
     * that falls in some range. */
    if (kproc->aspace) {
        if (!materialize) return range_allowed(kproc, address, size, write);
        return demand_range(kproc, address, size, write) &&
               aspace_user_range_ok(kproc->aspace, address, size, write);
    }

    /* No address space (a kernel-code process, which runs in ring 0 on the
     * kernel's own tables): the ranges recorded when it was created, wholly
     * inside its environment block or wholly inside its basepage/TPA. */
    return range_within(address, size, kproc->user_start, kproc->user_end) ||
           range_within(address, size, kproc->env_start, kproc->env_end);
}

/* Maccess(), Mvalidate(): may the process touch the range?  Asks only; no page
 * of its lazy areas is backed for the answer. */
BOOL kproc_user_access(PD *pd, VADDR address, ULONG size, BOOL write)
{
    KPROC *kproc = kproc_find(pd);

    if (!kproc || !kproc->aspace || !size || address >= USER_VA_LIMIT ||
        size > USER_VA_LIMIT - address)
        return FALSE;
    return range_allowed(kproc, address, size, write);
}

LONG kproc_allocation_hold(PD *pd, const void *base, UQUAD generation,
        VADDR offset, VADDR bytes, UWORD rights, KPROC_ALLOCATION_HOLD *result)
{
    KPROC *owner;
    VADDR address = (VADDR)(uintptr_t)base, page, last;
    if (!result || result->token.base || result->token.allocation || result->token.ticket ||
        !bytes || address >= USER_VA_LIMIT || offset >= USER_VA_LIMIT-address ||
        bytes > USER_VA_LIMIT-address-offset ||
        !(rights & ASPACE_PROT_USER) ||
        (rights & ~(ASPACE_PROT_USER|ASPACE_PROT_WRITE|ASPACE_PROT_EXEC))) return EINVAL;
    if (!generation || procmem_gen(base) != generation) return EIMBA;
    owner = kproc_retain(pd);
    if (!owner || kproc_live_pd(owner) != pd || procmem_owner(base) != pd) {
        kproc_release(owner); return EACCDN;
    }
    if (kproc_group_status(owner,NULL)) { kproc_release(owner); return EACCDN; }
    address += offset;
    if (!kproc_user_access(pd,address,(ULONG)bytes,(rights & ASPACE_PROT_WRITE) != 0)) {
        kproc_release(owner); return EACCDN;
    }
    if (rights & ASPACE_PROT_EXEC) {
        last = (address+bytes-1) & ~(VADDR)(USER_PAGE_SIZE-1);
        for (page = address & ~(VADDR)(USER_PAGE_SIZE-1); ; page += USER_PAGE_SIZE) {
            UWORD prot;
            if ((!
#if CONF_WITH_PRIVATE_CLONE
                 aspace_logical_protection(owner->aspace,page,&prot)
#else
                 aspace_translate(owner->aspace,page,NULL,&prot)
#endif
                 && !lazy_area(owner,page,&prot)) || (prot & rights) != rights) {
                kproc_release(owner); return EACCDN;
            }
            if (page == last) break;
        }
    }
    if (!procmem_hold_acquire(base,generation,pd,offset,bytes,rights,
                             kproc_ref_number(owner),owner,&result->token)) {
        kproc_release(owner); return ENSMEM;
    }
    return E_OK;
}

/* Freshly authenticate KPROC-owned reservations before copying a description
 * into an owning KASPACE lease. No user PD field or caller-supplied descriptor
 * grants authority, and no lazy page is materialized during this query. */
LONG kproc_reservation_info(PD *pd, VADDR address, VADDR bytes,
                            KASPACE_RESERVATION_INFO *result)
{
    KPROC *owner = kproc_find(pd);
    KASPACE_RESERVATION_INFO info={0};
    UQUAD *birth = NULL;
    VADDR page, last;
    UWORD rights = ASPACE_PROT_USER|ASPACE_PROT_WRITE|ASPACE_PROT_EXEC;
    ULONG i;
    BOOL raw = FALSE, lazy = FALSE, captured = FALSE;
    UQUAD captured_birth=0;
    if (!result || !bytes || address >= USER_VA_LIMIT || bytes > USER_VA_LIMIT-address) return EINVAL;
    if (!owner || kproc_live_pd(owner)!=pd || !owner->active_space || !owner->aspace) return EACCDN;
    if (kaspace_reservation_info(owner->active_space,address,bytes,&info)) {
        if (!(info.flags&KASPACE_RESERVATION_CAPTURED)) {
            last=(address+bytes-1)&~(VADDR)(USER_PAGE_SIZE-1);
            for (page=address&~(VADDR)(USER_PAGE_SIZE-1);;page+=USER_PAGE_SIZE) {
                if (aspace_translate(owner->aspace,page,NULL,NULL) &&
                    !aspace_private_range_ok(owner->aspace,page,USER_PAGE_SIZE)
#if CONF_WITH_MMAP
                    && !aspace_file_cow(owner->aspace,page)
#endif
                    ) return EACCDN;
                if (page==last) break;
            }
        }
        if (!(info.flags&KASPACE_RESERVATION_CAPTURED)) { *result=info; return E_OK; }
        /* A broad existing capture cannot mask fresh subrange permissions. */
        captured=TRUE; captured_birth=info.identity;
    }
#if CONF_WITH_PRIVATE_CLONE
    if (owner->private_image && owner->private_image->committed) {
        struct private_image_snapshot *snapshot=owner->private_image;
        if (address>=snapshot->basepage && address-snapshot->basepage<snapshot->basepage_bytes &&
            bytes<=snapshot->basepage_bytes-(address-snapshot->basepage)) birth=&snapshot->basepage_birth;
        else if (address>=snapshot->environment && address-snapshot->environment<snapshot->environment_bytes &&
            bytes<=snapshot->environment_bytes-(address-snapshot->environment)) birth=&snapshot->environment_birth;
    }
    if (!birth) {
#endif
    if (range_within(address,(ULONG)bytes,owner->user_start,owner->user_end) &&
        procmem_gen(owner->user_start)==owner->tpa_gen) {
        birth=&owner->reservation_birth[0]; raw=TRUE;
    } else if (range_within(address,(ULONG)bytes,owner->env_start,owner->env_end) &&
               procmem_gen(owner->env_start)==owner->env_gen) {
        birth=&owner->reservation_birth[1]; raw=TRUE;
    } else if (owns_top_stack(owner) && address >= USER_STACK_TOP-stack_bytes(owner) &&
               address < USER_STACK_TOP && bytes <= USER_STACK_TOP-address) {
        birth=&owner->reservation_birth[2]; lazy=CONF_WITH_DEMAND_PAGING;
    }
#if CONF_WITH_PRIVATE_CLONE
    }
#endif
    /* PE_LOAD's caller owns the child compatibility allocations, while
     * their grants live in this existing borrowed-view ledger. Authenticate
     * the original allocation generation, canonical owner and current PTEs;
     * never infer USER rights from a supervisor-only construction mapping. */
    for (i=0;!birth && i<KPROC_BORROWS;i++) {
        VADDR start=owner->borrowed[i].va, length=owner->borrowed[i].bytes;
        void *base=(void *)(uintptr_t)start;
        if (length && address>=start && address-start<length && bytes<=length-(address-start) &&
            owner->borrowed[i].generation==procmem_gen(base) && procmem_owner(base)==pd) {
            birth=&owner->borrowed[i].reservation;raw=TRUE;
        }
    }
    if (!birth && owner->has_image
#if CONF_WITH_ELF_SHARED
        && !owner->image_backed
#endif
#if CONF_WITH_IMAGE_POLICY_TEST
        && !owner->image_policy_only
#endif
        ) {
        unsigned which;
        for (which=0;!birth && which<
#if CONF_WITH_ELF_SHARED
             2
#else
             1
#endif
             ;which++) {
            const PROG_LAYOUT *layout=&owner->layout;
#if CONF_WITH_ELF_SHARED
            if (which) layout=&owner->interpreter_layout;
#endif
            for (i=0;i<layout->nseg;i++) {
                VADDR start=(VADDR)layout->seg[i].vaddr;
                UQUAD length=layout->seg[i].memsz;
                if (start<USER_VA_LIMIT && length<=USER_VA_LIMIT-start &&
                    address>=start && address-start<length && bytes<=length-(address-start)) {
                    birth=&owner->reservation_birth[3+which]; break;
                }
            }
        }
    }
    if (!birth && captured) {
        birth=&captured_birth;
        lazy=(info.flags&KASPACE_RESERVATION_LAZY)!=0;
    }
    if (!birth) return EACCDN;
    last=(address+bytes-1)&~(VADDR)(USER_PAGE_SIZE-1);
    for (page=address&~(VADDR)(USER_PAGE_SIZE-1);;page+=USER_PAGE_SIZE) {
        PADDR physical;
        UWORD protection;
        BOOL mapped=aspace_translate(owner->aspace,page,&physical,&protection);
#if CONF_WITH_PRIVATE_CLONE
        if (mapped && !aspace_logical_protection(owner->aspace,page,&protection)) return EACCDN;
#endif
        if (mapped) {
            if (raw) {
                if (physical!=procmem_phys_of(page)) return EACCDN;
            } else if (!captured_birth && !aspace_private_range_ok(owner->aspace,page,USER_PAGE_SIZE))
                return EACCDN;
        } else if (!lazy || !lazy_area(owner,page,&protection)) return EACCDN;
        rights &= protection;
        if (page==last) break;
    }
    if (!(rights&ASPACE_PROT_USER)) {
#if CONF_WITH_SHARED_VM_PEXEC
        if(raw || lazy) return EACCDN;
#else
        return EACCDN;
#endif
    }
    if (!*birth && !(*birth=kaspace_reservation_next())) return ENSMEM;
    info.address=address; info.bytes=bytes; info.identity=*birth;
    info.rights=rights; info.flags=KASPACE_RESERVATION_CAPTURED|(lazy?KASPACE_RESERVATION_LAZY:0);
    if(!(rights&ASPACE_PROT_USER)) info.flags|=KASPACE_RESERVATION_INACCESSIBLE;
    *result=info;
    return E_OK;
}

LONG kproc_reservation_hold(PD *pd, VADDR address, VADDR bytes,
        UQUAD reservation, UWORD rights, KASPACE_RESERVATION_HOLD *result)
{
    KPROC *owner;
    KASPACE *space;
    LONG error;
    if (!result || result->ticket) return EINVAL;
    owner = kproc_retain(pd);
    if (!owner || kproc_live_pd(owner) != pd || !(space=kproc_active_space(owner))) {
        kproc_release(owner); return EACCDN;
    }
    if (kproc_group_status(owner,NULL)) { kproc_release(owner); return EACCDN; }
    {
        KASPACE_RESERVATION_INFO info;
        error=kproc_reservation_info(pd,address,bytes,&info);
        if (!error && info.identity!=reservation) error=EACCDN;
        if (!error) {
            if (info.flags&KASPACE_RESERVATION_CAPTURED)
                error=kaspace_reservation_hold_captured(space,&info,address,bytes,rights,
                            kproc_ref_number(owner),owner,result);
            else if (!kaspace_mapping_owned(space,owner->number,owner,reservation,address,bytes)) error=EACCDN;
            else error=kaspace_reservation_hold(space,reservation,address,bytes,rights,
                             kproc_ref_number(owner),owner,result);
        }
    }
    if (error) kproc_release(owner);
    return error;
}

LONG kproc_reservation_duplicate(const KASPACE_RESERVATION_HOLD *source,
                                KASPACE_RESERVATION_HOLD *result)
{
    KPROC *identity;
    LONG error;
    if (!result || result->ticket) return EINVAL;
    identity = kaspace_reservation_owner(source);
    if (!identity) return EIMBA;
    if (!(identity=kproc_retain_identity(identity))) return ENSMEM;
    error = kaspace_reservation_duplicate(source,identity,result);
    if (error) kproc_release(identity);
    return error;
}

BOOL kproc_reservation_release(KASPACE_RESERVATION_HOLD *hold)
{
    void *identity = NULL;
    BOOL released;
    KSCHED_CLEANUP_SCOPE scope={0};
    ksched_cleanup_begin(&scope);
    released=kaspace_reservation_release(hold,&identity);
    if (released) kproc_release(identity);
    ksched_cleanup_end(&scope); /* no checkpoint with a caller's batch still owned */
    return released;
}

LONG kproc_allocation_duplicate(const KPROC_ALLOCATION_HOLD *source,
                                KPROC_ALLOCATION_HOLD *result)
{
    PROCMEM_HOLD_INFO info;
    KPROC *identity;
    if (!source || !result || result->token.base || result->token.allocation || result->token.ticket)
        return EINVAL;
    if (!procmem_hold_info(&source->token,&info)) return EIMBA;
    identity = kproc_retain_identity(info.owner_identity);
    if (!identity) return ENSMEM;
    if (!procmem_hold_duplicate(&source->token,identity,&result->token)) {
        kproc_release(identity); return ENSMEM;
    }
    return E_OK;
}

BOOL kproc_allocation_release(KPROC_ALLOCATION_HOLD *hold)
{
    void *identity = NULL;
    BOOL released;
    KSCHED_CLEANUP_SCOPE scope={0};
    ksched_cleanup_begin(&scope);
    released=hold && procmem_hold_release(&hold->token,&identity);
    if (released) kproc_release(identity); /* already unpublished */
    ksched_cleanup_end(&scope);
    return released;
}

BOOL kproc_validate_user_range(VADDR address, ULONG size)
{
    return validate_user(address, size, FALSE, TRUE);
}

#if CONF_WITH_MMAP
BOOL kproc_user_buffer_allowed(VADDR address, ULONG size, BOOL write)
{
    return validate_user(address, size, write, FALSE);
}
#endif

BOOL kproc_validate_user_exec(VADDR address)
{
    KPROC *kproc = kproc_find(run);
    UWORD prot;

    if (!kproc || !kproc->aspace || address >= USER_VA_LIMIT) return FALSE;
    /* Mapping-owned logical permissions survive CLONE_VM, creator retirement
     * and PD reuse. m68k preserves EXEC in software descriptor bits even
     * without PRIVATE_CLONE; no hardware NX or PROCESS-local layout is assumed.
     * COW may temporarily remove hardware WRITE while retaining logical rights. */
    if (!
#if CONF_WITH_PRIVATE_CLONE
        aspace_logical_protection(kproc->aspace, address, &prot)
#else
        aspace_translate(kproc->aspace, address, NULL, &prot)
#endif
        && !lazy_area(kproc, address & ~(USER_PAGE_SIZE - 1), &prot)) return FALSE;
    return (prot & (ASPACE_PROT_USER | ASPACE_PROT_EXEC)) ==
           (ASPACE_PROT_USER | ASPACE_PROT_EXEC);
}

BOOL kproc_validate_user_write(VADDR address, ULONG size)
{
    return validate_user(address, size, TRUE, TRUE);
}

/* User-copy operations retain live rights, not just a PROCESS observer. The
 * existing lease ledger fences mappings while the normal fault/COW engine
 * supplies backing. No metadata lock spans faults, copies or final puts. */
static LONG user_operation_begin(KPROC_USER_COPY *copy,PD *pd,VADDR address,ULONG bytes,BOOL write,BOOL materialize)
{
    KOWNER_GUARD guard;
    LONG error=E_OK;
    if(!copy || copy->active || copy->process || copy->space || copy->lease ||
       !bytes || address>=USER_VA_LIMIT || bytes>USER_VA_LIMIT-address)return EIMBA;
    ksched_cleanup_begin(&copy->cleanup);
    copy->active=TRUE;copy->pd=pd;copy->address=address;copy->bytes=bytes;copy->write=write;
    copy->backing_failed=FALSE;
    kowner_enter(&guard,KOWNER_PROCESS);
    copy->process=kproc_find(pd);
    if(!copy->process || copy->process->destroying_pd || copy->process->file_cleanup_started ||
       copy->process->user_copies==~(ULONG)0 ||
       !kproc_retain_live(copy->process)) { copy->process=NULL;error=EACCDN; }
    else {
        copy->process->user_copies++;
        copy->number=copy->process->number;
        if(copy->process->active_space) {
            copy->space=kaspace_share(copy->process->active_space);
            if(!copy->space)error=ENSMEM;
        }
    }
    kowner_leave(&guard);
    if(!error && copy->space)
        error=kaspace_copy_begin(copy->space,address,bytes,write,&copy->lease);
    if(!error && materialize) {
        if(copy->space)error=back_user_range(copy->process,address,bytes,write,&copy->backing_failed);
        else if(!validate_user(address,bytes,write,FALSE))error=EIMBA;
    }
    if(!error && (kproc_live_pd(copy->process)!=copy->pd || (materialize && run!=copy->pd) ||
       kproc_ref_number(copy->process)!=copy->number ||
       kproc_active_space(copy->process)!=copy->space ||
       (materialize && copy->lease && !kaspace_copy_valid(copy->lease))))
        error=EACCDN;
    if(error) {
        BOOL failed=copy->backing_failed;
        kproc_user_copy_end(copy);
        copy->backing_failed=failed;
    }
    return error;
}
LONG kproc_user_copy_begin(KPROC_USER_COPY *copy,VADDR address,ULONG bytes,BOOL write)
{ return user_operation_begin(copy,run,address,bytes,write,TRUE); }
static BOOL user_copy_valid(const KPROC_USER_COPY *copy)
{
    return copy && copy->active && copy->process && run==copy->pd &&
        kproc_live_pd(copy->process)==copy->pd && copy->process->number==copy->number &&
        kproc_active_space(copy->process)==copy->space &&
        (!copy->lease || kaspace_copy_valid(copy->lease));
}
static BOOL user_copy_range(KPROC_USER_COPY *copy,ULONG offset,ULONG bytes,
                            void *destination,const void *source,BOOL write)
{
    VADDR address;

    kowner_assert_unlocked();
    if(!user_copy_valid(copy) || copy->write!=write ||
       offset>copy->bytes || bytes>copy->bytes-offset)return FALSE;
    address=copy->address+offset;
    if(copy->space) {
        ASPACE *space=kaspace_backend(copy->space);

        if(write)return aspace_copy_to_user(space,address,source,bytes);
        return aspace_copy_from_user(space,destination,address,bytes);
    }
    if(write)memcpy((void *)(uintptr_t)address,source,bytes);
    else memcpy(destination,(const void *)(uintptr_t)address,bytes);
    return TRUE;
}
BOOL kproc_user_copy_read(KPROC_USER_COPY *copy,void *destination)
{
    return copy && user_copy_range(copy,0,copy->bytes,destination,NULL,FALSE);
}
BOOL kproc_user_copy_write(KPROC_USER_COPY *copy,const void *source)
{
    return copy && user_copy_range(copy,0,copy->bytes,NULL,source,TRUE);
}
BOOL kproc_user_copy_valid(const KPROC_USER_COPY *copy)
{ return user_copy_valid(copy); }
BOOL kproc_user_copy_range(KPROC_USER_COPY *copy,ULONG offset,void *buffer,ULONG bytes)
{
    return copy && user_copy_range(copy,offset,bytes,buffer,buffer,copy->write);
}
void kproc_user_copy_end(KPROC_USER_COPY *copy)
{
    KPROC *process;
    KASPACE *space;
    KASPACE_LEASE *lease;
    KSCHED_CLEANUP_SCOPE retirement={0};
    if(!copy || !copy->active)return;
    /* Validate/consume the original scope BEFORE dereferencing moved owners.
     * No callback/handoff/checkpoint lies between these two metadata calls. */
    ksched_cleanup_end(&copy->cleanup);
    ksched_cleanup_begin(&retirement);
    process=copy->process;space=copy->space;lease=copy->lease;
    memset(copy,0,sizeof(*copy)); /* unpublish before any destructor can reenter */
    kaspace_lease_release(&lease);kaspace_put(space);
    if(process) {
        KOWNER_GUARD guard; kowner_enter(&guard,KOWNER_PROCESS);
        if(!process->user_copies)panic("PROCESS user-copy admission underflow");
        process->user_copies--;
        kowner_leave(&guard);
        kproc_release(process);
    }
    ksched_cleanup_end(&retirement);
}
static LONG copy_user_operation(VADDR address,void *destination,const void *source,ULONG bytes,BOOL write,BOOL fatal)
{
    KPROC_USER_COPY copy={0};
    LONG error;
    if(!bytes)return E_OK;
    error=kproc_user_copy_begin(&copy,address,bytes,write);
#if CONF_WITH_USER_PAGE_FAULTS
    if(error==EIMBA && copy.backing_failed && fatal)lazy_oom();
#else
    UNUSED(fatal);
#endif
    if(error)return error;
    if(write ? !kproc_user_copy_write(&copy,source) : !kproc_user_copy_read(&copy,destination))error=EIMBA;
    kproc_user_copy_end(&copy);
    return error;
}
static BOOL ordinary_copy_error(LONG error)
{
    if(error==E_OK)return TRUE;
#if CONF_WITH_USER_PAGE_FAULTS
    if(error==EREADF) {
        kcprintf("process: file mapping I/O error\n");
        ksched_fault(run,10);
        xterm((UWORD)-1);
    }
    if(error==ENSMEM)lazy_oom();
#endif
    return FALSE;
}
BOOL kproc_copy_from_user(void *dst,VADDR address,ULONG bytes)
{ return bytes && ordinary_copy_error(copy_user_operation(address,dst,NULL,bytes,FALSE,TRUE)); }
BOOL kproc_copy_to_user(VADDR address,const void *src,ULONG bytes)
{ return bytes && ordinary_copy_error(copy_user_operation(address,NULL,src,bytes,TRUE,TRUE)); }
/* Back-only preparation grants no persistent copy rights. Consumers retaining
 * a result across callbacks use KPROC_USER_COPY through their final commit. */
LONG kproc_back_user_write_checked(VADDR address,ULONG bytes)
{
    KPROC_USER_COPY copy={0};
    LONG error;
    if(!bytes)return E_OK;
    error=kproc_user_copy_begin(&copy,address,bytes,TRUE);
    if(!error)kproc_user_copy_end(&copy);
    return error;
}
LONG kproc_copy_from_user_checked(void *dst,VADDR address,ULONG bytes)
{ return copy_user_operation(address,dst,NULL,bytes,FALSE,FALSE); }
LONG kproc_copy_to_user_checked(VADDR address,const void *src,ULONG bytes)
{ return copy_user_operation(address,NULL,src,bytes,TRUE,FALSE); }

BOOL kproc_copy_from_user_resident(void *dst, VADDR address, ULONG size)
{
    KPROC *kproc = kproc_find(run);
    if (kproc && kproc->aspace)
        return size && address < USER_VA_LIMIT && size <= USER_VA_LIMIT - address &&
               aspace_copy_from_user(kproc->aspace, dst, address, size);
    /* With no ASPACE the ordinary path checks only recorded kernel ranges. */
    return kproc_copy_from_user(dst, address, size);
}

BOOL kproc_copy_to_user_resident(VADDR address, const void *src, ULONG size)
{
    KPROC *kproc = kproc_find(run);
    if (kproc && kproc->aspace)
        return size && address < USER_VA_LIMIT && size <= USER_VA_LIMIT - address &&
               aspace_copy_to_user(kproc->aspace, address, src, size);
    return kproc_copy_to_user(address, src, size);
}

#if CONF_WITH_SHARED_VM_PEXEC && CONF_WITH_PRIVATE_CLONE_TEST
static UWORD shared_fail_after,shared_steps;
static UWORD shared_dependency_after,shared_dependency_steps;
void kproc_shared_dependency_test_fail_after(UWORD after)
{ shared_dependency_after=after;shared_dependency_steps=0; }
UWORD kproc_shared_dependency_test_steps(void) { return shared_dependency_steps; }
static BOOL shared_dependency_point(void)
{
    shared_dependency_steps++;
    return shared_dependency_after && !--shared_dependency_after;
}
void kproc_shared_test_fail_after(UWORD after) {shared_fail_after=after;shared_steps=0;}
UWORD kproc_shared_test_steps(void) {return shared_steps;}
static BOOL shared_failure_point(void)
{
    shared_steps++;
    return shared_fail_after && !--shared_fail_after;
}
#else
#if CONF_WITH_SHARED_VM_PEXEC
static BOOL shared_failure_point(void) {return FALSE;}
#endif
#define shared_dependency_point() FALSE
#endif
#include "kproc_shared_exec.h"


#else /* CONF_WITH_KPROC */

UWORD kproc_effective_uid(PD *pd)
{
    UNUSED(pd);
    return 0;
}

BOOL kproc_create(PD *pd)
{
    (void)pd;
    return TRUE;
}

void kproc_destroy(PD *pd)
{
    (void)pd;
}

#endif /* CONF_WITH_KPROC */
