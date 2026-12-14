/*
 * Process/trap-level typed callbacks. No user address is ever called at CPL0.
 * IRQ producers only queue work; delivery runs at a completed user boundary.
 */
#include "emutos.h"
#include "fs.h"
#include "user_callback.h"
#include "biosext.h"
#include "biosbind.h"
#include "callback_cpu.h"
#include "kproc.h"
#include "proc.h"
#include "gemerror.h"
#include "hosted_runtime.h"
#include "kheap.h"
#include "native_sched_backend.h"
#include "string.h"
#include "user_callback_arch.h"
#include "kaspace.h"
#include "ksched.h"
#include "kthread.h"
#include "setjmp.h"
#include "threadcalls.h"
#include "tosvars.h"
#if CONF_WITH_CUIS
#include "../aes/cuis_input.h"
#endif
#if CONF_WITH_X86_64_MEMTEST
#include "../bios/machine/pc-x86_64/pc_x86_64_memtest.h"
#endif

/* Registrations have independent owner/channel/capability/invocation refs.
 * Revoked records may outlive the owner, but contain no executable address. */
struct user_callback {
    PD *owner, *lifetime_owner;
    ULONG handler, refs;
    UWORD signature;
    USER_CALLBACK *next;
};

struct user_callback_state {
    USER_CALLBACK *owned;
    struct {
        USER_CALLBACK *target;
        UWORD signature;
        USER_CALLBACK_NATIVE native;
    } cap[USER_CALLBACK_CAPS];
    ULONG ncaps, nowned;
    USER_CALLBACK_STACK stack;
#if CONF_WITH_CUIS
    USER_CALLBACK *pointer[USER_POINTER_CHANNELS];
#endif
    BOOL fatal;
};

typedef struct callback_frame {
    struct callback_frame *previous;
    USER_CALLBACK *registration;
    PD *owner, *caller;
    ASPACE_ROOT root;
    PADDR stack_phys;
    uintptr_t flags;
    UQUAD resume_rsp;
    UQUAD stack_bottom, stack_top;
    ULONG token, result, deadline;
    BOOL alternate, failed;
    FS_ERROR_STATE error;
    jmp_buf resume;
    USER_CALLBACK_ARCH arch;
} CALLBACK_FRAME;

static USER_CALLBACK_CPU *callback_cpu(void) { return ksched_callback_cpu(); }
static USER_CALLBACK *timer_callback;
#if ARCH_ARM
volatile ULONG arm_callback_active_flag;
#endif
static WORD timer_interval;
static BOOL timer_pending;
#if CONF_WITH_CUIS
struct pointer_event {
    PD *owner;
    LONG a, b;
    UQUAD packet;
};
static struct pointer_event pointer_pending[USER_POINTER_CHANNELS];
#endif
extern PD *run;

static void release(USER_CALLBACK *cb)
{
    if (cb && !--cb->refs)
        kfree(cb);
}

BOOL user_callback_owner(USER_CALLBACK *cb, PD *pd)
{
    return cb && cb->lifetime_owner == pd;
}

void user_callback_drop(USER_CALLBACK **slot)
{
    USER_CALLBACK *old;
    uintptr_t flags = native_sched_irq_save();

    old = *slot;
    *slot = NULL;
    native_sched_irq_restore(flags);
    release(old);
}

static USER_CALLBACK_STATE *state_get(void)
{
    USER_CALLBACK_STATE *state = kproc_callbacks_get(run);

    if (!state) {
        state = kalloc(sizeof(*state));
        if (state && !kproc_callbacks_set(run, state)) {
            kfree(state);
            return NULL;
        }
        if (state)
            state->stack.ss_flags = USER_CALLBACK_SS_DISABLE;
    }
    return state;
}

static BOOL executable(PD *owner, UQUAD handler)
{
    ASPACE *as = kproc_user_aspace(owner);
    UWORD prot;

#if ARCH_ARM
    if (handler & 3) return FALSE; /* A32 callback entry */
#endif
    return handler && handler <= 0xffffffffULL && as &&
        aspace_translate(as, handler, NULL, &prot) &&
        (prot & (ASPACE_PROT_USER | ASPACE_PROT_EXEC)) ==
                (ASPACE_PROT_USER | ASPACE_PROT_EXEC);
}

