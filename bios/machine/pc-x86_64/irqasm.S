/*
 * irqasm.S - x86-64 device-IRQ entry stubs (#335)
 *
 * Mirrors bios/arch/x86_64/isr.S's own stub/trampoline shape (see its
 * detailed comments on the stack layout and alignment invariants), but
 * for the three PIC-remapped device-IRQ vectors this machine actually
 * handles (bios/machine/pc-x86_64/pic.h) rather than the 32 CPU
 * exceptions -- and, unlike that file's trampoline, this one returns:
 * a device IRQ is routine, expected, and recoverable, not a fatal
 * condition to dump and hang on.
 *
 * Copyright (C) 2025-2026 The pTOS development team.
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

#include "config.h"
#ifndef MACHINE_PC_X86_64
#error This file must only be compiled for the pc-x86_64 machine
#endif

#include "asmdefs.h"
#include "arch/x86_64/irqframe.h"

        .text

/*
 * Hardware interrupts never push an error code (Intel SDM Vol 3A 6.15),
 * so every stub here pushes a dummy 0 first -- exactly isr_noerr's own
 * idiom (isr.S) -- then the vector number, before falling into the
 * common trampoline. The CPU's own pushes (RIP, CS, RFLAGS, RSP, SS --
 * 40 bytes, always, per isr.S's own comment on IA-32e mode) leave
 * %rsp % 16 == 8 at the point this stub's first push executes; the dummy
 * and the vector (16 bytes together) leave that unchanged at 8, which is
 * what lets the trampoline's own 15 register pushes (120 bytes, itself
 * only 8 mod 16) land on 16-byte alignment for its call below -- see
 * isr.S's own comment on the identical arithmetic. A stub that pushed
 * only the vector (8 bytes, as this one first shipped) would instead
 * flip that same starting point to 16-byte-aligned *before* the 120-byte
 * push, landing the call 8 bytes short of what the ABI requires there --
 * invisible to plain GP-register code, but a #GP the moment any callee
 * (kprintf's variadic prologue spilling %xmm0-7 via movaps, in
 * particular) executes a 16-byte-aligned SSE store relative to it. The
 * dummy is discarded, along with the vector, once the trampoline is done
 * (see its own tail comment).
 */
.macro irq_stub num
        .globl  C_SYM(x86_64_irq\num)
C_SYM(x86_64_irq\num):
        push    $0
        push    $\num
        jmp     x86_64_irq_common
.endm

        irq_stub 32     /* IRQ0  timer (PIT channel 0) */
        irq_stub 33     /* IRQ1  PS/2 keyboard */
        irq_stub 36     /* IRQ4  COM1 */
        irq_stub 44     /* IRQ12 PS/2 mouse (aux port) */

/*
 * Common trampoline: save every GP register the C ABI doesn't already
 * guarantee callee-saved (same 15-register set isr.S's own trampoline
 * saves, for the same reason -- an IRQ can interrupt absolutely any
 * code, including mid-computation kernel code with live values in any
 * of them), call x86_64_pc_irq_dispatch(vector) per the SysV AMD64 ABI
 * (first integer argument in %rdi), then unwind and iretq back to
 * wherever this interrupted -- unlike isr.S's own trampoline, this one
 * is expected to return, every time.
 *
 * Stack alignment: see irq_stub's own comment -- its dummy+vector pushes
 * leave %rsp % 16 == 8, and the 15 register pushes below (120 bytes, itself
 * 8 mod 16) bring that to %rsp % 16 == 0 at the call, exactly what the ABI
 * requires there.
 */
x86_64_irq_common:
        push    %rax
        push    %rbx
        push    %rcx
        push    %rdx
        push    %rsi
        push    %rdi
        push    %rbp
        push    %r8
        push    %r9
        push    %r10
        push    %r11
        push    %r12
        push    %r13
        push    %r14
        push    %r15

        mov     (X86_IRQ_VECTOR-X86_IRQ_FX_BYTES)(%rsp), %rdi   /* the vector number, pushed by the stub,
                                   * now 15 registers (120 bytes) below the
                                   * current %rsp -- read while that offset
                                   * is still this simple, before the FPU/
                                   * SSE area below moves %rsp again */

        /*
         * An IRQ can land in the middle of any code, including a live
         * floating-point/SSE computation (the SysV ABI has no callee-
         * saved xmm registers at all, so a call boundary in the
         * interrupted code's own logic offers no protection here) or an
         * x32 userspace process using the FPU -- and this file's own
         * dispatch chain already demonstrably reaches code that touches
         * %xmm0-7 itself (kprintf's variadic prologue, per irq_stub's
         * own comment on the alignment bug that first surfaced it).
         * FXSAVE/FXRSTOR cover x87/MMX/SSE state in one instruction pair
         * and need only a 512-byte, 16-byte-aligned buffer -- %rsp is
         * exactly 16-aligned right here (the 15 pushes above brought it
         * from irq_stub's own 8-mod-16 starting point to 0 mod 16, see
         * its comment), and 512 is itself a multiple of 16, so reserving
         * it here disturbs neither that alignment nor the call below's.
         * bios/arch/x86_64/processor.c's own comment on UEFI already
         * leaving CR0/CR4 configured for SSE is why this can run with no
         * separate FPU-enable step of its own.
         */
        sub     $X86_IRQ_FX_BYTES, %rsp
        fxsave  (%rsp)

        cld     /* see isr.S's own comment: the ABI requires DF clear at
                 * any C call boundary, and an IRQ can interrupt code
                 * that had set it */

#if CONF_WITH_MULTITHREADING && CONF_WITH_USER_ASPACE
        /* Capture BEFORE dispatch/callback code changes live scratch state.
         * The original frame remains authoritative. Test kernels may
         * round-trip a fresh owned image here, before callbacks/dispatch. */
        mov     %rsp, %rdi
        call    C_SYM(x86_64_capture_user_irq)
        mov     X86_IRQ_VECTOR(%rsp), %rdi
#endif
        call    C_SYM(x86_64_pc_irq_dispatch)
#if CONF_WITH_CUIS && CONF_WITH_CDIS_SURFACES
        testb   $3, X86_IRQ_CS(%rsp)
        jz      2f
        call    C_SYM(cuis_compose_tick)
2:
#endif

#if CONF_WITH_USER_CALLBACKS
        /* The PIC has been acknowledged. Only a user interruption is a
         * safe point: a kernel IRQ may have interrupted an allocator. */
        testb   $3, X86_IRQ_CS(%rsp)    /* frame->cs = 512 + 144 */
        jz      1f
        movq    X86_IRQ_RSP(%rsp), %rdi  /* frame->rsp = 512 + 160 */
        movl    $1, %esi         /* User IRQ boundaries allow deferred hooks. */
        call    C_SYM(user_callback_return_work)
1:
#endif

#if CONF_WITH_IRQ_RESTART
        /* Verified outer USER-return checkpoint: handlers and callback work
         * have unwound and PIC ACK is complete. Kernel IRQs remain ordinary. */
        mov     %rsp, %rdi
        call    C_SYM(x86_64_restart_user_irq)
#endif
        fxrstor (%rsp)
        add     $X86_IRQ_FX_BYTES, %rsp

        pop     %r15
        pop     %r14
        pop     %r13
        pop     %r12
        pop     %r11
        pop     %r10
        pop     %r9
        pop     %r8
        pop     %rbp
        pop     %rdi
        pop     %rsi
        pop     %rdx
        pop     %rcx
        pop     %rbx
        pop     %rax

        add     $16, %rsp  /* discard the vector number and irq_stub's
                             * dummy padding push */
        iretq
