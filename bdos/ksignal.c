/* MiNT signal dispositions belong to a PROCESS; a mask and its return
 * images belong to the executing THREAD. User stack records are advisory. */
#include "emutos.h"
#include "ksignal_return.h"
#include "kproc.h"
#include "kthread.h"
#include "kaspace.h"
#include "kheap.h"
#include "kowner.h"
#include "ksched.h"
#include "fpoll_kernel.h"
#include "procmem.h"
#include "fs.h"
#include "proc.h"
#include "thread_return.h"
#include "gemerror.h"
#include "string.h"

extern PD *run;

#define SIG_BIT(n) (1UL << (n))
#define SIG_UNMASKABLE (1UL | SIG_BIT(MINT_SIGKILL) | SIG_BIT(MINT_SIGSTOP))
#define SIG_FLAGS (MINT_SA_NOCLDSTOP | MINT_SA_NODEFER | MINT_SA_RESETHAND)
#define SIG_MAX_DEPTH 8
#define ALARM_TICK_MS 5

struct ksignal_frame {
    struct ksignal_frame *previous;
    THREAD_RETURN_BRIDGE *bridge;
    KASPACE *space;        /* held by bridge until disposal */
    UQUAD generation;
    ULONG mask;
    SYSCALL_USER_IMAGE image;
};

static KTHREAD *signal_current(void)
{
    KTHREAD *thread = ksched_exit_thread(run);
    KASPACE *space = kthread_aspace(thread);

    if (!space || !ksignal_backend_ready() ||
        kproc_active_space(kthread_process(thread)) != space ||
        !aspace_is_current(kaspace_backend(space)))
        return NULL;
    return thread;
}

static KSIGNAL_ACTION get_action(const KSIGNAL_PROCESS *state, WORD signal)
{
    KSIGNAL_ACTION action = {0};

    if (state->actions)
        action = state->actions[signal];
    if (state->ignored & SIG_BIT(signal))
        action.handler = MINT_SIG_IGN;
    return action;
}

static BOOL ignored(const KSIGNAL_ACTION *action, WORD signal)
{
    return action->handler == MINT_SIG_IGN ||
        (action->handler == MINT_SIG_DFL && (signal == MINT_SIGCHLD ||
         signal == MINT_SIGWINCH || signal == MINT_SIGFPE || signal == MINT_SIGCONT));
}

BOOL ksignal_pending(KTHREAD *thread)
{
    KSIGNAL_THREAD *state;
    KSIGNAL_PROCESS *process;

    if (!thread)
        return FALSE;
    state = kthread_signals(thread);
    process = kproc_signals(kthread_process(thread));
    return ((state->pending | process->pending) & ~state->mask) != 0;
}

BOOL ksignal_claim_interrupt(KTHREAD *thread)
{
    KSIGNAL_THREAD *state = kthread_signals(thread);
    KSIGNAL_PROCESS *process = kproc_signals(kthread_process(thread));
    KOWNER_GUARD guard;
    ULONG bits;
    BOOL pending;

    kowner_enter(&guard, KOWNER_PROCESS);
    if (!(state->pending & ~state->mask)) {
        bits = process->pending & ~state->mask;
        if (bits) {
            ULONG selected = bits & (0UL - bits);
            process->pending &= ~selected;
            state->pending |= selected;
        }
    }
    pending = (state->pending & ~state->mask) != 0;
    kowner_leave(&guard);
    return pending;
}

BOOL ksignal_fatal_unmasked(KTHREAD *thread, WORD signal)
{
    KSIGNAL_ACTION action = get_action(kproc_signals(kthread_process(thread)), signal);
    return action.handler == MINT_SIG_DFL && !ignored(&action, signal) &&
           !(kthread_signals(thread)->mask & SIG_BIT(signal));
}

/* Producers and the scheduler share the uniprocessor PROCESS owner guard. */
void ksignal_post_process(KPROC *process, WORD signal)
{
    KSIGNAL_PROCESS *state = kproc_signals(process);
    KSIGNAL_ACTION action = get_action(state, signal);

    if (signal && !ignored(&action, signal)) {
        state->pending |= SIG_BIT(signal);
        ksched_irq_notify();
    }
}