static LONG capability(USER_CALLBACK_STATE *state, USER_CALLBACK *target,
                       UWORD signature, const USER_CALLBACK_NATIVE *native,
                       ULONG *address)
{
    ULONG i;

    for (i = 0; i < state->ncaps; i++)
        if (state->cap[i].target == target && state->cap[i].signature == signature &&
            (target || !memcmp(&state->cap[i].native, native, sizeof(*native))))
            break;
    if (i == USER_CALLBACK_CAPS)
        return ENSMEM;
    if (i == state->ncaps) {
        state->cap[i].target = target;
        state->cap[i].signature = signature;
        state->cap[i].native = *native;
        if (target)
            target->refs++;
        state->ncaps++;
    }
    *address = USER_CALLBACK_IMAGE + USER_CALLBACK_STUBS + i * USER_CALLBACK_STUB_SIZE;
    return E_OK;
}

LONG user_callback_exchange(USER_CALLBACK **slot, UWORD signature,
                             UQUAD handler, const USER_CALLBACK_NATIVE *fallback,
                             ULONG *old)
{
    USER_CALLBACK_STATE *state;
    USER_CALLBACK *target = NULL, *before = *slot;
    uintptr_t flags;
    ULONG i;
    LONG rc;
    BOOL created = FALSE;

    if (signature >= USER_CALLBACK_SIGNATURES || !fallback || !fallback->i32_void)
        return EINVAL;
    state = state_get();
    if (!state)
        return ENSMEM;
    if (handler >= USER_CALLBACK_IMAGE && handler < USER_CALLBACK_IMAGE + 4096) {
        /* A chaining stub is a caller-local capability, never a raw handler. */
        if (handler < USER_CALLBACK_IMAGE + USER_CALLBACK_STUBS ||
            (handler - USER_CALLBACK_IMAGE - USER_CALLBACK_STUBS) % USER_CALLBACK_STUB_SIZE)
            return EIMBA;
        i = (ULONG)(handler - USER_CALLBACK_IMAGE - USER_CALLBACK_STUBS) / USER_CALLBACK_STUB_SIZE;
        if (i >= state->ncaps || state->cap[i].signature != signature)
            return EIMBA;
        target = state->cap[i].target;
        /* Native capabilities restore this consumer's adapter. Matching
         * argument types alone do not make cursor and wheel interchangeable. */
        if (!target && memcmp(&state->cap[i].native, fallback, sizeof(*fallback)))
            return EIMBA;
        if (target && !target->owner)
            target = NULL;
    } else if (handler) {
        if (!executable(run, handler))
            return EIMBA;
        /* Deduplicate exact owner/signature pairs, preserving OLD semantics. */
        for (target = state->owned; target; target = target->next)
            if (target->handler == handler && target->signature == signature)
                break;
        if (!target) {
            if (state->nowned == USER_CALLBACK_CAPS)
                return ENSMEM;
            target = kalloc(sizeof(*target));
            if (!target)
                return ENSMEM;
            target->owner = run;
            target->lifetime_owner = run;
            target->handler = (ULONG)handler;
            target->signature = signature;
            target->refs = 1;
            target->next = state->owned;
            state->owned = target;
            state->nowned++;
            created = TRUE;
        }
    }
    if (before && before->owner == run && before->signature == signature &&
        executable(run, before->handler)) {
        *old = before->handler;
    } else {
        rc = capability(state, before, signature, fallback, old);
        if (rc != E_OK) {
            /* This exchange has not published the new registration. Undo
             * only its owner reference; existing handlers remain usable. */
            if (created) {
                state->owned = target->next;
                state->nowned--;
                release(target);
            }
            return rc;
        }
    }
    if (target)
        target->refs++;
    flags = native_sched_irq_save();
    *slot = target;
    native_sched_irq_restore(flags);
    release(before);
    return E_OK;
}

/* Immutable user instructions: RETURN consumes a token beneath the return
 * address; each CHAIN stub embeds its own never-reused capability index. */
BOOL user_callback_image_load(ASPACE *as)
{
    UBYTE *image = kalloc(4096);
    BOOL ok;

    if (!image)
        return FALSE;
    user_callback_arch_image(image);
    ok = aspace_load_private(as, USER_CALLBACK_IMAGE, 4096,
                             ASPACE_PROT_USER | ASPACE_PROT_EXEC, image, 4096);
    kfree(image);
    return ok;
}

