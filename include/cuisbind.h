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
#endif
