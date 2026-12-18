/*
 * uspace.c - GEMDOS process switching of processes in address spaces of their
 *            own (68040, 68060)
 *
 * The m68k counterpart of bdos/arch/arm/uspace.c
 * (doc/mmu-address-space.txt).  Pexec() waits in gouser() on the kernel stack
 * of the launcher, with a jmp_buf of its own; the new process runs on a kernel
 * stack and in an address space of its own, and when it ends -- by Pterm() or
 * by a fault -- termuser() returns to the launcher by longjmp(), which then
 * gets its own address space back.  The entry of a call (uspaceasm.S) keeps
 * what the caller had in a frame on the kernel stack of the process, so a
 * launcher suspended in Pexec() keeps its frame while its child makes calls.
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
#include "ssystem.h"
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
#include "arch/m68k/irqframe.h"
#include "interrupt_restart.h"
#include "thread_startup32.h"
#if CONF_WITH_EXEC_REPLACE
#include "exec_handoff.h"
#endif
#include "string.h"
#include "fs.h"
#include "uaccess.h"
#include "usertrap.h"
#include "cdis.h"
#include "cdis_service.h"
#include "cuis.h"
#if CONF_WITH_CUIS
#include "../../../aes/cuis.h"
#endif
#include "psetunimpl.h"
#include "native_fd_abi.h"
#include "hosted_runtime.h"
#include "job_control.h"
#include "../../../lib/pt-libc/include/mint/dreadents.h"
#include "fpoll_abi.h"
#include "unix_socket_abi.h"
#include "arch/m68k/userentry.h"
#include "syscall_return.h"
#include "ksignal_return.h"
#include "threadcalls.h"
#include "../../user_callback.h"
extern LONG mcpu;
#if CONF_WITH_SAVED_RETURN
extern void m68k_enter_saved_user(const void *, ULONG) NORETURN;
extern LONG m68k_fpu_save_complete(void *);
extern void m68k_fpu_restore_complete(const void *);
#endif

void gouser(void);
void termuser(void) NORETURN;

/* the FPU state of a process (uspaceasm.S): the FSAVE frame (the longest, of
 * the 68881/2, is 216 bytes), fpcr/fpsr/fpiar, fp0-fp7 */
extern void m68k_fpu_save(struct fpuctx *ctx);
extern void m68k_fpu_restore(const struct fpuctx *ctx);
extern LONG fputype;                            /* 0: no FPU (bios/bios.c) */

#define SUPER       0x20
#define ARG_WORDS   13                  /* fn, and the most a call takes: Mmap(), 6 longs */
#define M68K_MAX_INSN_BYTES 22          /* includes brief/full extension words */

/*
 * Copies the words the caller put on its stack for a call into pw, as many
 * as are readable: what is not (a call with no arguments at the top of the
 * stack) reads as 0, so that the kernel never touches an unmapped address.
 * Returns the number of readable words.
 */
int user_stack_words(ULONG usp, WORD *pw, int n)
{
    int k;

    for (k = 0; k < n; k++)
        pw[k] = 0;
    if (usp & 1)
        return 0;
    for (k = n; k > 0; k--)
        if (user_buf_check((long)usp, 2L * k, FALSE) == E_OK)
            break;
    for (n = 0; n < k; n++)
        pw[n] = ((volatile WORD *)usp)[n];
    return k;
}

/*
 * The call of a process: the words on its stack, the way the trap takes them.
 * osif() checks every pointer against the pages of the caller.  Super() is the
 * one call that is not GEMDOS's: a process stays in user mode (Super(1) says
 * so).
 */
