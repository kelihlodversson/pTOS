/*
 * kprint.c - our own printf variants (mostly for debug purposes)
 *
 * Copyright (C) 2001-2025 The EmuTOS development team
 *
 * Authors:
 *  MAD     Martin Doering
 *  LVL     Laurent Vogel
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

#include "emutos.h"
#include "bios.h"
#include "biosext.h"
#include <stdarg.h>
#include "doprintf.h"
#include "nls.h"
#include "console_state.h"
#include "cdis_console.h"
#include "vt52.h"
#include "conout.h"
#include "tosvars.h"
#include "natfeat.h"
#include "processor.h"
#include "chardev.h"
#include "serport.h"
#include "asm.h"
#include "vectors.h"
#include "super.h"      /* for Super() and SuperToUser() */
#include "../bdos/bdosstub.h"
#include "ikbd.h"
#include "midi.h"
#include "amiga.h"

#define DISPLAY_INSTRUCTION_AT_PC   0   /* set to 1 for extra info from dopanic() */
#define DISPLAY_STACK               0   /* set to 1 for extra info from dopanic() */

#if STONX_NATIVE_PRINT

/* external declarations from kprintasm.S */

void printout_stonx(const char *str);   /* defined in kprintasm.S */

/* this variable is filled by stonx_kprintf_init() */
int stonx_kprintf_available;

#endif /* STONX_NATIVE_PRINT */

/*==== cprintf - do formatted string output direct to the console ======*/

static void cprintf_outc(int c)
{
    /* add a CR to Unix LF for VT52 convenience */
    if ( c == '\n')
        bconout2(2,'\r');

    bconout2(2,c);
}

static int vcprintf(const char *fmt, va_list ap)
{
    return doprintf(cprintf_outc, fmt, ap);
}

int cprintf(const char *RESTRICT fmt, ...)
{
    int n;
    va_list ap;
    va_start(ap, fmt);
    n = vcprintf(fmt, ap);
    va_end(ap);
    return n;
}


/*==== kprintf - do formatted output to the port/emulator ======*/

#if MIDI_DEBUG_PRINT
static void kprintf_outc_midi(int c)
{
    /* Raw terminals usually require CRLF */
    if (c == '\n')
        bconout3(3,'\r');

    bconout3(3,c);
}
#endif

#if RS232_DEBUG_PRINT
static void kprintf_outc_rs232(int c)
{
    /* Raw terminals usually require CRLF */
    if (c == '\n')
        bconout1(1,'\r');

    bconout1(1,c);
}
#endif

#if SCC_DEBUG_PRINT
static void kprintf_outc_sccB(int c)
{
    /* Raw terminals usually require CRLF */
    if (c == '\n')
        bconoutB(1,'\r');

    bconoutB(1,c);
}
#endif

#if CARTRIDGE_DEBUG_PRINT
#define CARTRIDGE_ROM3 0xFB0000ul
static void kprintf_outc_cartridge(int c)
{
    /*
     * Force a read from the cartridge port encoding the character
     * into address lines A8-A1.
     */
    (void)(*((volatile short*)(CARTRIDGE_ROM3 + ((c & 0xFF)<<1))));
}
#endif

#if DETECT_NATIVE_FEATURES
static void kprintf_outc_natfeat(int c)
{
    char buf[2];
    buf[0] = c;
    buf[1] = 0;
    nfStdErr(buf);
}
#endif

#if STONX_NATIVE_PRINT
static void kprintf_outc_stonx(int c)
{
    char buf[2];
    buf[0] = c;
    buf[1] = 0;
    printout_stonx(buf);
}
#endif

#if COLDFIRE_DEBUG_PRINT
static void kprintf_outc_coldfire_rs232(int c)
{
    /* Raw terminals usually require CRLF */
    if ( c == '\n')
        coldfire_rs232_write_byte('\r');

    coldfire_rs232_write_byte((char)c);
}
#endif

