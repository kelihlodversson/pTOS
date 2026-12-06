#include "../x32_probe/exec.h"
/* Real ring-3 callbacks, nesting, alternate stacks, revocation and faults. */
#include "config.h"
#include "portab.h"
#include "bdosdefs.h"
#include "user_callback.h"
#include "gemerror.h"

int callback_roundtrip_checks(const char *tail);
int callback_register_checks(volatile ULONG *counter);
void callback_badreturn(int ms);
void callback_badstack(void);
void callback_lazy_exec(const char *file, const char *const *argv, const char *const *envp);

static LONG raw(ULONG cls, ULONG fn, UQUAD a, UQUAD b, UQUAD c, UQUAD d)
{
    register UQUAD result __asm__("rax") = ((UQUAD)cls << 32) | fn;
    register UQUAD fourth __asm__("r10") = d;
    __asm__ volatile ("syscall" : "+a"(result)
                      : "D"(a), "S"(b), "d"(c), "r"(fourth)
                      : "rcx", "r11", "memory", "cc");
    return (LONG)result;
}

#if CONF_WITH_USER_CALLBACKS
static volatile ULONG ticks, parent_calls, child_calls;
static volatile int handler_failure;
static USER_CALLBACK_STACK stack;
static ULONG previous_timer;
static char mode;
static ULONG *volatile fault_address;
static USER_CALLBACK_STACK *oom_output;
static volatile ULONG quota_calls;
extern const UBYTE callback_quota_handlers[], callback_quota_handlers_end[];

#define CHECK(expr) do { if (!(expr) && !failure) failure = __LINE__; } while (0)
#define HCHECK(expr) do { if (!(expr) && !handler_failure) handler_failure = __LINE__; } while (0)

static LONG exchange(WORD code, ULONG handler, USER_CALLBACK_TIMER_RESULT *old)
{
    if (code == 118)
        return raw(USER_CALLBACK_CLASS, USER_CALLBACK_TIMER_EXCHANGE, handler, (uintptr_t)old, 0, 0);
    return raw(USER_CALLBACK_CLASS, USER_CALLBACK_POINTER_EXCHANGE,
               code == 134 ? USER_POINTER_WHEEL : code - 125, handler,
               (uintptr_t)&old->old_handler, 0);
}

static void handler_checks(void)
{
    USER_CALLBACK_STACK old, disabled = { 0, 0, USER_CALLBACK_SS_DISABLE };
    ULONG rsp;
    UWORD cs;

    __asm__ volatile ("mov %%esp,%0; mov %%cs,%1" : "=r"(rsp), "=r"(cs));
    HCHECK((cs & 3) == 3);
    if (!(stack.ss_flags & USER_CALLBACK_SS_DISABLE)) {
        HCHECK(rsp >= stack.ss_sp && rsp < stack.ss_sp + stack.ss_size);
        HCHECK(Psigaltstack(NULL, &old) == E_OK);
        HCHECK(old.ss_flags == USER_CALLBACK_SS_ONSTACK);
        HCHECK(Psigaltstack(&disabled, NULL) == EACCDN);
        HCHECK(raw(1, 0x49, stack.ss_sp, 0, 0, 0) == EACCDN);
    }
    HCHECK(raw(1, 0x10b, 0, 0, 0, 0) > 0);
    HCHECK(raw(0x101, 7, 0, 0, 0, 0) == EACCDN); /* AES event wait */
    HCHECK(raw(0x101, 8, 0, 0, 0, 0) == EACCDN); /* AES yield */
    HCHECK(raw(0x101, 9, 0, 0, 0, 0) == EACCDN); /* AES combined wait */
    HCHECK(raw(0x101, 10, 0, 0, 0, 0) == EACCDN); /* AES window manager */
    HCHECK(raw(13, 2, 2, 0, 0, 0) == EACCDN); /* blocking Bconin */
    HCHECK(raw(USER_CALLBACK_CLASS, USER_CALLBACK_RETURN, 0, 0, 0, 0) == EACCDN);
}

static void timer(int ms)
{
    if (mode == 'T' || mode == '~')
        for (;;)
            __asm__ volatile ("pause");
    if (mode == 'X' || mode == 'Y')
        __asm__ volatile ("cli");
    if (mode == 'S')
        __asm__ volatile ("1: subq $4096,%%rsp; movq $0,(%%rsp); jmp 1b" ::: "memory");
    handler_checks();
    HCHECK(ms > 0 && ms <= 1000);
    ticks++;
    __asm__ volatile ("pxor %%xmm15,%%xmm15" ::: "xmm15");
}