/* The monotonic tick and timer queue have one CPU owner. Mutations exclude
 * local IRQs. The queue borrows the PROCESS records until their teardown. */
static KSIGNAL_TIMER *alarm_queue;

static UQUAD alarm_ticks(UQUAD ms)
{
    return (ms + ALARM_TICK_MS - 1) / ALARM_TICK_MS;
}

static void alarm_insert(KSIGNAL_TIMER *timer)
{
    KSIGNAL_TIMER **link = &alarm_queue;

    while (*link && (*link)->deadline <= timer->deadline)
        link = &(*link)->next;
    timer->next = *link;
    *link = timer;
}

static void alarm_remove(KSIGNAL_TIMER *timer)
{
    KSIGNAL_TIMER **link = &alarm_queue;

    if (!timer->process)
        return;
    while (*link != timer)
        link = &(*link)->next;
    *link = timer->next;
    timer->next = NULL;
    timer->process = NULL;
}

static void alarm_arm(KSIGNAL_TIMER *timer, KPROC *process, UQUAD now, UQUAD ms)
{
    alarm_remove(timer);
    if (ms) {
        timer->process = process;
        /* Discard the partial tick during which the timer was armed. */
        timer->deadline = now + 1 + alarm_ticks(ms);
        alarm_insert(timer);
    }
}

static KSIGNAL_TIMER *alarm_merge(KSIGNAL_TIMER *left, KSIGNAL_TIMER *right)
{
    KSIGNAL_TIMER *head, **tail = &head;

    while (left && right) {
        KSIGNAL_TIMER **first = left->deadline <= right->deadline ? &left : &right;
        *tail = *first;
        *first = (*first)->next;
        tail = &(*tail)->next;
    }
    *tail = left ? left : right;
    return head;
}

/* Sort only the rearmed timers using adjacent runs of doubling length. */
static KSIGNAL_TIMER *alarm_sort(KSIGNAL_TIMER *batch)
{
    KSIGNAL_TIMER *runs[sizeof(ULONG) * 8] = {0};
    unsigned slot;

    if (!batch->next)
        return batch;
    while (batch) {
        KSIGNAL_TIMER *run = batch;

        batch = batch->next;
        run->next = NULL;
        for (slot = 0; runs[slot]; slot++) {
            run = alarm_merge(runs[slot], run);
            runs[slot] = NULL;
        }
        runs[slot] = run;
    }
    for (slot = 0; slot < ARRAY_SIZE(runs); slot++)
        batch = alarm_merge(runs[slot], batch);
    return batch;
}

void ksignal_timer_tick(UQUAD now)
{
    if (alarm_queue && alarm_queue->deadline <= now) {
        KOWNER_GUARD guard;
        KSIGNAL_TIMER *rearm = NULL;

        kowner_enter(&guard, KOWNER_PROCESS);
        while (alarm_queue && alarm_queue->deadline <= now) {
            KSIGNAL_TIMER *timer = alarm_queue;
            KPROC *process = timer->process;

            alarm_queue = timer->next;
            if (timer->interval_ms) {
                timer->deadline = now + alarm_ticks(timer->interval_ms);
                timer->next = rearm;
                rearm = timer;
            } else {
                timer->next = NULL;
                timer->process = NULL;
            }
            kproc_signal_process_owned(process, MINT_SIGALRM);
        }
        if (rearm)
            alarm_queue = alarm_merge(alarm_queue, alarm_sort(rearm));
        kowner_leave(&guard);
    }
}

void ksignal_cancel_timers(KSIGNAL_PROCESS *state)
{
    uintptr_t irq = kowner_irq_save();
    alarm_remove(&state->alarm);
    alarm_remove(&state->itimer);
    kowner_irq_restore(irq);
}

static LONG alarm_remaining(const KSIGNAL_TIMER *timer, UQUAD now, ULONG unit_ms)
{
    UQUAD remaining;

    if (!timer->process || timer->deadline <= now)
        return 0;
    remaining = ((timer->deadline - now) * ALARM_TICK_MS + unit_ms - 1) / unit_ms;
    return remaining > INT32_MAX ? INT32_MAX : (LONG)remaining;
}