static int vkprintf(const char *fmt, va_list ap)
{
#if CONSOLE_DEBUG_PRINT
    if (boot_status&CHARDEV_AVAILABLE) {    /* no console, no message */
        int rc;
        char *stacksave = NULL;

        if (boot_status&DOS_AVAILABLE)  /* if Super() is available, */
            if (!Super((void *)1L))     /* check for user state.    */
                stacksave = (char *)Super(0L);  /* if so, switch to super   */
        rc = doprintf(cprintf_outc, fmt, ap);
        if (stacksave)                  /* if we switched, */
            SuperToUser(stacksave);     /* switch back.    */
        return rc;
    }
#endif

#if RS232_DEBUG_PRINT
    if (boot_status&RS232_AVAILABLE) {  /* no RS232, no message */
        int rc;
        char *stacksave = NULL;

        if (boot_status&DOS_AVAILABLE)  /* if Super() is available, */
            if (!Super((void *)1L))     /* check for user state.    */
                stacksave = (char *)Super(0L);  /* if so, switch to super   */
        rc = doprintf(kprintf_outc_rs232, fmt, ap);
        if (stacksave)                  /* if we switched, */
            SuperToUser(stacksave);     /* switch back.    */
        return rc;
    }
#endif

#if SCC_DEBUG_PRINT
    if (boot_status&SCC_AVAILABLE) {    /* no SCC, no message */
        int rc;
        char *stacksave = NULL;

        if (boot_status&DOS_AVAILABLE)  /* if Super() is available, */
            if (!Super((void *)1L))     /* check for user state.    */
                stacksave = (char *)Super(0L);  /* if so, switch to super   */
        rc = doprintf(kprintf_outc_sccB, fmt, ap);
        if (stacksave)                  /* if we switched, */
            SuperToUser(stacksave);     /* switch back.    */
        return rc;
    }
#endif

#if COLDFIRE_DEBUG_PRINT
    return doprintf(kprintf_outc_coldfire_rs232, fmt, ap);
#endif

#if MIDI_DEBUG_PRINT
    /* use midi port instead of other native debug capabilities */
    if (boot_status&MIDI_AVAILABLE) {   /* no MIDI, no message */
        int rc;
        char *stacksave = NULL;

        if (boot_status&DOS_AVAILABLE)  /* if Super() is available, */
            if (!Super((void *)1L))     /* check for user state.    */
                stacksave = (char *)Super(0L);  /* if so, switch to super   */
        rc = doprintf(kprintf_outc_midi, fmt, ap);
        if (stacksave)                  /* if we switched, */
            SuperToUser(stacksave);     /* switch back.    */
        return rc;
    }
#endif

#if CARTRIDGE_DEBUG_PRINT
    return doprintf(kprintf_outc_cartridge, fmt, ap);
#endif

#if CONF_WITH_UAE
    if (has_uaelib) {
        return doprintf(kprintf_outc_uae, fmt, ap);
    }
#endif

#if DETECT_NATIVE_FEATURES
    if (is_nfStdErr()) {
        return doprintf(kprintf_outc_natfeat, fmt, ap);
    }
#endif

#if STONX_NATIVE_PRINT
    if (stonx_kprintf_available) {
        return doprintf(kprintf_outc_stonx, fmt, ap);
    }
#endif

    /* let us hope nobody is doing 'pretty-print' with kprintf by
     * printing stuff till the amount of characters equals something,
     * for it will generate an endless loop if return value is zero!
     */
    return 0;
}


int kprintf(const char *RESTRICT fmt, ...)
{
    int n;
    va_list ap;
    va_start(ap, fmt);
    n = vkprintf(fmt, ap);
    va_end(ap);
    return n;
}

/*==== kcprintf - do both cprintf and kprintf ======*/

int vkcprintf(const char *fmt, va_list ap)
{
  va_list ap2;
  int n;

  /*
   * Passing the same va_list to two consecutive doprintf() calls is only
   * safe on an arch where va_list decays to a plain pointer, copied by
   * value into each callee (m68k, ARM): the callee's own va_arg() walk
   * advances its private copy, leaving the caller's ap untouched. Where
   * va_list is itself an array-of-struct (x86-64's SysV ABI), passing it
   * "by value" passes a pointer to that same struct, so vkprintf()'s
   * va_arg() calls consume it for real; vcprintf() would then read
   * whatever comes after the last argument vkprintf() consumed. va_copy()
   * is the portable fix on every arch, not just the ones where the bug
   * would otherwise be silent.
   */
  va_copy(ap2, ap);
  vkprintf(fmt, ap2);
  va_end(ap2);
  n = vcprintf(fmt, ap);
  return n;
}