#if CONF_WITH_CUIS
static void cursor(WORD x, WORD y) { (void)x; (void)y; }
static void wheel(WORD n, WORD amount) { (void)n; (void)amount; }

static int native_old_checks(void)
{
    USER_CALLBACK_TIMER_RESULT old_cursor, old_wheel, old;
    int failure = 0;

    CHECK(exchange(127, (uintptr_t)cursor, &old_cursor) == E_OK);
    CHECK(exchange(134, (uintptr_t)wheel, &old_wheel) == E_OK);
    /* Same ABI, different native meaning: reject without changing either
     * installed handler or the caller's OLD output. */
    old.old_handler = 0x12345678;
    old.tick_ms = 123;
    old.reserved = 456;
    CHECK(exchange(134, old_cursor.old_handler, &old) == EIMBA);
    CHECK(old.old_handler == 0x12345678 && old.tick_ms == 123 && old.reserved == 456);
    CHECK(exchange(127, old_wheel.old_handler, &old) == EIMBA);
    CHECK(old.old_handler == 0x12345678 && old.tick_ms == 123 && old.reserved == 456);
    CHECK(exchange(127, old_cursor.old_handler, &old) == E_OK);
    CHECK(old.old_handler == (uintptr_t)cursor);
    CHECK(exchange(134, old_wheel.old_handler, &old) == E_OK);
    CHECK(old.old_handler == (uintptr_t)wheel);
    /* Repeated native exchanges preserve the exact original capabilities. */
    CHECK(exchange(127, 0, &old) == E_OK && old.old_handler == old_cursor.old_handler);
    CHECK(exchange(134, 0, &old) == E_OK && old.old_handler == old_wheel.old_handler);
    return failure;
}

#endif

static ULONG quota_handler(ULONG index)
{
    return (ULONG)(uintptr_t)callback_quota_handlers + index * 16;
}

static void quota_parent(int status)
{
    USER_CALLBACK_TIMER_RESULT old = { 0x12345678, 123, 456 };
    ULONG i;

    HCHECK(status == quota_calls);
    quota_calls++;
    if (status < USER_CALLBACK_CAPS - 1) {
        HCHECK(exchange(118, (uintptr_t)quota_parent, &old) == E_OK);
        HCHECK(old.old_handler == USER_CALLBACK_IMAGE + USER_CALLBACK_STUBS +
               ((ULONG)status + 1) * USER_CALLBACK_STUB_SIZE);
    } else if (status == USER_CALLBACK_CAPS - 1) {
        /* All OLD slots are occupied. Failure with an existing target must
         * retain it, and failures with new targets must return their quota. */
        HCHECK(exchange(118, (uintptr_t)quota_parent, &old) == ENSMEM);
        for (i = 0; i < USER_CALLBACK_CAPS; i++)
            HCHECK(exchange(118, quota_handler(i), &old) == ENSMEM);
        HCHECK(old.old_handler == 0x12345678 && old.tick_ms == 123 && old.reserved == 456);
    }
    HCHECK(raw(1, 0x10b, 0, 0, 0, 0) > 0);
}

static int quota_checks(BOOL child)
{
    USER_CALLBACK_TIMER_RESULT old, direct, native;
    ULONG i, parent = 0;
    int failure = 0;

    CHECK(callback_quota_handlers_end - callback_quota_handlers == USER_CALLBACK_CAPS * 32);
    if (child) {
        for (i = 0; i < USER_CALLBACK_CAPS; i++) {
            CHECK(exchange(118, quota_handler(i), &old) == E_OK);
            if (!i)
                parent = old.old_handler;
            CHECK(old.old_handler == parent);
            if (failure)
                return failure;
            ((void (*)(int))(uintptr_t)parent)((WORD)i);
        }
        /* Failed exchanges left this child's last handler installed. Restore
         * the original parent capability and prove it still delivers. */
        CHECK(exchange(118, parent, &direct) == E_OK);
        CHECK(direct.old_handler == quota_handler(USER_CALLBACK_CAPS - 1));
        ((void (*)(int))(uintptr_t)parent)(USER_CALLBACK_CAPS);
    } else {
        CHECK(exchange(118, (uintptr_t)quota_parent, &native) == E_OK);
        CHECK(x32_exec_argument(PE_LOADGO, "X32CB.TOS", "+", 0) == E_OK);
        CHECK(quota_calls == USER_CALLBACK_CAPS + 1 && !handler_failure);
        /* The full OLD table must not prevent same-owner exchanges. Exactly
         * 63 registration slots remain after the one original handler. Use
         * fresh addresses: retrying failed targets could reuse leaked records. */
        for (i = 0; i < USER_CALLBACK_CAPS - 1; i++) {
            CHECK(exchange(118, quota_handler(USER_CALLBACK_CAPS + i), &old) == E_OK);
            CHECK(old.old_handler == (i ? quota_handler(USER_CALLBACK_CAPS + i - 1) :
                                     (uintptr_t)quota_parent));
        }
        old.old_handler = 0x12345678;
        CHECK(exchange(118, quota_handler(2 * USER_CALLBACK_CAPS - 1), &old) == ENSMEM);
        CHECK(old.old_handler == 0x12345678);
        CHECK(exchange(118, (uintptr_t)quota_parent, &old) == E_OK);
        CHECK(old.old_handler == quota_handler(2 * USER_CALLBACK_CAPS - 2));
        CHECK(exchange(118, native.old_handler, &old) == E_OK);
        CHECK(old.old_handler == (uintptr_t)quota_parent);
    }
    return failure;
}

