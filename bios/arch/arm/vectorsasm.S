/*
 * vectorsasm.S - exception vectors
 * The ARM processor has a much leaner exception vector table.
 * In order to simplify porting of the OS (and eventually TSRs hooking into)
 * interrupts, we attempt to simulate the 68k setup by performing some initial
 * decoding in the native handlers and then fetch the address of a 68-k like
 * handler from the same offsets as defined on the 68000.
 *
 * Copyright (C) 2001-2017 by the EmuTOS development team
 * Copyright (C) 2018-2026 The pTOS development team
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

#include "asmdefs.h"
#include "arch/arm/fpusave.h"

// ==== Definitions ==========================================================

        .globl  C_SYM(gemtrap)        // call VDI/AES
        .globl  C_SYM(biostrap)       // call BIOS from C
        .globl  C_SYM(xbiostrap)      // call XBIOS from C
        .globl  C_SYM(xbios_unimpl)
        .globl  C_SYM(arm_svc_unhandled)
        .extern C_SYM(any_vec)

        .globl  C_SYM(check_read_byte)
        .globl  C_SYM(int_vbl)

        .globl  C_SYM(int_illegal)
        .globl  C_SYM(int_priv)

        .globl  C_SYM(just_rts)       // really _just_bxlr
        .globl  C_SYM(just_rte)       // really _just_movspc
        .globl  C_SYM(bell)
        .globl  C_SYM(keyclick)
        .globl  C_SYM(trap_save_area)

        .globl  C_SYM(default_etv_critic)

// ==== References ===========================================================

        // TOS System variables
        .extern C_SYM(longframe)
        .extern C_SYM(vbclock)
        .extern C_SYM(frclock)
        .extern C_SYM(vblqueue)
        .extern C_SYM(swv_vec)
        .extern C_SYM(hz_200)
        .extern C_SYM(etv_timer)
        .extern C_SYM(etv_critic)
        .extern C_SYM(timer_ms)
        .extern C_SYM(v_bas_ad)

        .extern C_SYM(GSX_ENTRY)
        .extern C_SYM(blink)          // conout.c - console output

// Note: this scheme is designed to print the exception number
// for vectors 2 to 63 even if working on a 32bit address bus.
// LVL.

        .extern C_SYM(dopanic)

        .extern C_SYM(proc_lives)
        .extern C_SYM(proc_dregs)
        .extern C_SYM(proc_aregs)
        .extern C_SYM(proc_enum)
        .extern C_SYM(proc_usp)
        .extern C_SYM(proc_stk)

        .text
/*
 * _gemtrap - VDI trap dispatcher
 *
 * This functions checks for a trap-2 VDI call and jumps to the VDI dispatcher
 * then. It also provides a simple vq_gdos call and the "d0=-1" query function
 * that returns the dispatcher's address.
 *
 * Note that this function does not care about AES calls since the AES later
 * hooks into the trap-2 vector itself.
 *
 */

C_SYM(gemtrap):
        cmp     r0, #0x73               // VDI call?
        beq     2f

no_vdi:
        cmn     r0, #2                  // vq_gdos call? (r0 == -2)
#if CONF_WITH_VDI_SCALABLE_FONTS
        bne     3f
        ldr     r0, =C_SYM(vdi_gdos_id) // the built-in GDOS's id, once active
        ldr     r0, [r0]                //  (vdi/vdi_gdos.c), else 0
        cmp     r0, #0
        mvneq   r0, #1                  // not active: -2, no GDOS installed
        b       1f
3:
#else
        beq     1f                      // r0 is already -2  -  no GDOS installed
#endif

        cmn     r0, #1                  //  query for jsr:able address? (r0 == -1?)
        ldreq   r0, =C_SYM(GSX_ENTRY)         // Return address of VDI dispatcher
1:
        movs    pc, lr                  // Return from exception
