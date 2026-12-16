/*
 * uspace.c - GEMDOS process switching of processes in address spaces of their
 *            own (ARM)
 *
 * The ARM counterpart of bdos/arch/x86_64/rwa.c
 * (doc/mmu-address-space.txt).  Pexec() waits in gouser() on the kernel stack
 * of the launcher, with a jmp_buf of its own; the new process runs on a kernel
 * stack and in an address space of its own, and when it ends -- by Pterm() or
 * by a fault -- termuser() returns to the launcher by longjmp(), which then
 * gets its own address space back.  The entry of a call (uspaceasm.S) keeps
 * what the caller had in a frame on the stack of the process, so a launcher
 * suspended in Pexec() keeps its frame while its child makes calls.
 *
 * Copyright (C) 2026 The pTOS development team.
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

#include "config.h"


#include "portab.h"
#include "bdosdefs.h"
#include "tosvars.h"
#include "gemerror.h"
#include "bdosstub.h"
#include "setjmp.h"
#include "fs_error.h"
#include "kproc.h"
#include "kthread.h"
#include "kprint.h"
#include "biosext.h"
#include "procmem.h"
#include "aspace32.h"
#include "ksched.h"
#include "native_sched_backend.h"
#include "arch/arm/asm.h"
#include "arch/arm/irqframe.h"
#include "interrupt_restart.h"
#include "thread_startup32.h"
#if CONF_WITH_EXEC_REPLACE
#include "exec_handoff.h"
#endif
#include "string.h"
#include "fs.h"
#include "arch/arm/fpusave.h"
#include "syscall_return.h"
#include "ksignal_return.h"
#if CONF_WITH_USER_CALLBACKS
#include "../../user_callback.h"
#endif
#if CONF_WITH_SAVED_RETURN
extern void arm_enter_saved_user(const void *, ULONG) NORETURN;
#endif

extern long osif(long *pw);                     /* bdos/bdosmain.c */

void gouser(void);
void termuser(void) NORETURN;
extern void arm_enter_user(ULONG entry, ULONG user_sp, ULONG basepage, ULONG kstack_top) NORETURN;
extern void arm_enter_prepared_user(const THREAD_STARTUP32 *image, ULONG kstack_top) NORETURN;

/* the frame of a GEMDOS call (uspaceasm.S), lowest address first */
struct uframe {
#if FPU_ALL_BYTES
    ULONG fpu[FPU_ALL_BYTES / 4];
#endif
    ULONG usp, ulr;
    ULONG r[13];
    ULONG pad;
    ULONG lr, spsr;
};

#define SUPER   0x20

/*
 * The call of a process: the function in r0 and its arguments in r1-r4, the
 * way osif() takes them (a native long each), which checks every pointer
 * against the pages of the caller.  Super() is the one call that is not
 * GEMDOS's: a process stays in user mode (Super(1) says so).
 */
void arm_gemdos_dispatch(struct uframe *f);
#if CONF_WITH_USER_CALLBACKS
void arm_user_callback_service(struct uframe *f);

void arm_user_callback_service(struct uframe *f)
{
    kproc_record_rsp(run,f->usp);
    if (!user_callback_syscall_allowed(((UQUAD)USER_CALLBACK_CLASS << 32) | f->r[0], f->r[1])) {
        f->r[0] = EACCDN;
        return;
    }
    f->r[0] = user_callback_service(f->r[0],f->r[1],f->r[2],f->r[3],f->lr);
}
#endif