static void child_timer(int ms)
{
    handler_checks();
    HCHECK(ms == 124);
    child_calls++;
}

static void parent_timer(int ms)
{
    USER_CALLBACK_TIMER_RESULT old;
    handler_checks();
    HCHECK(ms == 123);
    parent_calls++;
    /* Nested chain switches to the child's active vector until it exits. */
    HCHECK(exchange(118, (uintptr_t)parent_timer, &old) == E_OK);
    previous_timer = old.old_handler;
    ((void (*)(int))(uintptr_t)previous_timer)(ms + 1);
}

static int prepare_stack(void)
{
    USER_CALLBACK_STACK bad, old;
    LONG allocation;
    int failure = 0;

    CHECK(Psigaltstack(NULL, &old) == E_OK && old.ss_flags == USER_CALLBACK_SS_DISABLE);
    allocation = raw(1, 0x48, 32768, 0, 0, 0);
    if (allocation <= 0)
        return __LINE__;
    stack.ss_sp = allocation;
    stack.ss_size = 32768;
    bad = stack;
    bad.ss_size = 4096;
    CHECK(Psigaltstack(&bad, NULL) == EINVAL);
    bad = stack;
    bad.ss_sp++;
    CHECK(Psigaltstack(&bad, NULL) == EINVAL);
    bad = stack;
    bad.ss_sp = 0x7fff0000;
    CHECK(Psigaltstack(&bad, NULL) == EINVAL);
    bad = stack;
    bad.ss_sp = 0x30000000;
    CHECK(Psigaltstack(&bad, NULL) == EIMBA);
    bad = stack;
    bad.ss_sp = 0xfffffff0UL;
    CHECK(Psigaltstack(&bad, NULL) == EINVAL);
    bad = stack;
    bad.ss_flags = USER_CALLBACK_SS_ONSTACK;
    CHECK(Psigaltstack(&bad, NULL) == EINVAL);
    CHECK(Psigaltstack(&stack, &old) == E_OK && old.ss_flags == USER_CALLBACK_SS_DISABLE);
    CHECK(raw(1, 0x49, stack.ss_sp, 0, 0, 0) == EACCDN);
    CHECK(raw(1, 0x4a, 0, stack.ss_sp, 4096, 0) == EACCDN);
    return failure;
}

static int child_checks(BOOL fault_parent)
{
    USER_CALLBACK_TIMER_RESULT old, direct;
    int failure = 0;
    CHECK(exchange(118, (uintptr_t)child_timer, &old) == E_OK);
    if (failure) return failure;
    ((void (*)(int))(uintptr_t)old.old_handler)(123);
    if (fault_parent) {
        /* A foreign owner's fault must return here, allowing our own exit. */
        CHECK(raw(1, 0x10b, 0, 0, 0, 0) > 0);
        return failure;
    }
    CHECK(child_calls == 1);
    CHECK(exchange(118, (uintptr_t)child_timer, &direct) == E_OK);
    CHECK(exchange(118, (uintptr_t)child_timer, &direct) == E_OK);
    CHECK(direct.old_handler == (uintptr_t)child_timer);
#if CONF_WITH_CUIS
    CHECK(exchange(125, old.old_handler, &direct) == EIMBA);
#endif
    return failure ? failure : handler_failure;
}

static void parent_fault(int status)
{
    (void)status;
    if (mode == 'O')
        Psigaltstack(NULL, oom_output);  /* backing this output is forced to fail */
    *fault_address = 1;
}
#endif

