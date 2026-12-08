/*
 * vectors.c - exception vectors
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

#include "config.h"
#include "portab.h"
#include "biosext.h"
#include "bios.h"
#include "tosvars.h"
#include "ikbd.h"
#include "iorec.h"
#include "vectors.h"
#include "vt52.h"
#include "kprint.h"
#include "asm.h"
#include "xbios.h"
#include "sound.h"
#include "mfp.h"
#include "fpoll_kernel.h"
#if defined(MACHINE_VIRT_ARM) && CONF_WITH_VIRTIO_GPU && CONF_WITH_CDIS_SURFACES && CONF_WITH_CUIS
#include "../../../aes/cuis_input.h"
#endif
#if CONF_WITH_PREEMPTION
#include "ksched.h"
#endif
#if CONF_WITH_USER_CALLBACKS
#include "../../../bdos/user_callback.h"
#endif

// ==== Definitions ==========================================================


// ==== References ===========================================================

// TOS System variables
volatile LONG vbclock; /* not in tosvars.h -- defined here since this is its
                         * only writer; also read by bdos/ssystem.c's
                         * Ssystem(S_GETLVAL/S_SETLVAL) lookup table */
extern void (*etv_timer)(int);
extern const UWORD bios_ent;
extern const UWORD xbios_ent;
extern const PFLONG bios_vecs[];
extern const PFLONG xbios_vecs[];

typedef struct {
    ULONG reg[13];
    ULONG user_sp;
    ULONG user_lr;
    ULONG* user_pc;
    ULONG spsr;
} exception_frame_t;

void any_vec(int vector_addr, exception_frame_t* stack_frame, ULONG fsr, ULONG far);
extern void arm_svc_unhandled(void);   /* vectorsasm.S */

#if CONF_WITH_HIGHER_HALF
/*
 * A higher-half kernel has nothing at the low addresses where the TOS vector
 * table and the crash page of the system variables are on m68k, and it does
 * not keep a table of 256 vectors for the sake of the 62 that an m68k has:
 * the ARM exception handlers (startup.S) dispatch to a handful of them, and
 * those are ordinary variables.  The crash page is made of ordinary
 * variables too (tosvars.ld).  The native exception table (VBAR) is in
 * startup.S.
 *
 * The TOS vector numbers that mean something on ARM, with their m68k
 * addresses (Setexc() takes the number, address / 4):
 *   0x08 bus error: here the prefetch abort   0x0c address error: data abort
 *   0x10 illegal instruction: undefined       0x28 Line-A
 *   0x80 + 4 * n   TRAP #n, reached by SVC n  (n = 1 GEMDOS, 2 GEM, 13, 14)
 * Any other vector does not exist: Setexc() of it does nothing and returns 0.
 */
PFVOID tos_vec_prefetch, tos_vec_data, tos_vec_undef, tos_vec_linea;
PFVOID tos_vec_svc[16];

LONG proc_lives;
LONG proc_dregs[16];                    /* proc_aregs is the second half */
LONG proc_enum;
LONG proc_usp;
UWORD proc_stk[32];

volatile PFVOID *vector_address(ULONG address)
{
    static volatile PFVOID none;

    switch (address)
    {
    case 0x08: return &tos_vec_prefetch;
    case 0x0c: return &tos_vec_data;
    case 0x10: return &tos_vec_undef;
    case 0x28: return &tos_vec_linea;
    }
    if (address >= 0x80 && address < 0x80 + 4 * ARRAY_SIZE(tos_vec_svc))
        return &tos_vec_svc[(address - 0x80) / 4];
    none = NULL;                        /* no such vector: reads 0, a set is lost */
    return &none;
}

void init_exc_vec(void)
{
    int i;

    proc_lives = 0;
    tos_vec_prefetch = tos_vec_data = tos_vec_undef = tos_vec_linea = (PFVOID)any_vec;
    for (i = 0; i < (int)ARRAY_SIZE(tos_vec_svc); i++)
        tos_vec_svc[i] = (PFVOID)arm_svc_unhandled;
}

void init_user_vec(UWORD first_boot)
{
    MAYBE_UNUSED(first_boot);
}
#else
volatile PFVOID *vector_address(ULONG address)
{
    return (volatile PFVOID *)address;
}

/* basically initialize the 62 exception vectors. */
void init_exc_vec(void)
{
    volatile ULONG* vector_addr = (ULONG*)0x8;
    int i;
    proc_lives = 0;
    for(i=0; i<62; i++)
    {
        *(vector_addr++) = (ULONG)any_vec;
    }
}

void init_user_vec(UWORD first_boot)
{
    volatile ULONG* vector_addr = (ULONG*)0x100;
    int i;
    MAYBE_UNUSED(first_boot);
    for(i=0; i<192; i++)
    {
        *(vector_addr++) = (ULONG)any_vec;
    }

}
#endif

/*
 * int_vbl - Int 0x70 - VBL interrupt
 *
 * no video resolution change is done.
 */
void int_vbl(void)
{
    int i;
    PFVOID* vbl_list;
    frclock++; // increase num of happened ints
    if(!(--vblsem)) // check vbl semaphore (TODO: non-atomic)
    {
        vbclock++;
        blink();
#if CONF_WITH_FDC
        flopvbl();
#endif
        // vblqueue handling
        vbl_list = (PFVOID*)vblqueue;
        if(vbl_list)
        {
            for(i = 0; i<nvbls; i++)
            {
                if(vbl_list[i])
                {
                    vbl_list[i]();
                }
            }
        }
    }
    vblsem++; // release vbl semaphore (TODO: non-atomic)
}