static LONG signal_alarm(KPROC *process, LONG duration, ULONG unit_ms)
{
    KSIGNAL_TIMER *timer = &kproc_signals(process)->alarm;
    uintptr_t irq = kowner_irq_save();
    UQUAD now = fpoll_now();
    LONG previous = alarm_remaining(timer, now, unit_ms);

    if (duration >= 0)
        alarm_arm(timer, process, now, (UQUAD)duration * unit_ms);
    kowner_irq_restore(irq);
    return previous;
}

LONG ksignal_setitimer(WORD which, UQUAD interval, UQUAD value,
                       UQUAD old_interval, UQUAD old_value)
{
    KTHREAD *thread = signal_current();
    KPROC *process;
    KSIGNAL_TIMER *timer;
    KPROC_USER_COPY out_interval = {0}, out_value = {0};
    LONG interval_ms = 0, value_ms = 0, previous;
    LONG error = E_OK;

    if (!thread || which != MINT_ITIMER_REAL)
        return EINVFN;
    if (interval >= USER_VA_LIMIT || value >= USER_VA_LIMIT ||
        old_interval >= USER_VA_LIMIT || old_value >= USER_VA_LIMIT)
        return EIMBA;
    if (interval)
        error = kproc_copy_from_user_checked(&interval_ms, (VADDR)interval, sizeof(interval_ms));
    if (!error && value)
        error = kproc_copy_from_user_checked(&value_ms, (VADDR)value, sizeof(value_ms));
    if (error)
        return error;
    if (interval_ms < 0 || value_ms < 0)
        return EINVAL;

    /* Fault in both output ranges before taking the snapshot. A failed
     * request leaves the timer unchanged. The resident copies cannot yield. */
    if (old_interval)
        error = kproc_user_copy_begin(&out_interval, (VADDR)old_interval, sizeof(LONG), TRUE);
    if (!error && old_value)
        error = kproc_user_copy_begin(&out_value, (VADDR)old_value, sizeof(LONG), TRUE);
    if (!error) {
        uintptr_t irq = kowner_irq_save();
        UQUAD now = fpoll_now();

        process = kthread_process(thread);
        timer = &kproc_signals(process)->itimer;
        previous = alarm_remaining(timer, now, 1);
        if ((old_interval && !kproc_user_copy_write(&out_interval, &timer->interval_ms)) ||
            (old_value && !kproc_user_copy_write(&out_value, &previous))) {
            error = EIMBA;
        } else {
            if (interval)
                timer->interval_ms = interval_ms;
            if (value)
                alarm_arm(timer, process, now, value_ms);
        }
        kowner_irq_restore(irq);
    }
    kproc_user_copy_end(&out_value);
    kproc_user_copy_end(&out_interval);
    return error;
}

void ksignal_child_change(KPROC *process)
{
    KSIGNAL_ACTION action = get_action(kproc_signals(process),MINT_SIGCHLD);
    if (!(action.flags & MINT_SA_NOCLDSTOP)) ksignal_post_process(process,MINT_SIGCHLD);
}

void ksignal_clear_job_stops(KPROC *process)
{
    kproc_signal_clear(process,MINT_SIGSTOP);
    kproc_signal_clear(process,MINT_SIGTSTP);
    kproc_signal_clear(process,MINT_SIGTTIN);
    kproc_signal_clear(process,MINT_SIGTTOU);
}

BOOL ksignal_background_allowed(KTHREAD *thread, WORD signal)
{
    KSIGNAL_ACTION action;
    if (!thread) return FALSE;
    action = get_action(kproc_signals(kthread_process(thread)),signal);
    return ignored(&action,signal) || (kthread_signals(thread)->mask & SIG_BIT(signal));
}

