/* Native CDIS entry points, independent of the kernel's C calling convention. */
#ifndef PTOS_CDISBIND_H
#define PTOS_CDISBIND_H
#include "cdis.h"

static inline int32_t cdis_call(uint32_t op, const void *address, uint32_t size, uint32_t fd)
{
#if defined(__m68k__)
    register uint32_t d0 __asm__("d0") = CDIS_M68K_SELECTOR;
    register uint32_t d1 __asm__("d1") = op;
    register uintptr_t d2 __asm__("d2") = (uintptr_t)address;
    register uint32_t d3 __asm__("d3") = size;
    register uint32_t d4 __asm__("d4") = fd;
    __asm__ volatile ("trap #2" : "+d"(d0) : "d"(d1), "d"(d2), "d"(d3), "d"(d4)
                      : "memory", "cc");
    return (int32_t)d0;
#elif defined(__arm__)
    register uint32_t r0 __asm__("r0") = op;
    register uintptr_t r1 __asm__("r1") = (uintptr_t)address;
    register uint32_t r2 __asm__("r2") = size;
    register uint32_t r3 __asm__("r3") = fd;
    __asm__ volatile ("svc %c4" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r3), "i"(CDIS_ARM_SVC)
                      : "memory", "cc");
    return (int32_t)r0;
#elif defined(__x86_64__) && defined(__ILP32__)
    uint64_t number = ((uint64_t)CDIS_X32_CLASS << 32) | op;
    __asm__ volatile ("syscall" : "+a"(number)
                      : "D"((uint64_t)(uintptr_t)address), "S"((uint64_t)size), "d"((uint64_t)fd)
                      : "rcx", "r11", "memory", "cc");
    return (int32_t)number;
#else
#error CDIS bindings require a native pTOS ABI
#endif
}
#endif