static BOOL on_altstack(PD *pd)
{
    CALLBACK_FRAME *frame;

    for (frame = callback_cpu()->frame; frame; frame = frame->previous)
        if (frame->owner == pd && frame->alternate)
            return TRUE;
    return FALSE;
}

BOOL user_callback_owner_active(PD *pd)
{
    CALLBACK_FRAME *frame;

    for (frame = callback_cpu()->frame; frame; frame = frame->previous)
        if (frame->owner == pd)
            return TRUE;
    return FALSE;
}

static BOOL overlaps(UQUAD a, UQUAD size, UQUAD b, UQUAD bytes)
{
    return size && bytes && a < b + bytes && b < a + size;
}

BOOL user_callback_pinned(PD *pd, UQUAD address, UQUAD size)
{
    USER_CALLBACK_STATE *state = kproc_callbacks_get(pd);

    return state && !(state->stack.ss_flags & USER_CALLBACK_SS_DISABLE) &&
        overlaps(address, size, state->stack.ss_sp, state->stack.ss_size);
}

static LONG altstack(UQUAD input, UQUAD output)
{
    USER_CALLBACK_STATE *state = state_get();
    USER_CALLBACK_STACK next, old;
    UQUAD bottom = kproc_stack_bottom(run), stack_top = kproc_stack_top(run);

    if (!state)
        return ENSMEM;
    if (output && !kproc_validate_user_write(output, sizeof(old)))
        return EIMBA;
    old = state->stack;
    if (on_altstack(run))
        old.ss_flags |= USER_CALLBACK_SS_ONSTACK;
    if (input) {
        if (user_callback_owner_active(run))
            return EACCDN;
        if (!kproc_copy_from_user(&next, input, sizeof(next)))
            return EIMBA;
        if (next.ss_flags & ~USER_CALLBACK_SS_DISABLE)
            return EINVAL;
        if (next.ss_flags & USER_CALLBACK_SS_DISABLE) {
            next.ss_sp = next.ss_size = 0;
        } else {
            if ((next.ss_sp & 15) || (next.ss_size & 15) ||
                next.ss_size < USER_CALLBACK_MIN_STACK || next.ss_size > 1024UL * 1024UL ||
                (UQUAD)next.ss_sp + next.ss_size > USER_VA_LIMIT ||
                overlaps(next.ss_sp, next.ss_size, bottom, stack_top - bottom))
                return EINVAL;
            if (!kproc_callback_stack_stable(run, next.ss_sp, next.ss_size))
                return EACCDN;
            if (!kproc_validate_user_write(next.ss_sp, next.ss_size))
                return EIMBA;
        }
        state->stack = next;
    }
    return !output || kproc_copy_to_user(output, &old, sizeof(old)) ? E_OK : EIMBA;
}

void user_callback_revoke(USER_CALLBACK_STATE *state)
{
    USER_CALLBACK *cb;

    if (!state)
        return;
    state->fatal = TRUE;
    for (cb = state->owned; cb; cb = cb->next) {
        cb->owner = NULL;
        cb->handler = 0;
    }
}

BOOL user_callback_fault(void)
{
    USER_CALLBACK_STATE *state;

    if (!callback_cpu()->frame || callback_cpu()->frame->owner != run)
        return FALSE;
    state = kproc_callbacks_get(run);
    user_callback_revoke(state);
    callback_cpu()->frame->failed = TRUE;
    longjmp(callback_cpu()->frame->resume, 1);
}

static void check_fatal(void)
{
    USER_CALLBACK_STATE *state = kproc_callbacks_get(run);

    if (state && state->fatal) {
        user_callback_fault();
        /* No callback continuation remains for this owner. Termination
         * abandons any interrupted IRQ frame, including its iretq: allow
         * timer/device IRQs during file cleanup and the nonlocal exit. */
        user_callback_arch_enable_irq();
        xterm((UWORD)-1);
    }
}

BOOL user_callback_owner_failed(PD *pd)
{
    USER_CALLBACK_STATE *state = kproc_callbacks_get(pd);

    return state && state->fatal;
}

