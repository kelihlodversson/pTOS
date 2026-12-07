/* Native CUIS bindings shared by graphical userspace libraries. */
#ifndef PTOS_CUIS_BIND_H
#define PTOS_CUIS_BIND_H
#include "cuis.h"

#if defined(__x86_64__) && defined(__ILP32__)
static __inline__ LONG cuis_x32_syscall(ULONG service, ULONG function, UQUAD a,
                                        UQUAD b, UQUAD c, UQUAD d, UQUAD e, UQUAD f)
{
    register UQUAD ax __asm__("rax") = ((UQUAD)service << 32) | function;
    register UQUAD di __asm__("rdi") = a, si __asm__("rsi") = b;
    register UQUAD dx __asm__("rdx") = c, r10 __asm__("r10") = d;
    register UQUAD r8 __asm__("r8") = e, r9 __asm__("r9") = f;
    __asm__ volatile ("syscall" : "+a"(ax)
        : "r"(di), "r"(si), "r"(dx), "r"(r10), "r"(r8), "r"(r9)
        : "rcx", "r11", "memory", "cc");
    return (LONG)ax;
}

static __inline__ LONG cuis_x32_call(ULONG function, UQUAD a, UQUAD b, UQUAD c,
                                     UQUAD d, UQUAD e, UQUAD f)
{
    return cuis_x32_syscall(CUIS_SERVICE_CLASS,function,a,b,c,d,e,f);
}
#endif

static inline LONG cuis_native_call(ULONG function, UQUAD a, UQUAD b, UQUAD c,
                            UQUAD d, UQUAD e, UQUAD f)
{
#if defined(__arm__)
    const UQUAD arguments[6] = {a,b,c,d,e,f};
    register ULONG r0 __asm__("r0") = function;
    register const UQUAD *r1 __asm__("r1") = arguments;
    __asm__ volatile ("svc %c2" : "+r"(r0) : "r"(r1), "i"(CUIS_ARM_SVC) : "memory", "cc");
    return (LONG)r0;
#elif defined(__m68k__)
    const UQUAD arguments[6] = {a,b,c,d,e,f};
    register ULONG d0 __asm__("d0") = CUIS_M68K_SELECTOR;
    register ULONG d1 __asm__("d1") = function;
    register const UQUAD *d2 __asm__("d2") = arguments;
    __asm__ volatile ("trap #2" : "+d"(d0) : "d"(d1), "d"(d2) : "memory", "cc");
    return (LONG)d0;
#elif defined(__x86_64__) && defined(__ILP32__)
    return cuis_x32_call(function,a,b,c,d,e,f);
#else
    (void)function; (void)a; (void)b; (void)c; (void)d; (void)e; (void)f;
    return -32; /* EINVFN on hosted builds. */
#endif
}
#endif