int kcprintf(const char *RESTRICT fmt, ...)
{
    int n;
    va_list ap;
    va_start(ap, fmt);
    n = vkcprintf(fmt, ap);
    va_end(ap);
    return n;
}

#if CONF_WITH_ASSERT

/*==== doassert ======*/

void doassert(const char *file, long line, const char *func, const char *text)
{
    kprintf("assert failed in %s:%ld (function %s): %s\n", file, line, func, text);
}

#endif /* CONF_WITH_ASSERT */

/*==== dopanic - display information found in 0x380 and attempt to recover ======*/

static const char *const exc_messages[] = {
    "", /* Reset: Initial SSP */
    "", /* Reset: Initial PC */
#ifdef __arm__
    "Prefetch Abort",
    "Data Abort",
#else
#ifdef __mcoldfire__
    "Access Error",
#else
    "Bus Error",
#endif
    "Address Error",
#endif
    "Illegal Instruction",
    "Zero Divide",
    "CHK Instruction",
    "TRAPV Instruction",
    "Privilege Violation",
    "Trace",
    "Line A Emulator",
    "Line F Emulator"
};

void dopanic(const char *fmt, ...)
{
    UWORD *pc = NULL;
    BOOL wrap;
    const char *start;
    UWORD sr;

    MAYBE_UNUSED(sr);

    cdis_console_emergency();
    /* hide cursor, new line, new line */
    cprintf("\033f\033v\n\n");
    /* TODO use sane screen settings (color, address) */

    if (proc_lives != 0x12345678) {
        kcprintf("No saved info in dopanic: halted\n");
        halt();
    }
    if (proc_enum == 0) { /* Call to panic(const char *fmt, ...) */
        struct {
            UWORD *pc;
        } *s = (void *)proc_stk;

        va_list ap;
        kcprintf("Panic: ");    /* as the exceptions below: tools/run-hatari-tests.py */
        va_start(ap, fmt);
        vkcprintf(fmt, ap);
        va_end(ap);

        pc = s->pc;
        sr = 0x2700; /* was already set in panic(); too late to get original value */

        /* (unsigned long), not (ULONG): s->pc is a real pointer stored
         * by panic() (via __builtin_return_address(0)), and %08lx
         * already expects native-width unsigned long -- ULONG (always
         * 32-bit) would truncate a genuine higher-half x86-64 address
         * before this ever prints it, defeating the diagnostic for
         * exactly the addresses this port's own panics need to show.
         * A no-op on m68k/ARM, where long and LONG are the same width. */
        kcprintf("pc=%08lx\n",
                 (unsigned long)s->pc);
#ifdef __arm__
    } else {
        /* field order must match any_vec()'s local struct in
         * bios/arch/arm/vectors.c, which is what actually wrote this
         * frame to proc_stk: fsr first, then far.
         */
        struct {
            ULONG fsr;
            ULONG far;
            ULONG* pc;
            ULONG spsr;
        } *s = (void*)proc_stk;

        pc = (UWORD*)s->pc;
        sr = s->spsr;

        if (proc_enum >= 2 && proc_enum < ARRAY_SIZE(exc_messages)) {
            kcprintf("Panic: %s\n",
                     exc_messages[proc_enum]);
        } else {
            kcprintf("Panic: Exception number %d\n",
                     (int) proc_enum);
        }

        ULONG control;
        extern long start_in_hyp;
        asm volatile ("mrc p15, 0, %0, c1, c0,  0" : "=r" (control));
        kcprintf("fsr=%08lx far=%08lx sctrl=%08lx\n",
                 s->fsr, s->far, control);
        kcprintf("spsr=%08lx pc=%08lx hyp boot=%3s\n",
                 s->spsr, (ULONG)s->pc, start_in_hyp?"yes":"no");

    }
#elif defined(__mcoldfire__)
    } else {
        /* On ColdFire, the exception frame is the same for all exceptions. */
        struct {
            UWORD format_word;
            UWORD sr;
            UWORD *pc;
        } *s = (void *)proc_stk;

        pc = s->pc;
        sr = s->sr;

        if (proc_enum >= 2 && proc_enum < ARRAY_SIZE(exc_messages)) {
            kcprintf("Panic: %s\n",
                     exc_messages[proc_enum]);
        } else {
            kcprintf("Panic: Exception number %d\n",
                     (int) proc_enum);
        }

        kcprintf("fw=%04x (fmt=%d vec=%d fault=%d)\n",
                 s->format_word,
                 (s->format_word & 0xf000) >> 12,
                 (s->format_word & 0x03fc) >> 2,
                 (s->format_word & 0x0c00) >> 8 | (s->format_word & 0x0003));
        kcprintf("sr=%04x pc=%08lx\n",
                 s->sr, (ULONG)s->pc);
    }