static LONG invoke(USER_CALLBACK *cb, UWORD signature, LONG a, LONG b,
                     const void *data, ULONG bytes, ULONG *result)
{
    USER_CALLBACK_STATE *state;
    CALLBACK_FRAME *frame;
    UQUAD sp, top, bottom, limit, words[2], payload = 0;
    uintptr_t stack_top;
    BOOL failed;

    *result = signature == USER_CALLBACK_I16_I16_U32 ? MAKE_ULONG(a, b) : 0;
    if (bytes > 256 || (bytes && !data) ||
        (signature == USER_CALLBACK_DATA_U16 && !bytes))
        return EINVAL;
    if (!cb || !cb->owner)
        return E_OK;
    if (cb->signature != signature || !executable(cb->owner, cb->handler))
        return EIMBA;
    state = kproc_callbacks_get(cb->owner);
    if (!state || state->fatal)
        return EACCDN;
    if (callback_cpu()->depth == USER_CALLBACK_DEPTH) {
        /* Abort the requesting callback, never an unrelated registered owner. */
        user_callback_fault();
        return EACCDN;
    }
    /* Tokens authenticate a return to this CPU's live chain. Exhaustion may
     * refuse a new call, but must never make an old token current again. */
    if (callback_cpu()->token == ~(ULONG)0)
        return EAGAIN;
    frame = kalloc(sizeof(*frame));
    if (!frame)
        return ENSMEM;
    frame->stack_phys = kstack_alloc(&stack_top);
    if (!frame->stack_phys) {
        kfree(frame);
        return ENSMEM;
    }
    frame->registration = cb;
    cb->refs++;
    frame->owner = cb->owner;
    frame->caller = run;
    frame->error = *fs_error_current();
    frame->resume_rsp = kproc_resume_rsp(frame->owner);
    frame->previous = callback_cpu()->frame;
    frame->deadline = (ULONG)hz_200 + 100; /* 500ms, also includes nested calls */
    if (callback_cpu()->frame && (LONG)(frame->deadline - callback_cpu()->frame->deadline) > 0)
        frame->deadline = callback_cpu()->frame->deadline;
    frame->token = ++callback_cpu()->token;
    frame->flags = native_sched_irq_save();
    if (!user_callback_arch_save(&frame->arch)) {
        release(frame->registration);
        kstack_free(frame->stack_phys);
        native_sched_irq_restore(frame->flags);
        kfree(frame);
        return EINVFN;
    }
    run = frame->owner;
    frame->root = aspace_enter(kproc_user_aspace(run));
    top = kproc_resume_rsp(run);
    bottom = kproc_stack_bottom(run);
    limit = kproc_stack_top(run);
    if (frame->owner == frame->caller) {
        const KASPACE_LEASE *hold = kthread_stack_hold(ksched_exit_thread(run));
        VADDR held_bottom, held_top;
        if (kaspace_stack_hold_bounds(hold, &held_bottom, &held_top)) {
            bottom = held_bottom;
            limit = held_top;
        }
    }
    if (!(state->stack.ss_flags & USER_CALLBACK_SS_DISABLE)) {
        bottom = state->stack.ss_sp;
        limit = bottom + state->stack.ss_size;
        if (!on_altstack(run))
            top = limit;
        frame->alternate = TRUE;
    }
    /* Preserve the interrupted x32 ABI's 128-byte red zone, and keep a full
     * page for the handler before its first instruction can run. */
    frame->failed = top > limit;
    if (bytes && top >= 144 + bytes) {
        payload = (top - 128 - bytes) & ~15ULL;
        top = payload;
        a = (LONG)payload;
    }
    sp = top >= 152 ? ((top - 144) & ~15ULL) - 8 : 0;
    frame->stack_bottom = bottom;
    frame->stack_top = limit;
    frame->failed |= sp < bottom + 4096;
    user_callback_arch_select(&frame->arch);
    /* A foreign callback has an address space but no executing THREAD. */
    kthread_load_user_pointer(ksched_exit_thread(run));
    callback_cpu()->frame = frame;
    callback_cpu()->depth++;
    if (!setjmp(frame->resume)) {
        if (frame->failed)
            user_callback_fault();
#if CONF_WITH_X86_64_MEMTEST
        x86_64_memtest_callback_entry(frame->flags);
#endif
#if ARCH_M68K
        user_callback_arch_stack(words,frame->token,a,signature);
#else
        words[0] = USER_CALLBACK_IMAGE;
        words[1] = frame->token;
#endif
        if (bytes && (!payload || !kproc_copy_to_user(payload, data, bytes)))
            user_callback_fault();
        if (!kproc_copy_to_user(sp, words, sizeof(words)))
            user_callback_fault();
        user_callback_arch_launch(stack_top, cb->handler, sp, a, b);
    }
    native_sched_irq_disable();
    user_callback_arch_abandon();
    callback_cpu()->frame = frame->previous;
    callback_cpu()->depth--;
    run = frame->caller;
    *fs_error_current() = frame->error;
    aspace_leave(frame->root);
    kproc_record_rsp(frame->owner, frame->resume_rsp);
    user_callback_arch_restore(&frame->arch);
    kthread_load_user_pointer(ksched_exit_thread(run));
    *result = signature == USER_CALLBACK_I16_I16_U32 ? frame->result :
              signature == USER_CALLBACK_DATA_U16 ? (UWORD)frame->result : 0;
    failed = frame->failed;
    release(frame->registration);
    kstack_free(frame->stack_phys);
    native_sched_irq_restore(frame->flags);
    kfree(frame);
    /* A suspended foreign owner is quarantined now and terminated at its
     * next user boundary; unwinding its launch here would kill the caller. */
    if (signature != USER_CALLBACK_DATA_U16)
        check_fatal();                  /* DATA callers must unwind native drawing first */
    return failed ? EACCDN : E_OK;
}