static WORD gemdos_call(SYSCALL_M68K_FRAME *f)
{
    WORD pw[ARG_WORDS];
    int words;
    int required = 1;
#if CONF_WITH_IRQ_RESTART
    /* This entry's real TRAP frame follows its saved USP/GPR prefix. This is
     * observation only, never an IRQ-frame or saved-return layout conversion. */
    if (!(f->sr & 0x2000)) interrupt_restart_user_entry();
#endif

    words = user_stack_words(f->usp, pw, ARG_WORDS);
    if (!words) {
        f->d[0] = (ULONG)ERANGE;
        return 0;
    }
    switch (pw[0]) {
    case SUPER: required = 3; break;
#define FILE_WORDS(op, legacy, shape, words) case op: required = words; break;
        GEMDOS_NATIVE_FILE_OPS(FILE_WORDS)
#undef FILE_WORDS
    case GEMDOS_FPIPE32:
    case GEMDOS_PSETTHREADPTR:
    case GEMDOS_PGETTHREADPTR: required = 3; break;
    case GEMDOS_FREADLINK:
    case GEMDOS_FSTAT64: required = 6; break;
    case GEMDOS_FFSTAT64:
    case GEMDOS_PJOBCONTROL:
    case GEMDOS_TCLOCK_GETTIME64: required = 4; break;
    case GEMDOS_PSETPGRP: required = 3; break;
    case GEMDOS_FLINK:
    case GEMDOS_FSYMLINK:
    case GEMDOS_FFSTAT64_32:
    case GEMDOS_TGETTIMEOFDAY:
    case GEMDOS_TSETTIMEOFDAY:
    case GEMDOS_PWAKEWORD: required = 5; break;
    case GEMDOS_PWAITWORD: required = 8; break;
    case GEMDOS_DREADENTS: required = 9; break;
    case GEMDOS_FPOLL: required = 7; break;
    case GEMDOS_FSELECT: required = 8; break;
#if CONF_WITH_SIGNALS
    case GEMDOS_TALARM:
    case GEMDOS_TMALARM: required = 3; break;
    case GEMDOS_TSETITIMER: required = 10; break;
#endif
    }
    if (pw[0] >= GEMDOS_FSOCKET32 && pw[0] <= GEMDOS_FSHUTDOWN32)
        required = 1 + 2 * gemdos_socket_arg_count(pw[0] - GEMDOS_FSOCKET32 + GEMDOS_FSOCKET);
    if (pw[0] >= GEMDOS_FSOCKET && pw[0] <= GEMDOS_FSHUTDOWN)
        required = 1 + 2 * gemdos_socket_arg_count(pw[0]) - (pw[0] >= GEMDOS_FACCEPT);
    if (words < required) {
        f->d[0] = (ULONG)EIMBA;
        return pw[0];
    }
#if CONF_WITH_USER_CALLBACKS
    kproc_record_rsp(run,f->usp);
    if (!user_callback_syscall_allowed((1ULL << 32) | (UWORD)pw[0],
            pw[0] == GEMDOS_PINFO ? (UWORD)pw[1] :
            ((ULONG)(UWORD)pw[1] << 16) | (UWORD)pw[2])) {
        f->d[0] = EACCDN;
        return pw[0];
    }
#endif
#if CONF_WITH_SAVED_RETURN
    if (
#if CONF_WITH_FORK_RETURN_TEST
        (pw[0] == 0x190 && !pw[1] && !pw[2] && (UWORD)pw[3] == 0x895f) ||
#endif
#if CONF_WITH_FORK
        pw[0] == GEMDOS_PFORK || pw[0] == GEMDOS_PVFORK ||
#endif
        FALSE) {
        SYSCALL_RETURN saved;
        /* Only a hardware TRAP #1 format-0 frame, not an abbreviated uframe.
         * QEMU040 idle/null FPU state is the first admitted model. */
        if (mcpu != 40) { f->d[0] = EINVFN; return pw[0]; }
        memset(&saved, 0, sizeof(saved));
        memcpy(&saved.user.frame, f, sizeof(saved.user.frame));
        if (saved.user.frame.format != 0x84 || (saved.user.frame.sr & 0x2000)) {
            f->d[0] = EINVFN; return pw[0];
        }
        if (fputype) {
            if (m68k_fpu_save_complete(saved.user.fpu) != E_OK) {
                f->d[0] = EINVFN; return pw[0];
            }
            m68k_fpu_restore_complete(saved.user.fpu);
            if ((saved.user.fpu[0] && saved.user.fpu[0] != 0x40 && saved.user.fpu[0] != 0x41) ||
                saved.user.fpu[1]) { f->d[0] = EINVFN; return pw[0]; }
        }
        saved.mappings.entry = saved.user.frame.pc;
        saved.mappings.thread_pointer = kthread_user_pointer(ksched_exit_thread(run));
        /* The checked resident window is the least the continuation needs:
         * the 16 bytes ending exactly after the trap's argument words (the
         * function word for Pfork/Pvfork, five words for the Pclone probe),
         * so a shallow caller or one near its lower stack limit forks too. */
        {
            ULONG end = f->usp + (pw[0] == 0x190 ? 10 : 2);
            if (end < 16) { f->d[0] = EINVFN; return pw[0]; }
            saved.mappings.stack_base = end - 16;
            saved.mappings.stack_size = 16;
        }
#if CONF_WITH_FORK
        if (pw[0] != 0x190) {
            f->d[0] = proc_clone_fork(&saved, pw[0] == GEMDOS_PVFORK);
            return pw[0];
        }
#endif
#if CONF_WITH_FORK_RETURN_TEST
        f->d[0] = proc_clone_return_probe(&saved, (UWORD)pw[4]);
#endif
        return pw[0];
    }
#endif
    if (pw[0] == GEMDOS_PSETUNIMPL) {
        ULONG args[2];
        /* user_stack_words zero-fills unreadable trailing words. Registration
         * needs both LONGs in full, in particular an explicit NULL to remove. */
        LONG error = kproc_copy_from_user_checked(args, f->usp + 2, sizeof(args));
        f->d[0] = error ? error : kproc_set_unimpl(args[0], args[1]);
    } else if (pw[0] == SUPER) {
        LONG arg = ((LONG)(UWORD)pw[1] << 16) | (UWORD)pw[2];

        if (!m68k_virtual_super_trap(f, 1))
            f->d[0] = (ULONG)(arg == 1 ? 0L : EACCDN);
    } else {
        BOOL missing = FALSE;
        LONG result;

        if (pw[0] == GEMDOS_SSYSTEM) {
            UWORD mode = (UWORD)pw[1];

            if (mode == (UWORD)S_INQUIRE)
                mode = (UWORD)pw[3];
            if ((mode == S_GETCOOKIE || mode == S_SETCOOKIE || mode == S_DELCOOKIE) &&
                m68k_virtual_super_trap(f, 1))
                return pw[0];
        }
        result = m68k_osif(pw, &missing);
        if (missing)
            m68k_trap_miss(f, 1, result);
        else
            f->d[0] = result;
    }
    return pw[0];
}

