#ifndef KSIGNAL_H
#define KSIGNAL_H

#include "mintsignal.h"

#if CONF_WITH_SIGNALS
#include "syscall_return.h"

struct kproc;

typedef struct {
    ULONG handler, mask;
    UWORD flags;
} KSIGNAL_ACTION;

typedef struct {
    KSIGNAL_ACTION actions[MINT_NSIG];
    ULONG pending;
} KSIGNAL_PROCESS;

struct ksignal_frame;
typedef struct {
    struct ksignal_frame *frame;
    ULONG mask, pending, suspend_mask;
    UWORD depth;
    BOOL suspended;
} KSIGNAL_THREAD;

KSIGNAL_PROCESS *kproc_signals(struct kproc *process);
KSIGNAL_THREAD *kthread_signals(struct kthread *thread);
LONG kproc_signal_pid(WORD pid, WORD signal);
BOOL kproc_signal_exit(struct kproc *process, WORD signal);
BOOL kproc_signal_killed(const struct kproc *process);
void kproc_signal_clear(struct kproc *process, WORD signal);
BOOL ksignal_backend_ready(void);
LONG ksignal_call(WORD fn, UQUAD arg1, UQUAD arg2, UQUAD arg3);
void ksignal_pipe(void);
BOOL ksignal_pending(struct kthread *thread);
BOOL ksignal_claim_interrupt(struct kthread *thread);
BOOL ksignal_fatal_unmasked(struct kthread *thread, WORD signal);
void ksignal_post_process(struct kproc *process, WORD signal);
void ksignal_discard(KSIGNAL_THREAD *state);
LONG ksignal_clone_return(struct kthread *parent, struct kthread *child);
void ksignal_exec(KSIGNAL_PROCESS *state);

/* At an outer user return, with an authenticated free-standing register
 * image and after syscall cleanup. Return TRUE to enter the handler. */
BOOL ksignal_deliver(const SYSCALL_USER_IMAGE *image,
                     VADDR *handler, VADDR *stack, VADDR *bridge, ULONG *signal);
/* Kernel-owned restoration is restricted to the immutable trampoline.
 * Psigreturn from C longjmp instead unwinds the signal state in place. */
BOOL ksignal_restore(VADDR pc, SYSCALL_USER_IMAGE *image);
#endif
#endif