LONG user_callback_invoke(USER_CALLBACK *cb, UWORD signature,
                           LONG a, LONG b, ULONG *result)
{
    if (signature == USER_CALLBACK_DATA_U16)
        return EINVAL;                  /* scalar CHAIN cannot forge a payload */
    return invoke(cb, signature, a, b, NULL, 0, result);
}

LONG user_callback_invoke_data(USER_CALLBACK *cb, const void *data,
                                ULONG bytes, ULONG *result)
{
    return invoke(cb, USER_CALLBACK_DATA_U16, 0, 0, data, bytes, result);
}

static void timer_default(int interval) { (void)interval; }

LONG user_callback_timer_exchange(UQUAD handler, UQUAD output)
{
    static const USER_CALLBACK_NATIVE fallback = { .i32_void = timer_default };
    USER_CALLBACK_TIMER_RESULT reply = {0};
    LONG rc;

    if (!kproc_validate_user_write(output, sizeof(reply)) ||
        (handler && !executable(run,handler))) return EIMBA;
    reply.tick_ms = Tickcal();
    rc = user_callback_exchange(&timer_callback, USER_CALLBACK_I32_VOID,
                                handler, &fallback, &reply.old_handler);
    if (rc != E_OK) return rc;
    return kproc_copy_to_user(output, &reply, sizeof(reply)) ? E_OK : EIMBA;
}

void user_callback_timer_tick(WORD interval)
{
    if (timer_callback) {
        timer_interval = interval;
        timer_pending = TRUE;
    }
}

void user_callback_timer_work(void)
{
    uintptr_t flags = native_sched_irq_save();
    WORD interval = timer_interval;
    BOOL pending = timer_pending;
    ULONG ignored;

    timer_pending = FALSE;
    native_sched_irq_restore(flags);
#if CONF_WITH_X86_64_MEMTEST
    if (x86_64_memtest_callback_timer_quiet()) return;
#endif
    if (pending)
        (void)user_callback_invoke(timer_callback, USER_CALLBACK_I32_VOID, interval, 0, &ignored);
}

#if CONF_WITH_CUIS
static void pointer_default_button(WORD buttons) { (void)buttons; }
static ULONG pointer_default_motion(WORD x, WORD y) { return MAKE_ULONG(x,y); }
static void pointer_default_cursor(WORD x, WORD y) { (void)x; (void)y; }
static void pointer_default_wheel(WORD wheel, WORD amount) { (void)wheel; (void)amount; }

static const UWORD pointer_signature[] = {
    USER_CALLBACK_I16_VOID, USER_CALLBACK_I16_I16_U32,
    USER_CALLBACK_I16_I16_VOID, USER_CALLBACK_I16_I16_VOID
};
static const USER_CALLBACK_NATIVE pointer_default[] = {
    { .i16_void = pointer_default_button }, { .i16_i16_u32 = pointer_default_motion },
    { .i16_i16_void = pointer_default_cursor }, { .i16_i16_void = pointer_default_wheel }
};