int callback_roundtrip_checks(const char *tail)
{
#if CONF_WITH_USER_CALLBACKS
    USER_CALLBACK_TIMER_RESULT old, direct;
    USER_CALLBACK_STACK disabled = { 0, 0, USER_CALLBACK_SS_DISABLE };
    int failure = 0;
    LONG rc;

    mode = tail[0];
    CHECK(prepare_stack() == 0);
    if (mode == 'K' || mode == '+')
        return quota_checks(mode == '+');
    if (mode == 'J' || mode == '&')
        return child_checks(mode == '&');
    if (mode == '%' || mode == 'Q' || mode == 'O') {
        CHECK(exchange(118, (uintptr_t)parent_fault, &old) == E_OK);
        if (mode == 'Q') {
            CHECK(Psigaltstack(&disabled, NULL) == E_OK);
            stack.ss_flags = USER_CALLBACK_SS_DISABLE;
            /* Keep the callback frame just below the last backed normal
             * stack page, so the entry copy must allocate a lazy page. */
            const char *const args[] = { "X32CB.TOS", "&", 0 };
            const char *const empty[] = { 0 };

            callback_lazy_exec(args[0], args, empty);
        }
        if (mode == 'O') {
            rc = raw(1, 0x48, 4096, 0, 0, 0);
            if (rc <= 0)
                return __LINE__;
            oom_output = (USER_CALLBACK_STACK *)(uintptr_t)(ULONG)rc;
        }
        rc = x32_exec_argument(0, "X32CB.TOS", "&", 0);
        /* Deferred termination is checked before this parent resumes user. */
        return __LINE__;
    }
    if (mode == 'C') {
        /* #1018: x32 has no staged Pexec modes, so no unlaunched child image
         * can hold callback or stack grants: refused before any argument. */
        CHECK(raw(1, 0x4b, PE_LOAD, (uintptr_t)"X32HELLO.TOS", (uintptr_t)"", 0) == EINVFN);
        CHECK(raw(1, 0x4b, PE_BASEPAGE, 0, (uintptr_t)"", 0) == EINVFN);
        CHECK(raw(1, 0x4b, PE_GOTHENFREE, 0, 0x10000, 0) == EINVFN);
        if (failure)
            return failure;
#if CONF_WITH_CUIS
        failure = native_old_checks();
        if (failure) return failure;
#endif
    }
    if (mode == 'I') {
        CHECK(exchange(118, (uintptr_t)parent_timer, &old) == E_OK);
        rc = x32_exec_argument(0, "X32CB.TOS", "J", 0);
        CHECK(rc == 0 && parent_calls == 1 && previous_timer);
        if (previous_timer) ((void (*)(int))(uintptr_t)previous_timer)(42);
        CHECK(parent_calls == 1);
        return failure ? failure : handler_failure;
    }
    CHECK(exchange(118, mode == 'Z' ? (uintptr_t)callback_badreturn : (uintptr_t)timer, &old) == E_OK && old.tick_ms > 0);
    if (mode == 'Y' || mode == '~') {
        /* The kernel harness drains old events before this registration.
         * Make no more syscalls: only an actual PIT IRQ can deliver it. */
        CHECK(callback_register_checks(&ticks) == 0);
        return __LINE__;
    }
    if (mode == 'Z') {
        CHECK(callback_register_checks(&ticks) == 0);
        return __LINE__;
    }
    if (mode == 'U') {
        CHECK(Psigaltstack(&disabled, NULL) == E_OK);
        stack.ss_flags = USER_CALLBACK_SS_DISABLE;
        callback_badstack();
    }
    CHECK(exchange(118, (uintptr_t)timer, &direct) == E_OK);
    CHECK(direct.old_handler == (uintptr_t)timer);
    ticks = 0;
    CHECK(callback_register_checks(&ticks) == 0);
    CHECK(ticks && !handler_failure);
    if (mode != 'C')
        return __LINE__;                 /* fault modes must not get here */
    CHECK(exchange(118, old.old_handler, &direct) == E_OK);
    CHECK(!handler_failure);
    CHECK(Psigaltstack(&disabled, NULL) == E_OK);
    CHECK(raw(1, 0x49, stack.ss_sp, 0, 0, 0) == E_OK);
    stack.ss_flags = USER_CALLBACK_SS_DISABLE;
    /* Deliver on the normal stack too, preserving its red zone and state. */
    ticks = 0;
    CHECK(exchange(118, (uintptr_t)timer, &old) == E_OK);
    ticks = 0;
    CHECK(callback_register_checks(&ticks) == 0 && ticks);
    CHECK(!handler_failure);
    return failure;
#else
    (void)tail;
    return raw(USER_CALLBACK_CLASS, USER_CALLBACK_ALTSTACK, 0, 0, 0, 0) == EINVFN ? 0 : __LINE__;
#endif
}