void ksignal_pipe(void)
{
    KTHREAD *thread = signal_current();

    if (thread) {
        KOWNER_GUARD guard;
        KSIGNAL_ACTION action;
        kowner_enter(&guard, KOWNER_PROCESS);
        action = get_action(kproc_signals(kthread_process(thread)), MINT_SIGPIPE);
        if (!ignored(&action, MINT_SIGPIPE)) {
            kthread_signals(thread)->pending |= SIG_BIT(MINT_SIGPIPE);
            ksched_irq_notify();
        }
        kowner_leave(&guard);
    }
}

static BOOL executable_handler(UQUAD address)
{
    if (address <= MINT_SIG_IGN)
        return TRUE;
    if (address >= USER_VA_LIMIT)
        return FALSE;
#if ARCH_ARM
    if (address & 3)
        return FALSE;
#elif ARCH_M68K
    if (address & 1)
        return FALSE;
#endif
    return kproc_validate_user_exec((VADDR)address);
}

static LONG set_action(KTHREAD *thread, WORD signal, const MINT_SIGACTION *action,
                       UQUAD old_address, BOOL return_handler)
{
    KSIGNAL_THREAD *state = kthread_signals(thread);
    KPROC *process = kthread_process(thread);
    KSIGNAL_PROCESS *signals = kproc_signals(process);
    KSIGNAL_ACTION previous, next = {0};
    KSIGNAL_ACTION *allocated = NULL;
    KPROC_USER_COPY copy = {0};
    MINT_SIGACTION old;
    LONG error = E_OK;

    if (signal <= 0 || signal >= MINT_NSIG)
        return ERANGE;
    if (action && (signal == MINT_SIGKILL || signal == MINT_SIGSTOP))
        return EACCDN;
    if (action && !executable_handler(action->handler))
        return EIMBA;
    if (old_address) {
        if (old_address >= USER_VA_LIMIT)
            return EIMBA;
        error = kproc_user_copy_begin(&copy, (VADDR)old_address, sizeof(old), TRUE);
        if (error)
            return error;
    }
    if (action) {
        next.handler = action->handler;
        next.mask = action->mask & ~SIG_UNMASKABLE;
        next.flags = action->flags & SIG_FLAGS;
        if (!signals->actions && (next.handler > MINT_SIG_IGN || next.mask || next.flags)) {
            allocated = kalloc(MINT_NSIG * sizeof(*allocated));
            if (!allocated) {
                kproc_user_copy_end(&copy);
                return ENSMEM;
            }
            memset(allocated, 0, MINT_NSIG * sizeof(*allocated));
        }
    }

    /* Checked resident copy has no scheduling point. Snapshot the old
     * action, publish it, then commit the replacement. */
    previous = get_action(signals, signal);
    old.handler = previous.handler;
    old.mask = previous.mask;
    old.flags = previous.flags;
    if (old_address && !kproc_user_copy_write(&copy, &old))
        error = EIMBA;
    if (!error && action) {
        KOWNER_GUARD guard;

        /* Timer expiry can select a fatal disposition in IRQ context. */
        kowner_enter(&guard, KOWNER_PROCESS);
        if (allocated) {
            signals->actions = allocated;
            allocated = NULL;
        }
        if (ignored(&next, signal))
            kproc_signal_clear(process, signal);
        if (next.handler == MINT_SIG_IGN) {
            signals->ignored |= SIG_BIT(signal);
            next.handler = MINT_SIG_DFL;
        } else {
            signals->ignored &= ~SIG_BIT(signal);
        }
        if (signals->actions)
            signals->actions[signal] = next;
        /* MiNT unblocks this signal in the installing execution. */
        state->mask &= ~SIG_BIT(signal);
        kowner_leave(&guard);
    }
    kfree(allocated);
    kproc_user_copy_end(&copy);
    return error ? error : return_handler ? (LONG)old.handler : E_OK;
}

static BOOL signal_ready(void *arg)
{
    return ksignal_pending(arg);
}

static BOOL wait_suspended_signal(KTHREAD *thread)
{
    KSIGNAL_THREAD *state = kthread_signals(thread);

    while (!ksignal_pending(thread)) {
        if (ksched_wait_cancelable(signal_ready, thread) != KSCHED_WAIT_READY) {
            state->mask = state->suspend_mask;
            state->suspended = FALSE;
            return FALSE;
        }
    }
    return TRUE;
}