static LONG pointer_exchange(UQUAD channel, UQUAD handler, UQUAD output)
{
    USER_CALLBACK_STATE *state;
    ULONG old;
    LONG rc;
    uintptr_t flags;

    if (channel >= USER_POINTER_CHANNELS) return EINVAL;
    if (!kproc_validate_user_write(output, sizeof(old)) ||
        (handler && !executable(run,handler))) return EIMBA;
    state = state_get();
    if (!state) return ENSMEM;
    rc = user_callback_exchange(&state->pointer[channel],pointer_signature[channel],
                                handler,&pointer_default[channel],&old);
    if (rc != E_OK) return rc;
    flags = native_sched_irq_save();
    if (pointer_pending[channel].owner == run) pointer_pending[channel].owner = NULL;
    native_sched_irq_restore(flags);
    return kproc_copy_to_user(output,&old,sizeof(old)) ? E_OK : EIMBA;
}

void user_callback_pointer_event(PD *owner, UWORD channel, LONG a, LONG b, UQUAD packet)
{
    USER_CALLBACK_STATE *state = owner ? kproc_callbacks_get(owner) : NULL;

    if ((ULONG)channel >= USER_POINTER_CHANNELS) return;
    if (!state || (!state->pointer[channel] &&
        (channel != USER_POINTER_MOTION || !state->pointer[USER_POINTER_CURSOR]))) return;
    pointer_pending[channel] = (struct pointer_event){owner,a,b,packet};
}

static void pointer_work(void)
{
    UWORD channel;
    for (channel = 0; channel < USER_POINTER_CHANNELS; channel++) {
        uintptr_t flags = native_sched_irq_save();
        struct pointer_event event = pointer_pending[channel];
        USER_CALLBACK_STATE *state;
        ULONG result;
        LONG rc;

        pointer_pending[channel].owner = NULL;
        native_sched_irq_restore(flags);
        if (!event.owner) continue;
        state = kproc_callbacks_get(event.owner);
        if (!state) continue;
        if (channel == USER_POINTER_CURSOR) {
            flags = native_sched_irq_save();
            cuis_pointer_callback_result(event.owner,event.packet,&event.a,&event.b);
            native_sched_irq_restore(flags);
            if (event.a < 0) continue;
        }
        rc = user_callback_invoke(state->pointer[channel],pointer_signature[channel],event.a,event.b,&result);
        if (channel == USER_POINTER_MOTION) {
            if (rc == E_OK) {
                event.a = (WORD)HIWORD(result);
                event.b = (WORD)LOWORD(result);
            }
            flags = native_sched_irq_save();
            cuis_pointer_callback_result(event.owner,event.packet,&event.a,&event.b);
            if (event.a >= 0)
                user_callback_pointer_event(event.owner,USER_POINTER_CURSOR,event.a,event.b,event.packet);
            native_sched_irq_restore(flags);
        }
    }
}
#endif

LONG user_callback_service(ULONG fn, UQUAD a, UQUAD b, UQUAD c, UQUAD pc)
{
    USER_CALLBACK_STATE *state = kproc_callbacks_get(run);
    ULONG result;
    LONG rc;

    if (fn == USER_CALLBACK_RETURN) {
        if (!callback_cpu()->frame || callback_cpu()->frame->owner != run || a != callback_cpu()->frame->token ||
            pc != USER_CALLBACK_IMAGE + USER_CALLBACK_ARCH_RETURN_PC)
            return EACCDN;
        callback_cpu()->frame->result = (ULONG)b;
        longjmp(callback_cpu()->frame->resume, 1);
    }
    if (fn == USER_CALLBACK_CHAIN) {
        if (!state || a >= state->ncaps ||
            pc != USER_CALLBACK_IMAGE + USER_CALLBACK_STUBS +
                  a * USER_CALLBACK_STUB_SIZE + USER_CALLBACK_ARCH_CHAIN_PC)
            return EACCDN;
#if ARCH_M68K
        if (state->cap[a].signature == USER_CALLBACK_I32_VOID) {
            WORD tick;
            if (!kproc_copy_from_user(&tick,kproc_resume_rsp(run) + 16,sizeof(tick))) return EIMBA;
            b = (LONG)tick;
        }
#endif
        if (!state->cap[a].target) {
            USER_CALLBACK_NATIVE native = state->cap[a].native;

            switch (state->cap[a].signature) {
            case USER_CALLBACK_I32_VOID: native.i32_void((int)b); break;
            case USER_CALLBACK_I16_VOID: native.i16_void((WORD)b); break;
            case USER_CALLBACK_I16_I16_VOID: native.i16_i16_void((WORD)b, (WORD)c); break;
            case USER_CALLBACK_I16_I16_U32: return native.i16_i16_u32((WORD)b, (WORD)c);
            }
            return E_OK;
        }
        rc = user_callback_invoke(state->cap[a].target, state->cap[a].signature,
                                  (LONG)b, (LONG)c, &result);
        return rc == E_OK ? (LONG)result : rc;
    }
    if (fn == USER_CALLBACK_ALTSTACK)
        return altstack(a, b);
    if (fn == USER_CALLBACK_TIMER_EXCHANGE)
        return user_callback_timer_exchange(a, b);
#if CONF_WITH_CUIS
    if (fn == USER_CALLBACK_POINTER_EXCHANGE)
        return pointer_exchange(a,b,c);
#endif
    return EINVFN;
}