static void gemdos_call(struct uframe *f)
{
    long pw[8];
    int i;
#if CONF_WITH_IRQ_RESTART
    if((f->spsr&0x1f)==0x10) interrupt_restart_user_entry();
#endif

    for (i = 0; i < 8; i++)
        pw[i] = (long)f->r[i];
#if CONF_WITH_SAVED_RETURN
    if (
#if CONF_WITH_FORK_RETURN_TEST
        (pw[0] == 0x190 && !pw[1] && ((ULONG)pw[2] & 0xffff0000UL) == FORK_RETURN_PROBE) ||
#endif
#if CONF_WITH_FORK
        pw[0] == GEMDOS_PFORK || pw[0] == GEMDOS_PVFORK ||
#endif
        FALSE) {
        SYSCALL_RETURN saved;
        typedef char frame_size_check[(sizeof(saved.user) == sizeof(*f)) ? 1 : -1];
        (void)sizeof(frame_size_check);
#if FPU_ALL_BYTES
        {
            ULONG fpexc;
            __asm__ volatile ("vmrs %0,fpexc" : "=r"(fpexc));
            if ((fpexc & 0xc0000000UL) != 0x40000000UL) {
                f->r[0] = EINVFN; return; /* no pending VFP restart image */
            }
        }
#endif
        /* A32 user mode only: a Thumb (or other) caller is refused before
         * any construction, wherever its return address lies. */
        if ((f->spsr & 0x3f) != 0x10) { f->r[0] = EINVFN; return; }
        memset(&saved, 0, sizeof(saved));
        memcpy(&saved.user, f, sizeof(*f));
        saved.mappings.entry = f->lr;
        saved.mappings.thread_pointer = kthread_user_pointer(ksched_exit_thread(run));
        /* SVC takes its arguments in registers and needs no user-stack
         * bytes above SP, and A32 has no red zone: the checked window is
         * the 16 bytes ending at SP rounded up to 16, so callers at the
         * exclusive stack top or near their lower stack guard fork too. */
        if (f->usp<16 || f->usp>USER_VA_LIMIT) { f->r[0]=EINVFN; return; }
        saved.mappings.stack_base = ((f->usp + 15) & ~15UL) - 16;
        saved.mappings.stack_size = 16;
#if CONF_WITH_FORK
        if (pw[0] != 0x190) {
            f->r[0] = proc_clone_fork(&saved, pw[0] == GEMDOS_PVFORK);
            return;
        }
#endif
#if CONF_WITH_FORK_RETURN_TEST
        f->r[0] = proc_clone_return_probe(&saved, (UWORD)pw[2]);
#endif
        return;
    }
#endif
    if (pw[0] == SUPER)
        f->r[0] = (ULONG)(pw[1] == 1 ? 0L : EACCDN);
    else
        f->r[0] = (ULONG)osif(pw);
}

#if CONF_WITH_SIGNALS
BOOL ksignal_backend_ready(void)
{
    return TRUE;
}

static void signal_syscall_return(struct uframe *f, BOOL returning)
{
    SYSCALL_USER_IMAGE image;
    VADDR handler, stack, bridge;
    ULONG signal;

    if ((f->spsr & 0x3f) != 0x10)
        return; /* Native pTOS applications and their handlers use A32. */
    if (returning && f->r[0] == E_OK && ksignal_restore(f->lr, &image))
        memcpy(f, &image, sizeof(*f));
    ksched_job_checkpoint();
    if (!ksignal_pending(ksched_exit_thread(run)))
        return;
    memcpy(&image, f, sizeof(image));
    if (ksignal_deliver(&image, &handler, &stack, &bridge, &signal)) {
        f->r[0] = signal;
        f->usp = stack;
        f->ulr = bridge;
        f->lr = handler;
    }
}

void arm_bios_console_dispatch(struct uframe *f);

void arm_bios_console_dispatch(struct uframe *f)
{
    const WORD fn = f->r[0], device = f->r[1];
    extern const PFLONG bios_vecs[];

#if CONF_WITH_USER_CALLBACKS
    kproc_record_rsp(run, f->usp);
    if (!user_callback_syscall_allowed((13ULL << 32) | f->r[0], f->r[1])) {
        f->r[0] = EACCDN;
        return;
    }
#endif
    /* Entry admits only BIOS functions 1, 2, 3 and 8 for device 2. */
    if (fn == 3)
        f->r[0] = ((LONG (*)(WORD, WORD))bios_vecs[fn])(device, (WORD)f->r[2]);
    else
        f->r[0] = ((LONG (*)(WORD))bios_vecs[fn])(device);
    signal_syscall_return(f, FALSE);
}
#endif