#if CONF_WITH_SIGNALS
BOOL ksignal_backend_ready(void)
{
    /* The complete FSAVE backend presently admits the 68040 idle/null formats. */
    return mcpu == 40;
}

static void signal_syscall_return(SYSCALL_M68K_FRAME *frame, BOOL returning)
{
    SYSCALL_USER_IMAGE image;
    VADDR handler, stack, bridge;
    ULONG signal;

    if (!ksignal_backend_ready() || (frame->format != 0x84 && frame->format != 0xb4) ||
        (frame->sr & 0x2000))
        return;
    if (returning && frame->d[0] == E_OK && ksignal_restore(frame->pc, &image)) {
        memcpy(frame, &image.frame, sizeof(*frame));
        if (fputype)
            m68k_fpu_restore_complete(image.fpu);
    }
    ksched_job_checkpoint();
    if (!ksignal_pending(ksched_exit_thread(run)))
        return;
    memcpy(&image.frame, frame, sizeof(*frame));
    if (fputype) {
        if (m68k_fpu_save_complete(image.fpu) != E_OK)
            return;
        m68k_fpu_restore_complete(image.fpu);
    } else {
        memset(image.fpu, 0, sizeof(image.fpu));
    }
    if (ksignal_deliver(&image, &handler, &stack, &bridge, &signal)) {
        frame->pc = handler;
        frame->usp = stack;
        frame->sr &= ~0xc000;
    }
}
#endif

/* Prepare the user return slot before changing USP or the PC consumed by
 * RTE. On a failure leave the hardware frame and all registers intact. */