2:
        // save return state onto the SVC stack
        srsfd sp!, #0x13
        // the FPU registers the kernel may change (r2 is free)
        FPU_PUSH_SCRATCH r2
        // Call VDI entry. Arguments are already in registers at the right place
        bl      C_SYM(GSX_ENTRY)
        FPU_POP_SCRATCH r2
        // return to caller with saved state on stack
        rfefd   sp!


#if CONF_WITH_USER_ASPACE
        .globl C_SYM(arm_cdis_svc)
C_SYM(arm_cdis_svc):
        srsfd   sp!, #0x13
        push    {r1-r3,ip}
        mrs     ip, spsr
        and     ip, ip, #0x1f
        cmp     ip, #0x10
        mvnne   r0, #31                 // EINVFN for supervisor callers
        bne     1f
        FPU_PUSH_SCRATCH ip
        bl      C_SYM(cdis_service)
        FPU_POP_SCRATCH ip
1:      pop     {r1-r3,ip}
        rfefd   sp!
#endif

// ==== Critical error handler functions =====================================

/*
 * (2) The default character-mode critical error handler
 *     Just returns the error code from the arguments
 */
C_SYM(default_etv_critic):
        // error code is already in r0 -- simply return
        bx      lr

/*
 * The default handler of the SVC numbers nobody installed one for
 * (tos_vec_svc[], vectors.c).  arm_dispatch_svc jumps here with the registers
 * of the caller as they were, so a frame is built the way the abort handlers
 * build theirs before any_vec() reads one: with the registers of the caller
 * left to say anything, a process that made an unknown SVC with r1 = 0 sent
 * the kernel through a null frame.  The vector number is that of the TOS trap
 * (0x80 + 4 * n); any_vec() ends a process in user mode, and is a panic
 * otherwise.
 */