void arm_gemdos_dispatch(struct uframe *f)
{
#if CONF_WITH_SIGNALS
    BOOL returning = f->r[0] == GEMDOS_PSIGRETURN;
#endif
#if CONF_WITH_USER_CALLBACKS
    kproc_record_rsp(run, f->usp);
    if (!user_callback_syscall_allowed((1ULL << 32) | f->r[0], f->r[1])) {
        f->r[0] = EACCDN;
        return;
    }
#endif
    gemdos_call(f);
#if CONF_WITH_USER_CALLBACKS
    user_callback_return_work(f->usp);
    if (user_callback_active()) return;
#endif
#if CONF_WITH_SIGNALS
    signal_syscall_return(f, returning);
#endif
}

#if CONF_WITH_USER_PAGE_FAULTS
/*
 * A data or prefetch abort in the process that is running (bios/arch/arm/vectors.c
 * asks before it ends the process): if it is a translation or permission fault
 * on a page of a lazy area -- stack, Malloc(), Mmap() memory -- or a write to a
 * file page that is shared until then, back or copy it with the access the
 * instruction made.  0: not a lazy page; 1: done, the instruction runs again;
 * 2: it is one and no physical page is left; 3: I/O error of a file mapping.
 */
int arm_demand_page(ULONG address, ULONG fsr, int fetch);

int arm_demand_page(ULONG address, ULONG fsr, int fetch)
{
    ULONG status = (fsr & 0xf) | ((fsr >> 6) & 0x10);
    ASPACE_ROOT root = kproc_user_root(run);

    /* 0b00101 / 0b00111: translation fault (section / page), 0b01101 / 0b01111:
     * permission fault; anything else (alignment, external abort, domain) is
     * the process's own error */
    if (status != 0x05 && status != 0x07 && status != 0x0d && status != 0x0f)
        return 0;
    if (address >= USER_VA_LIMIT || !root || root != aspace_hw_current())
        return 0;
    return kproc_demand_page(run, address,
                             fetch ? ASPACE_PROT_EXEC
                                   : ((fsr & 0x800) ? ASPACE_PROT_WRITE : 0));
}
#endif

/*
 * The resume point of each launch that waits: one jmp_buf per level of
 * Pexec() in progress, innermost first.
 */
struct uspace_launch {
    FS_ERROR_STATE error; /* immutable enclosing scope across setjmp/longjmp */
    jmp_buf resume;
    struct uspace_launch *previous;
    PD *pd;
    PADDR stack_phys;
    uintptr_t stack_top;
    KPROC * volatile exit_process;
    KPROC * volatile fallback_observer;
    volatile UWORD exit_status;
    volatile BOOL exit_resident;
    volatile ULONG exit_resident_len;
    volatile BOOL exit_final;
#if CONF_WITH_EXEC_REPLACE
    volatile BOOL relaunch; /* Pexec(200): enter the committed image again */
#endif
};
static struct uspace_launch *get_uspace_launch(void) { return ksched_loaded_launcher(); }
static void set_uspace_launch(struct uspace_launch *launch) { ksched_set_loaded_launcher(launch); }
/* Borrowed only during IRQ capture on this CPU. The launcher retains the
 * transferred syscall stack; no ownership is moved into the captured image. */
BOOL arm_process_irq_stack(PD *pd, uintptr_t *base, uintptr_t *top)
{
    struct uspace_launch *launch=get_uspace_launch();
    if (!launch || launch->pd!=pd || !launch->stack_phys || launch->exit_process) return FALSE;
    *base=(uintptr_t)pmem32_virt(launch->stack_phys); *top=launch->stack_top;
    return TRUE;
}
/* IRQ exclusion covers the serialized cooperative handoff, not execution.
 * User registers stay in the suspended trap frame on this context's stack.
 * Never publish another task until its continuation and resource owners exist. */
void arch_set_user_thread_pointer(ULONG pointer)
{
    __asm__ volatile ("mcr p15,0,%0,c13,c0,3" :: "r"(pointer) : "memory");
    instruction_sync_barrier();
}