static LONG deliver_unimpl(SYSCALL_M68K_FRAME *f, UWORD trap_class, ULONG continuation,
                           UWORD instruction)
{
    KPROC_USER_COPY slot = { 0 };
    VADDR handler, stack;
    ULONG reserved_end;
    LONG error;
    UWORD current;

    if (!kproc_unimpl_handler(trap_class))
        return EINVFN;
    if ((f->usp & 1) || f->usp < sizeof(continuation) || (continuation & 1) ||
        continuation < 2 || continuation >= USER_VA_LIMIT)
        return EIMBA;
    stack = f->usp - sizeof(continuation);
    reserved_end = continuation +
        (trap_class >= PTOS_LINE_F_FIRST && trap_class <= PTOS_LINE_F_LAST ? M68K_MAX_INSN_BYTES : 2);
    /* A legacy writable code page can coincide with the proposed stack.
     * Leave room for all native extension words and the next instruction
     * word for Line-F, whose length is intentionally decoded in userspace. */
    if (stack < reserved_end && f->usp > continuation - 2)
        return EIMBA;
    error = kproc_user_copy_begin(&slot, stack, sizeof(continuation), TRUE);
    if (error)
        return error;
    /* Preparing the stack can fault in backing. Resolve the current binding
     * after that work, then copy and commit without a scheduling point. */
    handler = kproc_unimpl_handler(trap_class);
    if (!handler) {
        error = EINVFN;
    } else if ((handler >= stack && handler < f->usp) ||
               !kproc_validate_user_exec(handler) ||
               !kproc_validate_user_exec(continuation - 2) ||
               !kproc_validate_user_exec(continuation) ||
               !kproc_copy_from_user_resident(&current, continuation - 2, sizeof(current)) ||
               current != instruction ||
               !kproc_user_copy_write(&slot, &continuation)) {
        error = EIMBA;
    } else {
        f->usp = stack;
        f->pc = handler;
    }
    kproc_user_copy_end(&slot);
    return error;
}

void m68k_trap_miss(SYSCALL_M68K_FRAME *f, UWORD trap, LONG ordinary)
{
    LONG error = deliver_unimpl(f, trap, f->pc, 0x4e40 + trap);

    if (error)
        f->d[0] = error == EINVFN ? ordinary : error;
}

BOOL m68k_virtual_super_trap(SYSCALL_M68K_FRAME *f, UWORD trap)
{
    LONG error = deliver_unimpl(f, PTOS_TRAP_VIRTUAL_SUPER, f->pc, 0x4e40 + trap);
    if (error == EINVFN)
        return FALSE;
    if (error)
        f->d[0] = error;
    return TRUE;
}

static BOOL user_instruction_word(ULONG pc, UWORD *instruction)
{
    return !(pc & 1) && kproc_validate_user_exec(pc) &&
           kproc_copy_from_user_checked(instruction, pc, sizeof(*instruction)) == E_OK &&
           kproc_validate_user_exec(pc);
}

/* Restrict Line-F delivery to precise format-0 faults that need no CPU or
 * coprocessor restart state. Exclude PMMU/cache operations and coprocessor
 * save/restore even where emulators report them through vector 11. */
static BOOL user_line_f(UWORD instruction)
{
    UWORD id = (instruction >> 9) & 7;
    UWORD operation = (instruction >> 6) & 7;

    if (operation == 4 || operation == 5)       /* cpSAVE / cpRESTORE */
        return FALSE;
    if (mcpu == 30)
        return id >= 2 || (id == 1 && !fputype);
    if (mcpu == 60 && instruction == 0xf800)   /* privileged LPSTOP */
        return FALSE;
    return (mcpu == 40 || mcpu == 60) && id >= 4;
}

