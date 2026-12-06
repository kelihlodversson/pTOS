/* x32 syscall transport; the shared session/geometry code is portable. */
#include "config.h"
#include "../../transport.h"
#include "gemerror.h"
#if CONF_WITH_X32_VDI
#include "vdi_service.h"
#endif
LONG aes_process_call(ULONG function)
{
    register UQUAD ax __asm__("rax") = (1ULL << 32) | function;
    __asm__ volatile ("syscall" : "+a"(ax) :: "rcx", "r11", "memory", "cc");
    return (LONG)ax;
}
LONG cuis_call(ULONG function, LONG handle)
{
    register UQUAD ax __asm__("rax") = ((UQUAD)CUIS_SERVICE_CLASS << 32) | function;
    register UQUAD di __asm__("rdi") = (QUAD)handle;
    __asm__ volatile ("syscall" : "+a"(ax) : "r"(di)
        : "rcx", "r11", "memory", "cc");
    return (LONG)ax;
}

LONG cuis_call5(ULONG function, LONG a, LONG b, LONG c, LONG d, LONG e)
{
    register UQUAD ax __asm__("rax") = ((UQUAD)CUIS_SERVICE_CLASS << 32) | function;
    register UQUAD di __asm__("rdi") = (QUAD)a;
    register UQUAD si __asm__("rsi") = (QUAD)b;
    register UQUAD dx __asm__("rdx") = (QUAD)c;
    register UQUAD r10 __asm__("r10") = (QUAD)d;
    register UQUAD r8 __asm__("r8") = (QUAD)e;
    __asm__ volatile ("syscall" : "+a"(ax)
        : "r"(di), "r"(si), "r"(dx), "r"(r10), "r"(r8)
        : "rcx", "r11", "memory", "cc");
    return (LONG)ax;
}

LONG cuis_call6(ULONG function, UQUAD a, UQUAD b, UQUAD c, UQUAD d, UQUAD e, UQUAD f)
{
    register UQUAD ax __asm__("rax") = ((UQUAD)CUIS_SERVICE_CLASS << 32) | function;
    register UQUAD di __asm__("rdi") = a, si __asm__("rsi") = b;
    register UQUAD dx __asm__("rdx") = c, r10 __asm__("r10") = d;
    register UQUAD r8 __asm__("r8") = e, r9 __asm__("r9") = f;
    __asm__ volatile ("syscall" : "+a"(ax)
        : "r"(di), "r"(si), "r"(dx), "r"(r10), "r"(r8), "r"(r9)
        : "rcx", "r11", "memory", "cc");
    return (LONG)ax;
}

LONG aes_graphics_call(ULONG function, UQUAD a, UQUAD b, UQUAD c, UQUAD d)
{
#if CONF_WITH_X32_VDI
    register UQUAD ax __asm__("rax") = ((UQUAD)VDI_SERVICE_CLASS << 32) | function;
    register UQUAD fourth __asm__("r10") = d;
    __asm__ volatile ("syscall" : "+a"(ax) : "D"(a), "S"(b), "d"(c), "r"(fourth)
        : "rcx", "r11", "memory", "cc");
    return (LONG)ax;
#else
    (void)function; (void)a; (void)b; (void)c; (void)d;
    return EINVFN;
#endif
}

UQUAD aes_memory_call(ULONG function, UQUAD argument)
{
    register UQUAD ax __asm__("rax") = (1ULL << 32) | function;
    register UQUAD di __asm__("rdi") = argument;
    __asm__ volatile ("syscall" : "+a"(ax) : "r"(di) : "rcx", "r11", "memory", "cc");
    return ax;
}

UQUAD aes_gemdos_call5(ULONG function, UQUAD a, UQUAD b, UQUAD c, UQUAD d, UQUAD e)
{
    register UQUAD ax __asm__("rax") = (1ULL << 32) | function;
    register UQUAD di __asm__("rdi") = a, si __asm__("rsi") = b, dx __asm__("rdx") = c;
    register UQUAD fourth __asm__("r10") = d;
    register UQUAD fifth __asm__("r8") = e;
    __asm__ volatile ("syscall" : "+a"(ax) : "r"(di), "r"(si), "r"(dx), "r"(fourth), "r"(fifth)
        : "rcx", "r11", "memory", "cc");
    return ax;
}

UQUAD aes_gemdos_call4(ULONG function, UQUAD a, UQUAD b, UQUAD c, UQUAD d)
{
    return aes_gemdos_call5(function,a,b,c,d,0);
}

UQUAD aes_gemdos_call(ULONG function, UQUAD a, UQUAD b, UQUAD c)
{
    return aes_gemdos_call4(function,a,b,c,0);
}

LONG aes_drive_map(void)
{
    register UQUAD ax __asm__("rax") = (13ULL << 32) | 10; /* BIOS Drvmap. */
    __asm__ volatile ("syscall" : "+a"(ax) :: "rcx", "r11", "memory", "cc");
    return (LONG)ax;
}