void native_sched_save(NATIVE_SCHED_CONTEXT *context)
{
    context->flags = native_sched_irq_save();
    ksched_verify_switch_boundary();
    context->pd = run;
    context->root = aspace_hw_current();
    __asm__ volatile ("stmia %0,{sp,lr}^" :: "r"(&context->user_sp) : "memory");
#ifdef __ARM_PCS_VFP
    __asm__ volatile ("vmrs %0,fpscr" : "=r"(context->fpscr));
#endif
    context->launch = get_uspace_launch();
    context->native_task = ksched_context_id();
    context->disk_error = *fs_error_current();
    aspace_hw_switch(aspace_kernel_root());
}
void native_sched_restore(const NATIVE_SCHED_CONTEXT *context)
{
    native_sched_irq_disable();
    /* Exclusive monitors belong to the CPU, not the saved THREAD. A retry
     * may fail spuriously; inheriting a peer's reservation must never pass. */
    __asm__ volatile ("clrex" ::: "memory");
    run = context->pd;
    set_uspace_launch(context->launch);
    ksched_context_restore(context->native_task);
    *fs_error_current() = context->disk_error;
    aspace_hw_switch(context->root);
    kthread_load_user_pointer(ksched_exit_thread(run));
    __asm__ volatile ("ldmia %0,{sp,lr}^; nop" :: "r"(&context->user_sp) : "memory");
#ifdef __ARM_PCS_VFP
    __asm__ volatile ("vmsr fpscr,%0" :: "r"(context->fpscr));
#endif
    native_sched_irq_restore(context->flags);
}
#if CONF_WITH_EXIT_HANDOFF_TEST
static BOOL injected_exit_failure;
#endif

#if CONF_WITH_EXEC_REPLACE
BOOL proc_exec_stack_snapshot(void **owner, PADDR *physical)
{
    struct uspace_launch *launch = get_uspace_launch();
    if (!launch || launch->pd != run || launch->previous || !launch->stack_phys ||
        launch->exit_process || launch->fallback_observer ||
        aspace_hw_current() != kproc_user_root(run) ||
        !kstack_contains(launch->stack_phys, (uintptr_t)&launch)) return FALSE;
#if FPU_ALL_BYTES
    {
        ULONG fpexc;
        __asm__ volatile ("vmrs %0,fpexc" : "=r"(fpexc));
        if ((fpexc & 0xc0000000UL) != 0x40000000UL) return FALSE;
    }
#endif
    *owner = launch; *physical = launch->stack_phys;
    return TRUE;
}
void proc_exec_stack_take(void *owner, PADDR physical)
{
    void *actual = NULL;
    PADDR stack = 0;
    if (!proc_exec_stack_snapshot(&actual, &stack) || actual != owner || stack != physical)
        panic("exec handoff: launcher syscall ownership changed");
    ((struct uspace_launch *)owner)->stack_phys = 0;
}
#endif

/* Retain only canonical completion identity through refused exit handoff.
 * The active syscall stack remains owned by this existing launcher. */
BOOL proc_defer_observer(PD *pd, KPROC *observer)
{
    struct uspace_launch *launch = get_uspace_launch();
    if (!launch || launch->pd != pd || !launch->stack_phys) return FALSE;
    if (!observer || launch->exit_process || launch->fallback_observer)
        panic("duplicate fallback observer ownership");
    launch->fallback_observer = observer;
    return TRUE;
}