/* Callback execution must not enter a blocking kernel call: the watchdog
 * regains control at user IRQ/syscall boundaries, never by unwinding a live
 * filesystem operation or allocator. Memory/identity and typed services are
 * bounded; application I/O and process control resume after the callback. */
BOOL user_callback_syscall_allowed(UQUAD call, UQUAD first)
{
    ULONG fn = (ULONG)call;
    UQUAD service = call >> 32;

    check_fatal();
    if (!callback_cpu()->frame)
        return TRUE;
    if (kproc_resume_rsp(run) < callback_cpu()->frame->stack_bottom ||
        kproc_resume_rsp(run) > callback_cpu()->frame->stack_top)
        user_callback_fault();
    if ((LONG)((ULONG)hz_200 - callback_cpu()->frame->deadline) >= 0)
        user_callback_fault();
    /* Blocking/scheduling AES calls cannot suspend a callback continuation. */
    if (service == 0x101)
        return fn <= 6;
    if (service == USER_CALLBACK_CLASS)
        return TRUE;
    if (service != 1)
        return FALSE;
    /* AES and VDI use this scalar identity to find their THREAD's scope. */
    if (fn == GEMDOS_PINFO)
        return first == PINFO_CURRENT_TID;
    if (fn == GEMDOS_PGETTHREADPTR)
        return ksched_exit_thread(run) != NULL;
    /* Other Mfree targets can tear down child records and close inherited
     * files. Only ordinary private heap blocks have a bounded release path. */
    if (fn == 0x49)
        return kproc_callback_mfree_allowed(run, first);
    return fn == 0x44 || fn == 0x48 || fn == 0x4a ||
           fn == 0x10b || fn == 0x10c || fn == 0x10f || fn == 0x114 ||
           fn == 0x138 || fn == 0x139 || fn == 0x17d;
}

BOOL user_callback_active(void)
{
    return callback_cpu()->frame != NULL;
}

void user_callback_return_work(UQUAD rsp)
{
    kproc_record_rsp(run, rsp);
    if (callback_cpu()->frame && (rsp < callback_cpu()->frame->stack_bottom || rsp > callback_cpu()->frame->stack_top))
        user_callback_fault();
    if (callback_cpu()->frame && (LONG)((ULONG)hz_200 - callback_cpu()->frame->deadline) >= 0)
        user_callback_fault();
    check_fatal();
    if (!callback_cpu()->frame) {
        user_callback_timer_work();
#if CONF_WITH_CUIS
        pointer_work();
#endif
    }
}

void user_callback_process_exit(PD *pd)
{
    USER_CALLBACK_STATE *state = kproc_callbacks_get(pd);
    USER_CALLBACK *cb, *next;
    ULONG i;

    if (!state)
        return;
    if (user_callback_owner_active(pd))
        panic("callback owner retired with a live continuation");
    if (user_callback_owner(timer_callback, pd))
        user_callback_drop(&timer_callback);
#if CONF_WITH_CUIS
    for (i = 0; i < USER_POINTER_CHANNELS; i++) {
        uintptr_t flags = native_sched_irq_save();
        if (pointer_pending[i].owner == pd) pointer_pending[i].owner = NULL;
        native_sched_irq_restore(flags);
        user_callback_drop(&state->pointer[i]);
    }
#endif
    user_callback_revoke(state);
    for (i = 0; i < state->ncaps; i++)
        release(state->cap[i].target);
    for (cb = state->owned; cb; cb = next) {
        next = cb->next;
        release(cb);
    }
    kproc_callbacks_set(pd, NULL);
    kfree(state);
}
