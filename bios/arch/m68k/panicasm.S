/*
 * panicasm.S - support routines for panic debug messages
 *
 * Copyright (C) 2001-2022 The EmuTOS development team
 *
 * Authors:
 *  LVL     Laurent Vogel
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

#include "asmdefs.h"

        .text

        .extern C_SYM(proc_dregs)
        .extern C_SYM(proc_usp)
        .extern C_SYM(proc_enum)
        .extern C_SYM(proc_stk)
        .extern C_SYM(proc_lives)
        .extern C_SYM(dopanic)
        .extern C_SYM(flush_data_cache)
        .extern C_SYM(main)
        .extern C_SYM(resvalid)
        .extern C_SYM(resvector)
        .extern C_SYM(memvalid)
        .extern C_SYM(warm_magic)

        .globl  C_SYM(panic)
        .globl  C_SYM(halt)
        .globl  C_SYM(kill_program)
        .globl  C_SYM(warm_reset)
        .globl  C_SYM(cold_reset)

/*
 * void panic(const char *fmt, ...);
 * save the registers, state and stack in 0x380, then
 * print the message on the console, and finally halt.
 * note: the stack dump will contain the attributes.
 * the exception number proc_enum will be zero.
 */
C_SYM(panic):
        // supervisor mode, no interrupts
        move.w  #0x2700,sr
        // dump the registers including USP
#ifdef __mcoldfire__
        move.l  a0,(C_SYM(proc_dregs)+32).w
        lea     C_SYM(proc_dregs).w,a0
        movem.l d0-d7,(a0)
        movem.l a1-a7,36(a0)
#else
        movem.l d0-d7/a0-a7,C_SYM(proc_dregs).w
#endif
        move.l  usp,a0
        move.l  a0,C_SYM(proc_usp).w
        // tell dopanic() that there are arguments following
        clr.l   C_SYM(proc_enum).w
        // dump 16 words from the stack
        movem.l (sp),d0-d7
#ifdef __mcoldfire__
        lea     C_SYM(proc_stk).w,a0
        movem.l d0-d7,(a0)
        // magic value
        lea     C_SYM(proc_lives).w,a0
        move.l  #0x12345678,(a0)
#else
        movem.l d0-d7,C_SYM(proc_stk).w
        // magic value
        move.l  #0x12345678,C_SYM(proc_lives).w
#endif
        // at this time, we have not altered the stack, so we can jump to the
        // C routine directly in kprint.c
        jmp     C_SYM(dopanic)

/* void halt(void)
 * simply halt the machine.
 */
C_SYM(halt):
#if !USE_STOP_INSN_TO_FREE_HOST_CPU
        // disable the interrupts
        move.w  #0x2700,sr
#endif
haltloop:
        // endless loop
#if USE_STOP_INSN_TO_FREE_HOST_CPU
        stop    #0x2700
        // only an NMI could theoretically wake up the CPU here
#endif
        jra     haltloop

/* void kill_program(void)
 * try to terminate via Pterm(); if Pterm() returns here (!),
 * we do a warm reset
 */
C_SYM(kill_program):
        move.w  #-1,-(sp)               // error code for program killed by OS
        move.w  #0x4C,-(sp)             // Pterm
        trap    #1
        // fall through _warm_reset (should not happen!)

/* void warm_reset(void)
 * Restart this OS
 */
C_SYM(warm_reset):
#ifdef MACHINE_AMIGA
        jra     amiga_reset
#else
        jsr     C_SYM(flush_data_cache)
#if CONF_WITH_PROCESS_ASPACES
        jsr     C_SYM(machine_reset_prepare)    // the tree that maps the low alias of the start
#endif
        jmp     C_SYM(main)
#endif

/* void cold_reset(void)
 * Invalidate the RAM configuration and reset the computer to the ROM OS.
 * It is important to flush the data cache so the values of the magic variables
 * are really pushed to the RAM. Next OS may use different cache settings.
 */
C_SYM(cold_reset):
        clr.l   C_SYM(resvalid).w      // Don't allow jump to reset vector in startup.S
        clr.l   C_SYM(resvector).w
#if CONF_DETECT_FIRST_BOOT_WITHOUT_MEMCONF
        clr.l   C_SYM(warm_magic).w   // Next boot will be a first boot
#endif
#ifdef MACHINE_AMIGA
        clr.l   C_SYM(memvalid).w      // Invalidate memvalid
amiga_reset:
        // Reset the Zorro bus so startup can enumerate expansion RAM again.
        move.w  #0x2700,sr
        jsr     C_SYM(flush_data_cache)
#if CONF_WITH_PROCESS_ASPACES
        jsr     C_SYM(machine_reset_prepare)    // the tree that maps the low alias of the ROM
#endif
        move.l  0x00f80004,a0   // Entry address at offset 4 of the ROM
        reset                   // The entry usually points just after reset
        jmp     (a0)
#elif defined(MACHINE_FIREBEE)
        // Do not invalidate memvalid, to keep the RAM settings
        jsr     C_SYM(flush_data_cache)
        move.l  0x00e00004,a0   // Get the entry adress from offset 4 in the ROM
        jmp     (a0)
#elif CONF_ATARI_HARDWARE
        clr.l   C_SYM(memvalid).w      // Invalidate memvalid
        jsr     C_SYM(flush_data_cache)
#if CONF_WITH_PROCESS_ASPACES
        jsr     C_SYM(machine_reset_prepare)    // the tree that maps the low alias of the ROM
#endif
        move.l  0x004,a0        // The 2 first longs are mapped to the ROM
        jmp     (a0)
#else
        jsr     C_SYM(flush_data_cache)
#if CONF_WITH_PROCESS_ASPACES
        jsr     C_SYM(machine_reset_prepare)
#endif
        // We don't know how to cold reset, so just warm reset this OS
        jmp     C_SYM(main)
#endif