BOOL proc_defer_exit(PD *pd, UWORD *status, BOOL resident, ULONG resident_len)
{
    struct uspace_launch *launch = get_uspace_launch();
    KPROC *process;
    struct kthread *thread = NULL;
    BOOL final;
    if (!launch || launch->pd != pd || !launch->stack_phys || launch->exit_process)
        return FALSE;
    if ((uintptr_t)&process < (uintptr_t)pmem32_virt(launch->stack_phys) ||
        (uintptr_t)&process >= launch->stack_top)
        panic("exit preparation off child syscall stack");
    process = kproc_retain(pd);
    if (!process)
        return FALSE;
#if CONF_WITH_EXIT_HANDOFF_TEST
    if (!injected_exit_failure
        && !ksched_exit_thread(pd)
    ) {
        injected_exit_failure = TRUE;
        kproc_release(process);
        kcprintf("exit handoff: injected preparation rollback\n");
        return FALSE;
    }
#endif
    thread = ksched_exit_thread(pd);
    if (!kproc_prepare_thread_exit_handoff(process, thread, &final, status)) {
        kproc_release(process);
        return FALSE;
    }
    launch->exit_final = final;
    launch->exit_status = *status;
    launch->exit_resident = resident;
    launch->exit_resident_len = resident_len;
    launch->exit_process = process;
    return TRUE;
}