#else
    } else if (mcpu == 0 && (proc_enum == 2 || proc_enum == 3)) {
        /* 68000 Bus or Address Error */
        struct {
            UWORD misc;
            UBYTE *address;
            UWORD opcode;
            UWORD sr;
            UWORD *pc;
        } *s = (void *)proc_stk;

        pc = s->pc;
        sr = s->sr;

        kcprintf("Panic: %s\n",
                 exc_messages[proc_enum]);
        kcprintf("misc=%04x opcode=%04x\n",
                 s->misc, s->opcode);
        kcprintf("addr=%08lx sr=%04x pc=%08lx\n",
                 (unsigned long)s->address, s->sr, (unsigned long)s->pc);
#if CONF_WITH_ADVANCED_CPU
    } else if (mcpu == 10 && (proc_enum == 2 || proc_enum == 3)) {
        /* 68010 Bus or Address Error */
        struct {
            UWORD sr;
            UWORD *pc;
            UWORD format_word;
            UWORD special_status_word;
            UBYTE *fault_address;
            UWORD unused_reserved_1;
            UWORD data_output_buffer;
            UWORD unused_reserved_2;
            UWORD data_input_buffer;
            UWORD unused_reserved_3;
            UWORD instruction_input_buffer;
            /* ... 29 words in the stack frame, but only 16 ones saved */
        } *s = (void *)proc_stk;

        pc = s->pc;
        sr = s->sr;

        kcprintf("Panic: %s\n",
                 exc_messages[proc_enum]);
        kcprintf("fw=%04x ssw=%04x\n",
                 s->format_word, s->special_status_word);
        kcprintf("addr=%08lx sr=%04x pc=%08lx\n",
                 (ULONG)s->fault_address, s->sr, (unsigned long)s->pc);
    } else if ((mcpu == 20 || mcpu == 30) && (proc_enum == 2 || proc_enum == 3)) {
        /* 68020/68030 Bus or Address Error */
        struct {
            UWORD sr;
            UWORD *pc;
            UWORD format_word;
            UWORD internal_register;
            UWORD special_status_register;
            UWORD instruction_pipe_stage_c;
            UWORD instruction_pipe_stage_b;
            UBYTE *data_cycle_fault_address;
            UWORD internal_register_1;
            UWORD internal_register_2;
            UBYTE *data_output_buffer;
            UWORD internal_register_3;
            UWORD internal_register_4;
        } *s = (void *)proc_stk;

        pc = s->pc;
        sr = s->sr;

        kcprintf("Panic: %s\n",
                 exc_messages[proc_enum]);
        kcprintf("fw=%04x ir=%04x ssr=%04x\n",
                 s->format_word, s->internal_register, s->special_status_register);
        kcprintf("addr=%08lx sr=%04x pc=%08lx\n",
                 (ULONG)s->data_cycle_fault_address, s->sr, (unsigned long)s->pc);
    } else if (mcpu == 40 && proc_enum == 2) {
        /* 68040 Bus Error */
        struct {
            UWORD sr;
            UWORD *pc;
            UWORD format_word;
            UBYTE *effective_address;
            UWORD special_status_word;
            UWORD wb3s, wb2s, wb1s;
            UBYTE *fault_address;
            /* ... 30 words in the stack frame, but only 16 ones saved */
        } *s = (void *)proc_stk;

        pc = s->pc;
        sr = s->sr;

        kcprintf("Panic: %s\n",
                 exc_messages[proc_enum]);
        kcprintf("fw=%04x ea=%08lx ssw=%04x\n",
                 s->format_word, (ULONG)s->effective_address, s->special_status_word);
        kcprintf("addr=%08lx sr=%04x pc=%08lx\n",
                 (ULONG)s->fault_address, s->sr, (unsigned long)s->pc);
    } else if ((mcpu == 40 && proc_enum == 3)
               || (mcpu == 60 && (proc_enum == 2 || proc_enum == 3))) {
        /* 68040 Address Error, or 68060 Bus or Address Error */
        struct {
            UWORD sr;
            UWORD *pc;
            UWORD format_word;
            UBYTE *address;
        } *s = (void *)proc_stk;

        pc = s->pc;
        sr = s->sr;

        kcprintf("Panic: %s\n",
                 exc_messages[proc_enum]);
        kcprintf("fw=%04x\n",
                 s->format_word);
        kcprintf("addr=%08lx sr=%04x pc=%08lx\n",
                 (unsigned long)s->address, s->sr, (unsigned long)s->pc);
#endif  /* CONF_WITH_ADVANCED_CPU */
    } else if (proc_enum < ARRAY_SIZE(exc_messages)) {
        struct {
            UWORD sr;
            UWORD *pc;
        } *s = (void *)proc_stk;

        pc = s->pc;
        sr = s->sr;

        kcprintf("Panic: %s\n",
                 exc_messages[proc_enum]);
        kcprintf("sr=%04x pc=%08lx\n",
                 s->sr, (unsigned long)s->pc);
    } else {
        struct {
            UWORD sr;
            UWORD *pc;
        } *s = (void *)proc_stk;

        pc = s->pc;
        sr = s->sr;

        kcprintf("Panic: Exception number %d\n",
                 (int) proc_enum);
        kcprintf("sr=%04x pc=%08lx\n",
                 s->sr, (unsigned long)s->pc);
    }