// VBL source seam, declared in vectors.h.  Defaults to int_vbl(), so
// machines with no real vsync source (virt-arm) are unaffected; raspi
// points it at raspi_vbl_fallback() (bios/raspi_vsync.c) when
// CONF_WITH_RASPI_VSYNC_IRQ is on.
void (*timer_vbl_hook)(void) = int_vbl;

// ==== Timer C interrupt handler ============================================
// Machine-independent: every ARM machine's periodic tick (raspi's system /
// generic timer, virt's generic timer) ends up here through vector_5ms.
void int_timerc(void)
{
#if CONF_WITH_PREEMPTION
    ksched_preempt_tick();
#endif
    hz_200++;
#if CONF_WITH_FPOLL_TIME64
    fpoll_tick();
#endif
#if defined(MACHINE_VIRT_ARM) && CONF_WITH_VIRTIO_GPU && CONF_WITH_CDIS_SURFACES && CONF_WITH_CUIS
    /* Compose one bounded strip per 5 ms tick. Submit completed updates
     * through the ordinary VBL queue. */
    cuis_compose_tick();
#endif
    // rotate left, as m68k's rol.w: unsigned, or the sign bit smears in and
    // the sieve ends up 0xffff, making every call the "4th" one (200 Hz VBL,
    // AES timer and key repeat)
    timer_c_sieve = (WORD)(((UWORD)timer_c_sieve << 1) | ((UWORD)timer_c_sieve >> 15));
    if (timer_c_sieve & 4) // If the highest bit in any nybble is 1, we are in the 4th call
    {
        kb_timerc_int();
#       if CONF_WITH_YM2149
            sndirq();   // dosound support
#       endif
        // Fake vbl interrupt every 4 timer_c calls (50Hz), unless the
        // hook has been pointed at a real vsync source's fallback.
        timer_vbl_hook();

        etv_timer(timer_ms);
#if CONF_WITH_USER_CALLBACKS
        user_callback_timer_tick(timer_ms);
#endif
    }
}

// A side effect of that we are using a dispatch routine to calculate the correct
// vector number, the r0 register should contain the (simulated) vector address.
#if CONF_WITH_USER_ASPACE
/* bdos/proc.c: ends the process that is running, and resumes its launcher */
extern void proc_fault(const char *cause, UQUAD code, UQUAD address, UQUAD pc, UQUAD sp) NORETURN;
#include "../../../bdos/kproc.h"
#if CONF_WITH_MULTITHREADING
#include "ksched.h"
#endif
extern PD *run;
/* Preserve architecture fault kind before proc_fault's generic fallback.
 * Native scheduling owns per-THREAD intent until final PROCESS completion. */
static void note_process_fault(WORD signal)
{
#if CONF_WITH_MULTITHREADING
    ksched_fault(run, signal);
#else
    kproc_note_fault(run, signal);
#endif
}

/* bdos/arch/arm/uspace.c: lazy pages (see there for the answers) */
extern int arm_demand_page(ULONG address, ULONG fsr, int fetch);
#endif

void any_vec(int vector_addr, exception_frame_t* stack_frame, ULONG fsr, ULONG far)
{
    int i;

#if CONF_WITH_USER_ASPACE
    /*
     * A fault in a process in user mode is the process's own: it ends, and
     * its launcher goes on, instead of the machine stopping (only a fault of
     * the kernel is fatal).  The exception left the interrupts off, and the
     * launcher may be the kernel, which has nothing else to turn them on.
     */
    if ((stack_frame->spsr & 0x1f) == 0x10)
    {
        const char *cause;

        switch (vector_addr >> 2)
        {
        case 2:  cause = "prefetch abort"; break;
        case 3:  cause = "data abort"; break;
        case 4:  cause = "undefined instruction"; break;
        default: cause = "exception"; break;
        }
        __asm__ volatile ("cpsie i" : : : "memory");
#if CONF_WITH_USER_PAGE_FAULTS
        /* a page of its lazy memory that is not there (or a write to a private
         * copy of a file page): back it, and the instruction runs again */
        if ((vector_addr >> 2) == 2 || (vector_addr >> 2) == 3)
        {
            int answer = arm_demand_page(far, fsr, (vector_addr >> 2) == 2);

            if (answer == 1)
                return;
            if (answer == 2) {
                note_process_fault(9);
                proc_fault("no physical page left", fsr, far,
                           (UQUAD)(ULONG)stack_frame->user_pc, (UQUAD)stack_frame->user_sp);
            }
            if (answer == 3) {
                note_process_fault(10);
                proc_fault("file mapping I/O error", fsr, far,
                           (UQUAD)(ULONG)stack_frame->user_pc, (UQUAD)stack_frame->user_sp);
            }
        }
#endif
        if ((vector_addr >> 2) == 4) note_process_fault(4);
        proc_fault(cause, fsr, far, (UQUAD)(ULONG)stack_frame->user_pc,
                   (UQUAD)stack_frame->user_sp);
    }
#endif
    cpsr_id(); // Disable interrupts
    for(i = 0; i<12; i++)
    {
        proc_dregs[i] = stack_frame->reg[i];
    }
    proc_usp = stack_frame->user_sp;
    proc_dregs[12] = stack_frame->user_lr;

    proc_enum = vector_addr >> 2;
    struct {
        ULONG fsr;
        ULONG far;
        ULONG* pc;
        ULONG spsr;
    } *s = (void*)proc_stk;
    s->fsr = fsr;
    s->far = far;
    s->pc =stack_frame->user_pc;
    s->spsr =stack_frame->spsr;

    proc_lives = 0x12345678;

    // Note we assume the stack is okay here as we've already been reading from it
    dopanic("dummy"); // The printf arguments are not used when proc_enum anbd proc_lives are set
}