void gouser(void)
{
    PD *p = run;
    ASPACE_ROOT root = kproc_user_root(p);
    ULONG entry = (ULONG)kproc_user_entry(p);
    ULONG user_sp = (ULONG)kproc_user_stack(p);
    struct uspace_launch launch;
    ULONG launcher_status, launcher_pointer;
    uintptr_t kstack_top;
    PADDR kstack_phys;
    THREAD_STARTUP_DRAFT *startup = ksched_thread_startup(p);
    const THREAD_STARTUP32 *prepared = startup ? thread_startup_image(startup) : NULL;
#if CONF_WITH_EXEC_REPLACE
    BOOL program = thread_startup_program_entry(startup);
#endif
    THREAD_STARTUP_STACK syscall_owner = { 0, 0 };
    if (ksched_take_syscall_stack(p, &syscall_owner)) {
        kstack_phys = syscall_owner.physical;
        kstack_top = syscall_owner.top;
    } else
        kstack_phys = kproc_take_kernel_stack(p, &kstack_top);
#if CONF_WITH_EXEC_REPLACE
    /* Pexec(200): fresh stacks from the draft, ordinary entry from the record */
    if (program) prepared = NULL;
#endif
    if (prepared) { entry = prepared->entry; user_sp = prepared->sp; }

    if (!entry)                 /* no image: a basepage with its code in its TPA */
        entry = (ULONG)(uintptr_t)USERPTR_TO_PTR(p->p_tbase);
    if (!root || !kstack_phys || !user_sp)
        panic("process launched without an address space, stack or kernel stack\n");

    /*
     * Control never comes back through arm_enter_user(): the process leaves
     * for user mode, and what comes back is its own Pterm() (or a fault in
     * it), which unwinds to here by longjmp(), so that the Pexec() of the
     * launcher returns the exit code. xterm() restores `run`; deferred
     * finalization keeps the child mappings alive until this safe continuation.
     */
    launch.error = *fs_error_current();
    launch.previous = get_uspace_launch();
    launch.pd = p;
    launch.stack_phys = kstack_phys;
    launch.stack_top = kstack_top;
    launch.exit_process = NULL;
    launch.fallback_observer = NULL;
#if CONF_WITH_EXEC_REPLACE
    launch.relaunch = FALSE;
#endif
    set_uspace_launch(&launch);
    __asm__ volatile ("mrs %0,cpsr; mrc p15,0,%1,c13,c0,3"
                     : "=r"(launcher_status), "=r"(launcher_pointer));
#if CONF_WITH_EXEC_REPLACE
relaunch:
#endif
    if (setjmp(launch.resume) == 0) {
        aspace_hw_switch(root);
        kthread_load_user_pointer(ksched_exit_thread(p));
        /* the code of an ELF image was written through the data side (the loader reads the
         * file into the pages of the new space): publish it before the first fetch */
        aspace_hw_code_changed();
        if (prepared) {
            thread_startup_entering(startup);
#if CONF_WITH_SAVED_RETURN
            if (prepared->saved_return) arm_enter_saved_user(prepared->saved_return, (ULONG)kstack_top);
#endif
            arm_enter_prepared_user(prepared, (ULONG)kstack_top);
        }
#if CONF_WITH_EXEC_REPLACE
        if (program) thread_startup_entering(startup);
#endif
        arm_enter_user(entry, user_sp, kproc_standard_entry(p)?0:(ULONG)(uintptr_t)p,
                       (ULONG)kstack_top);
    }
#if CONF_WITH_EXEC_REPLACE
    if (launch.relaunch) {
        /* Pexec(200) of this PROCESS: back on the launcher's own stack, off
         * the replaced program's syscall stack. Commit, switch to the
         * committed root, retire the old one, and enter the new program
         * exactly like a freshly launched one. */
        launch.relaunch = FALSE;
        *fs_error_current() = launch.error;
        /* The commit reads the staging container's basepage, which only
         * the kernel root maps once the bundle dropped its loader borrows. */
        aspace_hw_switch(aspace_kernel_root());
        ksched_exec_relaunch_commit(p, &kstack_phys, &kstack_top);
        /* The PROCESS now runs on the new program's basepage. */
        p = run;
        launch.pd = p;
        launch.stack_phys = kstack_phys;
        launch.stack_top = kstack_top;
        root = kproc_user_root(p);
        entry = (ULONG)kproc_user_entry(p);
        user_sp = (ULONG)kproc_user_stack(p);
        prepared = NULL; startup = NULL; program = FALSE;
        if (!root || !entry || !user_sp)
            panic("exec relaunch without an address space, entry or stack\n");
        /* Retire on the kernel root: it maps the old basepage, TPA and
         * environment the disposal frees; the new root does not. */
        ksched_exec_relaunch_retire();
        aspace_hw_switch(root);
        goto relaunch;
    }
#endif
    set_uspace_launch(launch.previous);
    arch_set_user_thread_pointer(launcher_pointer);
    *fs_error_current() = launch.error;
    {
        ASPACE_ROOT launcher = kproc_user_root(run);

        aspace_hw_switch(launcher ? launcher : aspace_kernel_root());
    }
    /* longjmp restored the launcher's kernel SP. The child stack is now
     * unused and has exactly one owner: this suspended launcher. */
    if ((uintptr_t)&launch >= (uintptr_t)pmem32_virt(kstack_phys) &&
        (uintptr_t)&launch < kstack_top)
        panic("exit finalization on child syscall stack");
    if (launch.exit_process && !kproc_user_root(launch.pd))
        panic("exit handoff lost child mappings");
    kstack_free(kstack_phys);
    if (launch.fallback_observer) {
        kproc_publish_observers(launch.fallback_observer);
        kproc_release(launch.fallback_observer);
    }
    if (launch.exit_process) {
        KPROC *process = launch.exit_process;
        ksched_finish_exit(process, launch.pd, launch.exit_status, launch.exit_final);
        if (launch.exit_final)
            proc_finalize_exit(process, launch.exit_status,
                               launch.exit_resident, launch.exit_resident_len);
        run->p_dreg[0] = launch.exit_status;
        kproc_release(process);
    }
    __asm__ volatile ("msr cpsr_c, %0" :: "r" (launcher_status) : "memory", "cc");
}

#if CONF_WITH_EXEC_REPLACE
BOOL proc_exec_relaunch_ready(PD *pd)
{
    struct uspace_launch *launch = get_uspace_launch();
    return launch && launch->pd == pd && !launch->exit_process && !launch->relaunch;
}
void proc_exec_relaunch(PD *pd)
{
    struct uspace_launch *launch = get_uspace_launch();
    if (!proc_exec_relaunch_ready(pd)) panic("exec relaunch: no launch of this process");
    launch->relaunch = TRUE;
    longjmp(launch->resume, 1);
}
#endif

void termuser(void)
{
    /*
     * bdos/proc.c's xterm() already did `run = kproc_get_parent(p);
     * run->p_dreg[0] = rc;`: the exit code is where proc_go()'s caller reads it.
     */
    if (get_uspace_launch())
        longjmp(get_uspace_launch()->resume, 1);

    panic("process terminated with no launch to resume, rc=%ld\n", (long)run->p_dreg[0]);
}