#endif
#if !defined(__arm__) && DISPLAY_INSTRUCTION_AT_PC
    /*
     * we optionally display the instruction pointed to by the PC.
     * this is optional because:
     * (a) it is probably only useful for illegal instruction exceptions
     * (b) it could cause a recursive error
     */
    if (!IS_ODD_POINTER(pc))    /* precaution if running on 68000 */
    {
        kcprintf("Instruction at PC: %04x %04x %04x\n",
                 pc[0], pc[1], pc[2]);
    }
#endif

    /* set proc_enum as TOS does */
    proc_enum = (proc_enum << 24) | (LONG)((uintptr_t)pc & 0xffffffUL);

    /* improve display in ST Low */
    start = (bios_console.last_column == 39) ? "" : " ";
    wrap = bios_console.status & M_CEOL;       /* remember line wrap status */
    bios_console.status &= ~M_CEOL;            /*  & disable it             */

#ifdef __arm__
    kcprintf("\nR0-3:  %s%08lx %08lx %08lx %08lx\n",
             start, proc_dregs[0], proc_dregs[1], proc_dregs[2], proc_dregs[3]);
    kcprintf("R4-7:  %s%08lx %08lx %08lx %08lx\n",
             start, proc_dregs[4], proc_dregs[5], proc_dregs[6], proc_dregs[7]);
    kcprintf("R8-11: %s%08lx %08lx %08lx %08lx\n",
             start, proc_aregs[0], proc_aregs[1], proc_aregs[2], proc_aregs[3]);
    kcprintf("R11-14:%s%08lx %08lx %08lx\n",
             start, proc_aregs[4], proc_aregs[5], proc_aregs[6]);
    kcprintf(" USP:  %s%08lx\n\n",
             start,proc_usp);