BOOL m68k_user_trap(SYSCALL_M68K_FRAME *f)
{
    UWORD vector = f->format;
    UWORD instruction, trap;

    /* A-line on 030/040/060 stacks the faulting PC in a format-0 frame.
     * For F-line, e.g. 040/060 FPU emulation can have format 2 or 4
     * with different PC and coprocessor state. Leave those frames alone. */
    if ((f->sr & 0x2000) || (vector & 0xf003))
        return FALSE;
#if CONF_WITH_USER_CALLBACKS
    if (user_callback_active() && vector != 0x84 &&
        !(vector == 0x88 && f->d[0] == USER_CALLBACK_M68K_SELECTOR)) {
        if (vector < 0x80) return FALSE;
        f->d[0] = EACCDN;
        return TRUE;
    }
#endif
    if (vector == 0x28 || vector == 0x2c) {
        UWORD line = vector == 0x28 ? 0xa000 : 0xf000;

        if (!user_instruction_word(f->pc, &instruction) ||
            (instruction & 0xf000) != line ||
            (line == 0xf000 && !user_line_f(instruction)))
            return FALSE;
        return deliver_unimpl(f, instruction >> 8, f->pc + 2, instruction) == E_OK;
    }

    if (vector < 0x80 || vector > 0xbc)
        return FALSE;
    trap = vector / 4 - 32;
    if (trap == 13 || trap == 14) {
        m68k_user_biosxbios(f, trap);
#if CONF_WITH_SIGNALS
        if (trap == 13)
            signal_syscall_return(f, FALSE);
#endif
    } else if (trap == 1) {
        WORD fn = gemdos_call(f);
#if CONF_WITH_USER_CALLBACKS
        user_callback_return_work(f->usp);
        if (user_callback_active()) return TRUE;
#endif
#if CONF_WITH_SIGNALS
        signal_syscall_return(f, fn == GEMDOS_PSIGRETURN);
#else
        UNUSED(fn);
#endif
    } else if (trap == 2 && f->d[0] == CDIS_M68K_SELECTOR) {
        f->d[0] = cdis_service(f->d[1], f->d[2], f->d[3], f->d[4]);
    } else if (trap == 2 && f->d[0] == CUIS_M68K_SELECTOR) {
#if CONF_WITH_CUIS
        f->d[0] = cuis_user_service(f->d[1], f->d[2]);
#else
        f->d[0] = EINVFN;
#endif
    } else if (trap == 2 && f->d[0] == USER_CALLBACK_M68K_SELECTOR) {
#if CONF_WITH_USER_CALLBACKS
        kproc_record_rsp(run,f->usp);
        if (!user_callback_syscall_allowed(((UQUAD)USER_CALLBACK_CLASS << 32) | f->d[1], f->d[2]))
            f->d[0] = EACCDN;
        else
            f->d[0] = user_callback_service(f->d[1],f->d[2],f->d[3],f->d[4],f->pc);
#else
        f->d[0] = EINVFN;
#endif
    } else if (trap == 2) {
        /* Preserve the ordinary refusal without fetching an instruction
         * when there is no binding. Delivery checks the actual TRAP word. */
        m68k_trap_miss(f, trap, -1);
    } else {
        return deliver_unimpl(f, trap, f->pc, 0x4e40 + trap) == E_OK;
    }
    return TRUE;
}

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
BOOL m68k_process_irq_stack(PD *pd, uintptr_t *base, uintptr_t *top)
{
    struct uspace_launch *launch=get_uspace_launch();
    if (!launch || launch->pd!=pd || !launch->stack_phys || launch->exit_process) return FALSE;
    *base=(uintptr_t)pmem32_virt(launch->stack_phys); *top=launch->stack_top;
    return TRUE;
}
/* IRQ exclusion covers the serialized cooperative handoff, not execution.
 * User registers stay in the suspended trap frame on this context's stack.
 * Never publish another task until its continuation and resource owners exist. */
