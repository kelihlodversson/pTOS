#ifndef KSIGNAL_H
#define KSIGNAL_H

#include "mintsignal.h"

#if CONF_WITH_SIGNALS
#include "portab.h"

struct kproc;
struct kthread;

typedef struct {
    ULONG handler, mask;
    UWORD flags;
} KSIGNAL_ACTION;

typedef struct ksignal_timer {
    struct ksignal_timer *next;
    struct kproc *process;  /* borrowed while linked, cleared before retirement */
    UQUAD deadline;
    LONG interval_ms;
} KSIGNAL_TIMER;

typedef struct {
    KSIGNAL_ACTION *actions; /* allocated only for nontrivial actions */
    ULONG pending, ignored;
    KSIGNAL_TIMER alarm, itimer;
} KSIGNAL_PROCESS;

struct ksignal_frame;
typedef struct {
    struct ksignal_frame *frame;
    ULONG mask, pending, suspend_mask;
    UBYTE depth;
    UBYTE suspended;
} KSIGNAL_THREAD;

KSIGNAL_PROCESS *kproc_signals(struct kproc *process);
KSIGNAL_THREAD *kthread_signals(struct kthread *thread);
LONG kproc_signal_pid(WORD pid, WORD signal);
/* Caller holds KOWNER_PROCESS and supplies a validated signal number. */
LONG kproc_signal_process_owned(struct kproc *process, WORD signal);
BOOL kproc_signal_exit(struct kproc *process, WORD signal);
BOOL kproc_signal_killed(const struct kproc *process);
void kproc_signal_clear(struct kproc *process, WORD signal);
BOOL ksignal_backend_ready(void);
LONG ksignal_call(WORD fn, UQUAD arg1, UQUAD arg2, UQUAD arg3);
LONG ksignal_setitimer(WORD which, UQUAD interval, UQUAD value,
                       UQUAD old_interval, UQUAD old_value);
void ksignal_timer_tick(UQUAD now);
void ksignal_cancel_timers(KSIGNAL_PROCESS *state);
void ksignal_pipe(void);
BOOL ksignal_pending(struct kthread *thread);
BOOL ksignal_claim_interrupt(struct kthread *thread);
BOOL ksignal_fatal_unmasked(struct kthread *thread, WORD signal);
void ksignal_post_process(struct kproc *process, WORD signal);
void ksignal_child_change(struct kproc *process);
void ksignal_clear_job_stops(struct kproc *process);
BOOL ksignal_background_allowed(struct kthread *thread, WORD signal);
void ksignal_discard(KSIGNAL_THREAD *state);
LONG ksignal_clone_return(struct kthread *parent, struct kthread *child);
LONG ksignal_clone_actions(KSIGNAL_PROCESS *destination, const KSIGNAL_PROCESS *source);
void ksignal_exec(KSIGNAL_PROCESS *state);

#endif
#endif
