/*
 * fpuctx.S - the FPU state of a process that launches another (68040, 68060)
 *
 * Copyright (C) 2026 The pTOS development team.
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

        .cpu    68040

#include "asmdefs.h"

#if CONF_WITH_USER_ASPACE

        .globl  C_SYM(m68k_fpu_save)
        .globl  C_SYM(m68k_fpu_restore)
        .globl  C_SYM(m68k_fpu_init)

        .text

/*
 * void m68k_fpu_save(struct fpuctx *ctx);
 * void m68k_fpu_restore(const struct fpuctx *ctx);
 *
 * The FPU state of a process that launches another (uspace.c): the frame of
 * FSAVE and, if the FPU was in use (the header longword of the frame is not
 * zero: the 68060 idle frame is 0x00006000), the
 * registers and the control registers.  Only called when there is an FPU.
 * The layout is struct fpuctx of uspace.c: the frame (216 bytes), the three
 * control registers, fp0-fp7.
 */
FPU_CTL = 216
FPU_REGS = 228

C_SYM(m68k_fpu_save):
#if CONF_WITH_MFASTCALL
        move.l  a0,a1
#else
        move.l  4(sp),a1
#endif
        fsave   (%a1)
        tst.l   (%a1)
        jeq     fpu_save_done            // a NULL frame: nothing in use
        fmovem.x %fp0-%fp7,FPU_REGS(%a1)
        fmovem.l %fpcr/%fpsr/%fpiar,FPU_CTL(%a1)
fpu_save_done:
        rts

C_SYM(m68k_fpu_restore):
#if CONF_WITH_MFASTCALL
        move.l  a0,a1
#else
        move.l  4(sp),a1
#endif
        tst.l   (%a1)
        jeq     fpu_restore_frame
        fmovem.x FPU_REGS(%a1),%fp0-%fp7
        fmovem.l FPU_CTL(%a1),%fpcr/%fpsr/%fpiar
fpu_restore_frame:
        frestore (%a1)
        rts

/* A NULL FRESTORE frame resets control state, but does not specify the data
 * register contents. Initialize them too before exposing a fresh user context.
 * These common 68881/040/060 operations do not need a new FPU switcher. */
C_SYM(m68k_fpu_init):
        moveq   #0,d0
        fmove.l d0,%fp0
        fmove.l d0,%fp1
        fmove.l d0,%fp2
        fmove.l d0,%fp3
        fmove.l d0,%fp4
        fmove.l d0,%fp5
        fmove.l d0,%fp6
        fmove.l d0,%fp7
        clr.l   -(sp)
        clr.l   -(sp)
        clr.l   -(sp)
        fmovem.l (sp)+,%fpcr/%fpsr/%fpiar
        rts

#endif /* CONF_WITH_USER_ASPACE */

#if CONF_WITH_USER_ASPACE && (CONF_WITH_SAVED_RETURN || CONF_WITH_USER_CALLBACKS)
        /* Unlike launcher preservation, snapshot all user registers even for
         * a NULL FSAVE image. No old kernel/peer FP registers may leak. */
        .globl C_SYM(m68k_fpu_save_complete)
C_SYM(m68k_fpu_save_complete):
#if CONF_WITH_MFASTCALL
        move.l a0,a1
#else
        move.l 4(sp),a1
#endif
        fsave (%a1)
        move.l C_SYM(mcpu),d0
        cmpi.l #60,d0
        jeq .Lsaved_fpu_060
        cmpi.l #40,d0
        jne .Lsaved_fpu_coprocessor
        tst.l (%a1)
        jeq .Lsaved_fpu_idle
        cmpi.b #0x40,(%a1)
        jeq .Lsaved_fpu_version
        cmpi.b #0x41,(%a1)
        jne .Lsaved_fpu_refuse
.Lsaved_fpu_version:
        tst.b 1(%a1)
        jne .Lsaved_fpu_refuse
        tst.w 2(%a1)
        jne .Lsaved_fpu_refuse
        jra .Lsaved_fpu_idle
.Lsaved_fpu_060:
        /* In a 68060 frame the type byte follows the exponent. */
        tst.b 2(%a1)
        jeq .Lsaved_fpu_idle
        cmpi.b #0x60,2(%a1)
        jeq .Lsaved_fpu_idle
        jra .Lsaved_fpu_refuse
.Lsaved_fpu_coprocessor:
        /* The version alone distinguishes NULL on a 68881/68882.
         * Their idle frames can also retain an exception. Admit the
         * model's exact idle length only when the BIU reports none. */
        tst.b (%a1)
        jeq .Lsaved_fpu_idle
        cmpi.b #0x1f,(%a1)
        jne .Lsaved_fpu_refuse
        move.l C_SYM(fputype),d0
        cmpi.l #0x00040000,d0
        jne .Lsaved_fpu_68882
        cmpi.b #0x18,1(%a1)
        jne .Lsaved_fpu_refuse
        btst #3,0x18(%a1)
        jne .Lsaved_fpu_idle
        jra .Lsaved_fpu_refuse
.Lsaved_fpu_68882:
        cmpi.l #0x00060000,d0
        jne .Lsaved_fpu_refuse
        cmpi.b #0x38,1(%a1)
        jne .Lsaved_fpu_refuse
        btst #3,0x38(%a1)
        jeq .Lsaved_fpu_refuse
.Lsaved_fpu_idle:
        fmovem.x %fp0-%fp7,FPU_REGS(%a1)
        fmovem.l %fpcr/%fpsr/%fpiar,FPU_CTL(%a1)
        moveq #0,d0
        rts
.Lsaved_fpu_refuse:
        /* Do not execute FMOVEM against an unadmitted pending/busy image. */
        frestore (%a1)
        moveq #-32,d0
        rts
        .globl C_SYM(m68k_fpu_restore_complete)
C_SYM(m68k_fpu_restore_complete):
#if CONF_WITH_MFASTCALL
        move.l a0,a1
#else
        move.l 4(sp),a1
#endif
        fmovem.x FPU_REGS(%a1),%fp0-%fp7
        fmovem.l FPU_CTL(%a1),%fpcr/%fpsr/%fpiar
        frestore (%a1)
        rts
#endif