void native_sched_save(NATIVE_SCHED_CONTEXT *context)
{
    context->flags = native_sched_irq_save();
    ksched_verify_switch_boundary();
    context->pd = run;
    context->root = aspace_hw_current();
    __asm__ volatile ("move.l %%usp,%0" : "=a"(context->user_sp));
    context->launch = get_uspace_launch();
    context->native_task = ksched_context_id();
    context->disk_error = *fs_error_current();
    if (fputype) m68k_fpu_save(&context->fpu);
    aspace_hw_switch(aspace_kernel_root());
}
void native_sched_restore(const NATIVE_SCHED_CONTEXT *context)
{
    native_sched_irq_disable();
    run = context->pd;
    set_uspace_launch(context->launch);
    ksched_context_restore(context->native_task);
    *fs_error_current() = context->disk_error;
    aspace_hw_switch(context->root);
    __asm__ volatile ("move.l %0,%%usp" :: "a"(context->user_sp) : "memory");
    if (fputype) m68k_fpu_restore(&context->fpu);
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
    /* Restrict the first transport proof to the already verified 040 backend. */
    {
        extern LONG mcpu;
        if (mcpu != 40) return FALSE;
    }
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
    struct fpuctx fpu;
    ULONG launcher_status;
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
    /* A prepared THREAD starts at its validated entry, even 0: shared-VM
     * 4/104 (#1018) may start a null p_tbase, which faults in the child.
     * Never re-read p_tbase for it here: the basepage is in memory the
     * caller shares, so a new value would skip the checks, odd included. */
    if (prepared) { entry = prepared->entry; user_sp = prepared->sp; }
    else
    if (!entry)                 /* no image: a basepage with its code in its TPA */
        entry = (ULONG)(uintptr_t)USERPTR_TO_PTR(p->p_tbase);
    if (!root || !kstack_phys || !user_sp)
        panic("process launched without an address space, stack or kernel stack\n");

    /*
     * Control never comes back through m68k_enter_user(): the process leaves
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
    /* the FPU of the launcher is what the child will not see, and what the
     * launcher gets back when it ends */
    if (fputype)
        m68k_fpu_save(&fpu);
    __asm__ volatile ("move.w %%sr,%0" : "=d" (launcher_status));
#if CONF_WITH_EXEC_REPLACE
relaunch:
#endif
    if (setjmp(launch.resume) == 0) {
        ULONG initial[2];
        M68K_USER_ENTRY initial_entry;

        aspace_hw_switch(root);
        /* the code of an ELF image was written through the data side (the loader reads
         * the file into the pages of the new space): publish it before the first fetch */
        aspace_hw_code_changed();
        /* what a program finds on its stack: a return address, and the basepage.
         * Written through the kernel's copy, which backs the page of a lazy stack
         * (a store from here would be a fault of the kernel) */
        if (
            !prepared &&
            !kproc_standard_entry(p)) {
            user_sp -= 8;
            initial[0] = 0;
            initial[1] = (ULONG)(uintptr_t)p;
            if (!kproc_copy_to_user(user_sp, initial, sizeof(initial)))
                panic("cannot write the first words of the stack of a process\n");
        }       /* (a standard entry has the initial stack of the ELF ABI, built by the kernel) */
        initial_entry.entry = entry;
        initial_entry.user_sp = user_sp;
        initial_entry.kstack_top = (ULONG)kstack_top;
        initial_entry.argument = 0;
        if (prepared && !(prepared->flags & THREAD_STARTUP_PRG_ENTRY))
            initial_entry.argument = prepared->argument;
        if (prepared) thread_startup_entering(startup);
#if CONF_WITH_SAVED_RETURN
        if (prepared && prepared->saved_return) m68k_enter_saved_user(prepared->saved_return, (ULONG)kstack_top);
#endif
#if CONF_WITH_EXEC_REPLACE
        if (program) thread_startup_entering(startup);
#endif
        m68k_enter_user(&initial_entry);
    }
#if CONF_WITH_EXEC_REPLACE
    if (launch.relaunch) {
        /* Pexec(200) of this PROCESS: back on the launcher's own stack, off
         * the replaced program's syscall stack. Commit, switch to the
         * committed root, retire the old one, and enter the new program
         * exactly like a freshly launched one. */
        launch.relaunch = FALSE;
        *fs_error_current() = launch.error;
        /* Like a fresh launch, the new program starts with the launcher's
         * FPU state, not the replaced program's. */
        if (fputype)
            m68k_fpu_restore(&fpu);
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
        if (!entry)     /* a classic PRG: its code in its TPA, read while the kernel root is active */
            entry = (ULONG)(uintptr_t)USERPTR_TO_PTR(p->p_tbase);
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
    if (fputype)
        m68k_fpu_restore(&fpu);
    __asm__ volatile ("move.w %0,%%sr" :: "d" (launcher_status) : "memory", "cc");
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