static LONG signal_pause(KTHREAD *thread, ULONG mask, BOOL replace)
{
    KSIGNAL_THREAD *state = kthread_signals(thread);

    if (state->suspended)
        return EACCDN;
    state->suspend_mask = state->mask;
    if (replace)
        state->mask = mask & ~SIG_UNMASKABLE;
    state->suspended = TRUE;
    /* The return checkpoint selects the signal using the temporary mask.
     * Handler return restores the mask that preceded this invocation. */
    return wait_suspended_signal(thread) ? E_OK : EACCDN;
}

LONG ksignal_call(WORD fn, UQUAD arg1, UQUAD arg2, UQUAD arg3)
{
    KTHREAD *thread;
    KSIGNAL_THREAD *state;
    ULONG old;
    WORD number = (WORD)arg1;
    MINT_SIGACTION action = {0};
    LONG error;

    thread = signal_current();
    if (!thread)
        return EINVFN;
    state = kthread_signals(thread);
    switch (fn) {
    case GEMDOS_PKILL:
        return kproc_signal_pid(number, (WORD)arg2);
    case GEMDOS_PSIGNAL:
        if (arg2 > 0xffffffffULL)
            return EIMBA;
        action.handler = (ULONG)arg2;
        return set_action(thread, number, &action, 0, TRUE);
    case GEMDOS_PSIGACTION:
        if (number <= 0 || number >= MINT_NSIG)
            return ERANGE;
        if (arg2 && (number == MINT_SIGKILL || number == MINT_SIGSTOP))
            return EACCDN;
        if (arg2 >= USER_VA_LIMIT)
            return EIMBA;
        if (arg2) {
            error = kproc_copy_from_user_checked(&action, (VADDR)arg2, sizeof(action));
            if (error)
                return error;
        }
        return set_action(thread, number, arg2 ? &action : NULL, arg3, FALSE);
    case GEMDOS_PSIGBLOCK:
        old = state->mask;
        state->mask |= (ULONG)arg1 & ~SIG_UNMASKABLE;
        return (LONG)old;
    case GEMDOS_PSIGSETMASK:
        old = state->mask;
        state->mask = (ULONG)arg1 & ~SIG_UNMASKABLE;
        return (LONG)old;
    case GEMDOS_PSIGPENDING:
        return (LONG)((state->pending | kproc_signals(kthread_process(thread))->pending) & state->mask);
    case GEMDOS_PAUSE:
    case GEMDOS_PSIGPAUSE:
        return signal_pause(thread, (ULONG)arg1, fn == GEMDOS_PSIGPAUSE);
    case GEMDOS_PSIGRETURN:             /* native entry authenticates Psigreturn */
        return state->frame ? E_OK : EACCDN;
    case GEMDOS_TALARM:
        return signal_alarm(kthread_process(thread), (LONG)arg1, 1000);
    case GEMDOS_TMALARM:
        return signal_alarm(kthread_process(thread), (LONG)arg1, 1);
    default:
        return EINVFN;
    }
}

static void frame_free(struct ksignal_frame *frame)
{
    thread_return_bridge_release(&frame->bridge);
    kfree(frame);
}

void ksignal_discard(KSIGNAL_THREAD *state)
{
    while (state->frame) {
        struct ksignal_frame *frame = state->frame;
        state->frame = frame->previous;
        frame_free(frame);
    }
    state->depth = 0;
    state->suspended = FALSE;
}

LONG ksignal_clone_return(KTHREAD *parent, KTHREAD *child)
{
    KSIGNAL_THREAD *destination = kthread_signals(child);
    const struct ksignal_frame *original = kthread_signals(parent)->frame;
    struct ksignal_frame **next = &destination->frame;
    KASPACE *space = kthread_aspace(child);

    while (original) {
        struct ksignal_frame *copy = kalloc(sizeof(*copy));
        LONG error;

        if (!copy)
            return ENSMEM;
        *copy = *original;
        copy->space = space;
        copy->generation = kproc_ref_exec_generation(kthread_process(child));
        copy->previous = NULL;
        copy->bridge = NULL;
        /* Saved-return startup already owns the target bridge. Take an
         * independent reference before the child can return from a handler. */
        error = thread_return_bridge_acquire(space, &copy->bridge);
        if (error) {
            kfree(copy);
            return error;
        }
        *next = copy;
        next = &copy->previous;
        destination->depth++;
        original = original->previous;
    }
    return E_OK;
}

