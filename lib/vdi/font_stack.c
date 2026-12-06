/* The native font adapter's FreeType stack.
 * Copyright (C) 2026 The pTOS development team.
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "gdos.h"

static UBYTE *ft_stack_top;

static long (*ft_call_fn)(void *);
static void *ft_call_arg;
static long ft_call_result;

/* what runs on FreeType's stack: a function of no arguments and no result,
 * the same with any calling convention, so that the switch below needs
 * to know nothing of them */
static void ft_trampoline(void)
{
    ft_call_result = ft_call_fn(ft_call_arg);
}

/*
 * switch to the stack whose top is 'top', call 'f', and switch back.  The
 * old stack pointer is kept on the new stack (m68k) or in a register the
 * callee saves (ARM, x86-64).  The clobbers are the registers a called
 * function may change under any of pTOS's calling conventions (m68k with
 * or without -mfastcall, AAPCS with hard float, SysV x86-64).
 */
static void ft_switch_and_call(UBYTE *top, void (*f)(void))
{
#if defined(__mc68000__) || defined(__mcoldfire__)
    __asm__ volatile
    (
        "move.l  %%sp,%%a0\n\t"
        "move.l  %0,%%sp\n\t"
        "move.l  %%a0,-(%%sp)\n\t"
        "jsr     (%1)\n\t"
        "move.l  (%%sp),%%sp"
    :
    : "d"(top), "a"(f)
    : "d0", "d1", "d2", "a0", "a1", "memory", "cc"
    );
#elif defined(__arm__)
    __asm__ volatile
    (
        "mov     r4, sp\n\t"
        "mov     sp, %0\n\t"
        "blx     %1\n\t"
        "mov     sp, r4"
    :
    : "r"(top), "r"(f)
    : "r0", "r1", "r2", "r3", "r4", "r12", "lr", "memory", "cc"
# ifdef __ARM_PCS_VFP
      , "d0", "d1", "d2", "d3", "d4", "d5", "d6", "d7"
#  if defined(__ARM_NEON) || defined(__ARM_NEON__)
      , "d16", "d17", "d18", "d19", "d20", "d21", "d22", "d23"
      , "d24", "d25", "d26", "d27", "d28", "d29", "d30", "d31"
#  endif
# endif
    );
#elif defined(__x86_64__)
    __asm__ volatile
    (
        "mov     %%rsp, %%rbx\n\t"
        "mov     %q0, %%rsp\n\t"
        "call    *%q1\n\t"
        "mov     %%rbx, %%rsp"
    :
    : "r"(top), "r"(f)
    : "rax", "rbx", "rcx", "rdx", "rsi", "rdi", "r8", "r9", "r10", "r11",
      "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7",
      "xmm8", "xmm9", "xmm10", "xmm11", "xmm12", "xmm13", "xmm14", "xmm15",
      "memory", "cc"
    );
#else
# error "no FreeType stack switch for this architecture"
#endif
}

/*
 * Called with the font lock held. The alternate stack also serves m68k
 * PRGs whose original stack cannot hold FreeType's renderer buffer.
 */
long vdi_ft_call(long (*fn)(void *), void *arg)
{
    if (!ft_stack_top) {
        unsigned char *stack = vdi_ft_alloc(65536 + 15);
        if (!stack) return -1;
        ft_stack_top = (void *)(((uintptr_t)stack + 65536 + 15) & ~(uintptr_t)15);
    }

    ft_call_fn = fn;
    ft_call_arg = arg;
    ft_switch_and_call(ft_stack_top, ft_trampoline);

    return ft_call_result;
}