C_SYM(arm_svc_unhandled):
        srsfd   sp!, #0x13
        sub     sp, sp, #4*15
        stmia   sp, {r0-r14}^
        mrs     r0, spsr
        tst     r0, #0x20               // Thumb: the SVC is the halfword before lr
        ldrneh  r0, [lr, #-2]
        ldreq   r0, [lr, #-4]
        and     r0, r0, #0xf
        mov     r0, r0, lsl #2
        add     r0, r0, #0x80
        mov     r1, sp
        sub     sp, sp, #4              // srs (8) + frame (60) leave sp 4 mod 8: pad for the AAPCS
        mov     r2, #0
        mov     r3, #0
        ldr     ip, =C_SYM(any_vec)
        blx     ip
        b       .

// ==== Trap 13 - BIOS entry point ==========================================

C_SYM(biostrap):
        // funcion number is in r0 and arguments in r1-rN
        // For normal eabi C functions, only ther first 4 args are in registers,
        // so we push r4-r11 to the stack.  r1-r3 are saved too: the C handler
        // is free to clobber them, and the caller is promised nothing but r0
        // changes (a trap wrapper tells its compiler that only the registers
        // it did not pass anything in are lost).

        // save caller return address and SPSR on stack
        srsfd sp!, #0x13

        // the FPU registers the kernel may change; ip is free.  Below the
        // argument registers pushed next, which the handler reads off the
        // stack as its fifth and later arguments
        FPU_PUSH_SCRATCH ip
        push {r1-r4}      // argument registers: a caller may keep using them
        sub  sp, sp, #4   // padding: 8 + 16 + 4 + 28 keeps sp 8-byte aligned (AAPCS)
        push {r5-r11}
#if CONF_WITH_USER_ASPACE
        mov r9, #0              // BIOS (1: XBIOS)
        mrs r10, spsr           // r10: the caller is a user process
        and r10, r10, #0x1f
        cmp r10, #0x10
        moveq r10, #1
        movne r10, #0
#endif
        mov r11, r0
        mov r0, r1
        mov r1, r2
        mov r2, r3
        mov r3, r4

        ldr     r5, =C_SYM(bios_ent)
        ldrh    r5, [r5]        // r5 is now number of entries in the table
        ldr     r4, =C_SYM(bios_vecs) // r4 is the start of the table
        b       1f

// ==== Trap 14 - XBIOS entry point =========================================

C_SYM(xbiostrap):
        // funcion number is in r0 and arguments in r1-rN
        // For normal eabi C functions, only ther first 4 args are in registers,
        // so we push the remaining ones to the stack

        // save caller return address and SPSR on stack
        srsfd sp!, #0x13

        // the FPU registers the kernel may change; ip is free.  Below the
        // argument registers pushed next, which the handler reads off the
        // stack as its fifth and later arguments
        FPU_PUSH_SCRATCH ip
        push {r1-r4}      // argument registers: a caller may keep using them
        sub  sp, sp, #4   // padding: 8 + 16 + 4 + 28 keeps sp 8-byte aligned (AAPCS)
        push {r5-r11}
#if CONF_WITH_USER_ASPACE
        mov r9, #1              // XBIOS (0: BIOS)
        mrs r10, spsr           // r10: the caller is a user process
        and r10, r10, #0x1f
        cmp r10, #0x10
        moveq r10, #1
        movne r10, #0
#endif
        mov r11, r0
        mov r0, r1
        mov r1, r2
        mov r2, r3
        mov r3, r4

        ldr     r5, =C_SYM(xbios_ent)
        ldrh    r5, [r5]         // r5 is now number of entries in the table
        ldr     r4, =C_SYM(xbios_vecs) // r4 is the start of the table

// ==== Trap 13+14 handler ==================================================

1:
        // Difference from 68k tos, is that we rely on the stack to be reentrant.
        // Another difference is that arguments are in registers, so we don't
        // need to fiddle with the stack pointer for that.

        cmp     r11,r5           // Not below the number of entries?
        movhs   r0,#0           // Return 0 when out of range
        bhs     2f

#if CONF_WITH_USER_ASPACE
        cmp     r10, #0
        beq     3f              // the kernel's own call: its pointers are the kernel's
        // a user process: look at the pointers the call is given
        push    {r0-r3}
        mov     r0, r11         // the function
        mov     r1, sp          // arguments 1-4
        add     r2, sp, #16     // the fifth and later ones, as the call reads them
        mov     r3, r9          // XBIOS?
        bl      C_SYM(bios_user_check)
        mov     ip, r0
        pop     {r0-r3}
        cmp     ip, #0
        movne   r0, ip          // refused: the result is the error
        bne     2f
3:
#endif
        ldr     ip, [r4, +r11, LSL #2]   // get the procedure's address
        blx     ip            //

#if CONF_WITH_USER_ASPACE
        cmp     r10, #0
        beq     2f
        mov     r1, r11         // what a user process is told of the result
        mov     r2, r9
        bl      C_SYM(bios_user_result_filter)
#endif

2:
#if CONF_WITH_USER_ASPACE
        mov     ip, #0          // (the address of the call is not for a user process)
#endif
        pop   {r5-r11}       // restore stacked argument registers
        add   sp, sp, #4     // ... the padding
        pop   {r1-r4}        // ... and r1-r4: only r0 (the result) is changed,
                             // as GEMDOS does (the library wrappers rely on it)
        FPU_POP_SCRATCH ip
        // return to caller with saved state on stack
        rfefd   sp!


/*
 * (X)BIOS unimplemented function handler.
 * These functions are called indirectly, ONLY from biosxbios.
 * The requested BIOS/XBIOS function number is in r11 upon entry, so we move that to r0.
 */

C_SYM(xbios_unimpl):
        mov     r0, r11
        b       C_SYM(xbios_do_unimpl) // Chain into C funcion

/*
 * _just_rts / _just_rte - we just return back to whatever dispatched the handler
 */

buggy_jit_save_registers_before_bus_error:
C_SYM(just_rts):
C_SYM(just_rte):
        bx lr

C_SYM(keyclick):
        ldr     ip, =C_SYM(kcl_hook)
        ldr     ip, [ip]
        bx      ip

// ==== Variables ============================================================

        .bss
        .balign 4

        .space    128*4           // this stack is only used by dopanic()
panic_stack:



// ===========================================================================
// ==== End ==================================================================
// ===========================================================================