#else
    kcprintf("\nD0-3:%s%08lx %08lx %08lx %08lx\n", start,
             (unsigned long)proc_dregs[0], (unsigned long)proc_dregs[1],
             (unsigned long)proc_dregs[2], (unsigned long)proc_dregs[3]);
    kcprintf("D4-7:%s%08lx %08lx %08lx %08lx\n", start,
             (unsigned long)proc_dregs[4], (unsigned long)proc_dregs[5],
             (unsigned long)proc_dregs[6], (unsigned long)proc_dregs[7]);
    kcprintf("A0-3:%s%08lx %08lx %08lx %08lx\n", start,
             (unsigned long)proc_aregs[0], (unsigned long)proc_aregs[1],
             (unsigned long)proc_aregs[2], (unsigned long)proc_aregs[3]);
    kcprintf("A4-7:%s%08lx %08lx %08lx %08lx\n", start,
             (unsigned long)proc_aregs[4], (unsigned long)proc_aregs[5],
             (unsigned long)proc_aregs[6], (unsigned long)proc_aregs[7]);
    kcprintf(" USP:%s%08lx\n\n",
             start, (unsigned long)proc_usp);

#if DISPLAY_STACK
    kcprintf("Stack: %04x %04x %04x %04x\n",
             proc_stk[0], proc_stk[1], proc_stk[2], proc_stk[3]);
    kcprintf("       %04x %04x %04x %04x\n",
             proc_stk[4], proc_stk[5], proc_stk[6], proc_stk[7]);
    kcprintf("       %04x %04x %04x %04x\n",
             proc_stk[8], proc_stk[9], proc_stk[10], proc_stk[11]);
    kcprintf("       %04x %04x %04x %04x\n\n",
             proc_stk[12], proc_stk[13], proc_stk[14], proc_stk[15]);
    if (!(sr & 0x2000) && ((proc_usp & 1) == 0))
    {
        const UWORD *user_stk = (const UWORD *)proc_usp;
        kcprintf("USP  : %04x %04x %04x %04x\n",
                 user_stk[0], user_stk[1], user_stk[2], user_stk[3]);
        kcprintf("       %04x %04x %04x %04x\n",
                 user_stk[4], user_stk[5], user_stk[6], user_stk[7]);
        kcprintf("       %04x %04x %04x %04x\n",
                 user_stk[8], user_stk[9], user_stk[10], user_stk[11]);
        kcprintf("       %04x %04x %04x %04x\n\n",
                 user_stk[12], user_stk[13], user_stk[14], user_stk[15]);
    }
#endif
#endif

    if (wrap)
        bios_console.status |= M_CEOL;         /* restore line wrap status */

    if (run)
    {
        /* p_tbase is USERPTR_T (a plain ULONG on x86-64, see bdosdefs.h),
         * not a native pointer there -- widen through USERPTR_TO_PTR()
         * before using it in pointer arithmetic/comparisons below, the
         * same as every other consumer of a PD's USERPTR_T fields. */
        UBYTE *tbase = USERPTR_TO_PTR(run->p_tbase);

        kcprintf("basepage=%08lx\n",
                 (unsigned long)run);
        kcprintf("text=%08lx data=%08lx bss=%08lx\n",
                 (unsigned long)run->p_tbase, (unsigned long)run->p_dbase, (unsigned long)run->p_bbase);
        if (pc && ((UBYTE *)pc >= tbase) && ((UBYTE *)pc < (tbase + run->p_tlen)))
            kcprintf("Crash at text+%08lx\n", (long)((UBYTE *)pc - tbase));
    }

    /* allow interrupts so we get keypresses -- neither ARM nor a machine with
     * CONF_WITH_MACHINE_IRQ_INIT (x86-64) needs this m68k-only set_sr() call, since both already enable
     * interrupts during their own bios_init() (cpsr_ie() and
     * machine_irq_init(), respectively, in bios.c) and never
     * turn them back off. */
#if !CONF_WITH_MACHINE_IRQ_INIT && !defined(__arm__)
#if CONF_WITH_ATARI_VIDEO
    set_sr(0x2300);
#else
    set_sr(0x2000);
#endif
#endif

    while(bconstat2())      /* eat any pending ones */
        bconin2();
    cprintf(_("\n*** Press any key to continue ***"));
    bconin2();
    cprintf("\n");

    savptr = (LONG) trap_save_area; /* in case running program has altered it */

    /*
     * we are still running with the PD of the failing program,
     * so calling Pterm() now should clean up and return control
     * to the caller
     */
    kill_program();         /* never returns */
}