LONG ksignal_clone_actions(KSIGNAL_PROCESS *destination, const KSIGNAL_PROCESS *source)
{
    if (source->actions) {
        destination->actions = kalloc(MINT_NSIG * sizeof(*destination->actions));
        if (!destination->actions)
            return ENSMEM;
        memcpy(destination->actions, source->actions, MINT_NSIG * sizeof(*destination->actions));
    }
    destination->ignored = source->ignored;
    return E_OK;
}

void ksignal_exec(KSIGNAL_PROCESS *state)
{
    WORD signal;
    for (signal = 1; signal < MINT_NSIG; signal++) {
        KSIGNAL_ACTION action;
        if (state->actions && !(state->ignored & SIG_BIT(signal)))
            memset(&state->actions[signal], 0, sizeof(action));
        action = get_action(state, signal);
        if (ignored(&action, signal))
            state->pending &= ~SIG_BIT(signal);
    }
}

static LONG handler_stack(const SYSCALL_USER_IMAGE *image, VADDR bridge,
                          ULONG signal, VADDR *stack)
{
#if ARCH_X86_64
    UQUAD address = bridge;
    if (image->rsp < 152 || image->rsp > USER_VA_LIMIT)
        return EIMBA;
    /* Preserve the interrupted SysV red zone and give the handler call alignment. */
    *stack = (VADDR)(((image->rsp - 128) & ~15ULL) - sizeof(address));
    UNUSED(signal);
    return kproc_copy_to_user_checked(*stack, &address, sizeof(address));
#elif ARCH_ARM
    UNUSED(bridge);
    UNUSED(signal);
    if (image->usp < 8 || image->usp > USER_VA_LIMIT)
        return EIMBA;
    *stack = image->usp & ~7UL;
    return E_OK;
#else
    struct mint_handler_stack {
        ULONG bridge, signal, vector, context;
        ULONG pc, usp;
        UWORD sr, pad;
    } PACKED user;
    if (image->frame.usp < sizeof(user) || image->frame.usp > USER_VA_LIMIT ||
        (image->frame.usp & 1))
        return EIMBA;
    *stack = image->frame.usp - sizeof(user);
    user.bridge = bridge;
    user.signal = signal;
    user.vector = image->frame.format & 0x0fff;
    user.context = *stack + offsetof(struct mint_handler_stack, pc);
    user.pc = image->frame.pc;
    user.usp = image->frame.usp;
    user.sr = image->frame.sr;
    user.pad = 0;
    return kproc_copy_to_user_checked(*stack, &user, sizeof(user));
#endif
}

static void fatal_signal(KPROC *process, WORD signal) NORETURN;
static void fatal_signal(KPROC *process, WORD signal)
{
    if (kproc_signal_exit(process, signal)) {
        ksched_irq_notify();
        ksched_cancel_point();
    }
    xterm((UWORD)-1);
}

BOOL ksignal_deliver(const SYSCALL_USER_IMAGE *image,
                     VADDR *handler, VADDR *stack, VADDR *bridge, ULONG *delivered)
{
    KTHREAD *thread = signal_current();
    KPROC *process;
    KSIGNAL_PROCESS *signals;
    KSIGNAL_THREAD *state;
    KSIGNAL_ACTION action;
    struct ksignal_frame *frame;
    ULONG available, bit, restore;
    WORD signal;
    KOWNER_GUARD guard;

    if (!thread || ksched_cleanup_active())
        return FALSE;
    process = kthread_process(thread);
    signals = kproc_signals(process);
    state = kthread_signals(thread);
    restore = state->suspended ? state->suspend_mask : state->mask;
select_pending:
    kowner_enter(&guard, KOWNER_PROCESS);
    for (;;) {
        available = (state->pending | signals->pending) & ~state->mask;
        if (!available) {
            state->mask = restore;
            state->suspended = FALSE;
            kowner_leave(&guard);
            return FALSE;
        }
        for (signal = 1; !(available & SIG_BIT(signal)); signal++)
            ;
        bit = SIG_BIT(signal);
        if (state->pending & bit)
            state->pending &= ~bit;
        else
            signals->pending &= ~bit;
        action = get_action(signals, signal);
        if (!ignored(&action, signal))
            break;
    }
    if (action.handler == MINT_SIG_DFL &&
        (signal == MINT_SIGSTOP || signal == MINT_SIGTSTP ||
         signal == MINT_SIGTTIN || signal == MINT_SIGTTOU)) {
        kowner_leave(&guard);
        if (kproc_job_default_stop(process,signal)) ksched_job_checkpoint();
        if (state->suspended && !wait_suspended_signal(thread)) {
            ksched_cancel_point();
            return FALSE;
        }
        goto select_pending;
    }
    if (signals->actions && (action.flags & MINT_SA_RESETHAND)) {
        signals->actions[signal].handler = MINT_SIG_DFL;
        signals->actions[signal].flags &= ~MINT_SA_RESETHAND;
    }
    state->suspended = FALSE;
    if (action.handler != MINT_SIG_DFL) {
        state->mask = (state->mask | action.mask |
                      ((action.flags & MINT_SA_NODEFER) ? 0 : bit)) & ~SIG_UNMASKABLE;
    }
    kowner_leave(&guard);

    if (action.handler == MINT_SIG_DFL)
        fatal_signal(process, signal);
    if (state->depth == SIG_MAX_DEPTH || !executable_handler(action.handler))
        fatal_signal(process, MINT_SIGSEGV);
    frame = kalloc(sizeof(*frame));
    if (!frame)
        fatal_signal(process, MINT_SIGSEGV);
    frame->bridge = NULL;
    frame->space = kthread_aspace(thread);
    frame->generation = kproc_ref_exec_generation(process);
    frame->mask = restore;
    frame->image = *image;
    if (thread_return_bridge_acquire(frame->space, &frame->bridge) ||
        !(*bridge = thread_return_bridge_signal_address(frame->bridge)) ||
        handler_stack(image, *bridge, signal, stack)) {
        frame_free(frame);
        fatal_signal(process, MINT_SIGSEGV);
    }
    if (ksched_cancellation_pending()) {
        frame_free(frame);
        ksched_cancel_point();
        return FALSE;
    }
    if (!executable_handler(action.handler)) {
        frame_free(frame);
        fatal_signal(process, MINT_SIGSEGV);
    }
    frame->previous = state->frame;
    state->frame = frame;
    state->depth++;
    *handler = action.handler;
    *delivered = signal;
    return TRUE;
}

BOOL ksignal_restore(VADDR pc, SYSCALL_USER_IMAGE *image)
{
    KTHREAD *thread = signal_current();
    KSIGNAL_THREAD *state;
    struct ksignal_frame *frame;
    VADDR bridge;

    if (!thread || ksched_cleanup_active())
        return FALSE;
    state = kthread_signals(thread);
    frame = state->frame;
    if (!frame)
        return FALSE;
    if (frame->space != kthread_aspace(thread) ||
        frame->generation != kproc_ref_exec_generation(kthread_process(thread)))
        fatal_signal(kthread_process(thread), MINT_SIGSEGV);
    bridge = thread_return_bridge_signal_address(frame->bridge);
#if ARCH_X86_64
    bridge += 12;   /* movabs plus syscall */
#elif ARCH_ARM
    bridge += 8;    /* mov plus svc */
#else
    bridge += 6;    /* move.w plus trap */
#endif
    state->mask = frame->mask;
    if (pc != bridge) {
        /* MiNT libc calls Psigreturn before a longjmp out of a handler. */
        while (frame->previous)
            frame = frame->previous;
        state->mask = frame->mask;
        ksignal_discard(state);
        return FALSE;
    }
    *image = frame->image;
    state->frame = frame->previous;
    state->depth--;
    frame_free(frame);
    return TRUE;
}
