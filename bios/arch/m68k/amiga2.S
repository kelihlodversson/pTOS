/*
 * amiga2.S - Amiga specific assembler functions
 *
 * Copyright (C) 2013-2025 The EmuTOS development team
 *
 * Authors:
 *  VRI   Vincent Rivière
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

#include "asmdefs.h"
#if CONF_WITH_MULTITHREADING && CONF_WITH_USER_ASPACE
#include "arch/m68k/irqframe.h"
#endif
#include "amiga_io.h"

#ifdef MACHINE_AMIGA

        .extern C_SYM(amiga_rs232_rbf_interrupt)
        .extern C_SYM(amiga_screen_width_in_bytes)
        .extern C_SYM(amiga_screenbase)
        .extern C_SYM(amiga_is_ntsc)
        .extern C_SYM(int_vbl)
        .extern C_SYM(kbdvecs)
        .extern C_SYM(longframe)
        .extern C_SYM(scancode_atari_from_amiga)

/******************************************************************************/
/* Startup                                                                    */
/******************************************************************************/

        .globl  amiga_startup
amiga_startup:
        move.l  #0x020000,D0
delay:  subq.l  #1,D0                   // Delay loop.
        jgt     delay

        // Set up port A on the first CIA (8520-A).

        move.b  #3,AMIGA_IO(0xbfe201)             // Set low two bits for output.
        move.b  #2,AMIGA_IO(0xbfe001)             // Set boot ROM off, power light dim.

        // Disable interrupts and DMA.

        lea     AMIGA_IO(0xdff000),a0             // Base address of custom chip area.
        move.w  #0x7fff,d0
        move.w  d0,0x9a(a0)             // Disable all interrupts.
        move.w  d0,0x9c(a0)             // Clear all pending interrupts.
        move.w  d0,0x96(a0)             // Disable all DMA.
        bclr.b  #7,AMIGA_IO(0xdaa000)             // Disable Gayle interrupts (IDE)

        jmp     (a6)                    // Return

/******************************************************************************/
/* memconf                                                                    */
/* Freely inspired from Markus Wandel's Exec disassembly                      */
/* https://wandel.ca/homepage/execdis/exec_disassembly.txt                     */
/******************************************************************************/

        .globl  amiga_memconf
amiga_memconf:
        lea     0,a0                    // Start looking at location 0.
        lea     0x800000,a1             // Don't look past 8 megabytes.

checkmem:
        // On entry, A0 is the lower bound of the area to check, and A1 is
        // the high bound.  Memory is checked in 4K blocks.

        moveq   #0,d1
        move.l  d1,(a0)                 // Write a zero to the first location.
        move.l  a0,a2                   // Save the first location.
        move.l  #0xf2d4b698,d0          // Use this as a signature value.

        // Main loop:  We enter here to check each 4K block.

checkmore:
        lea     0x1000(a0),a0           // Increment current location by 4K.
        cmp.l   a0,a1                   // See if upper bound reached.
        jls     exitcheck               // If so, exit from the loop.
        move.l  d0,(a0)                 // Write the signature into memory.

        // Longword 0 of the block being checked was initially cleared to
        // zero.  If it is now no longer zero, we have "wrapped around",
        // i.e. due to incomplete address decoding, we have written the
        // signature value at the beginning of the block.  When this
        // occurs, we have reached the end of memory, even though the
        // signature value would read back correctly.

        tst.l   (a2)                    // Check location 0.
        jne     exitcheck               // Exit if signature appears there.
        cmp.l   (a0),d0                 // See if signature can be read back.
        jeq     checkmore               // If successful, go check more memory.

exitcheck:
        move.l  a0,d5                   // this is phystop - the end of RAM
        moveq   #0,d6                   // fake memctrl

        jmp     (a6)                    // Return

/******************************************************************************/
/* Interrupt 2: Keyboard and 200 Hz timer                                     */
/******************************************************************************/

        .globl  C_SYM(amiga_init_keyboard_interrupt)
C_SYM(amiga_init_keyboard_interrupt):
        move.l  #C_SYM(amiga_int_2),0x68.w

        // Disable CIAA
        move.b  #0,AMIGA_IO(0xbfee01)             // CIAA control register A (serial)
        move.b  #0,AMIGA_IO(0xbfef01)             // CIAA control register B (Timer 200 Hz)

        // CIAA Timer B: 200 Hz system timer, value = 3547 (PAL), 3580 (NTSC)
        move.b  #0x0d,AMIGA_IO(0xbfe701)
        move.b  #0xdb,AMIGA_IO(0xbfe601)
        tst.w   C_SYM(amiga_is_ntsc)
        jeq     is_pal
        move.b  #0xfc,AMIGA_IO(0xbfe601)
is_pal:

        // CIAA control register
        move.b  #0b00000001,AMIGA_IO(0xbfef01)    // CIAA control register B (Timer 200 Hz)

        // CIAA interrupt control register
        move.b  #0b01111111,AMIGA_IO(0xbfed01)    // CIAA interrupt control register: Clear all 8520 interrupts
        move.b  #0b10001010,AMIGA_IO(0xbfed01)    // Enable serial port interrupt + Timer B
        move.w  #0xc008,AMIGA_IO(0xdff09a)        // INTENA CIAA

        rts

/* Interrupt 2 handler */

        .globl  C_SYM(amiga_int_2)
C_SYM(amiga_int_2):
#if CONF_WITH_MULTITHREADING && CONF_WITH_USER_ASPACE
        M68K_IRQ_CAPTURE
#endif
        //move.w  #0x0f00,0xdff180        // Background color = red
        move    #0x2700,sr              // Original interrupt mask will be restored by RTE
        movem.l d0-d2/a0-a1,-(sp)

        move.w  AMIGA_IO(0xdff01e),d0             // intreq
        btst    #3,d0                   // interrupt CIA ?
        jeq     amiga_int_2_end

        move.b  AMIGA_IO(0xbfed01),d2             // CIA A ? interrupt control register (DATA)
        jpl     amiga_ciaa_end

        jbsr    amiga_int_ciaa

amiga_ciaa_end:
        move.w  #0x0008,AMIGA_IO(0xdff09c)        // Intreq = interrupt processed.
        move.w  #0x0008,AMIGA_IO(0xdff09c)        // twice for compatibility

amiga_int_2_end:
        movem.l (sp)+,d0-d2/a0-a1
#if CONF_WITH_IRQ_RESTART || CONF_WITH_USER_CALLBACKS
        M68K_IRQ_RESTART_RETURN
#endif
        rte

/* CIA A interrupt */

amiga_int_ciaa:
        btst    #3,d2
        jeq     tst_ciaa_timerb

        jbsr    _amiga_int_ciaa_serial

tst_ciaa_timerb:
        btst    #1,d2
        jeq     amiga_int_ciaa_end

        jbsr    _amiga_int_ciaa_timer_b

amiga_int_ciaa_end:
        rts

/* CIA A Serial interrupt (from keyboard) */

_amiga_int_ciaa_serial:
        moveq   #0,d0
        move.b  AMIGA_IO(0xbfec01),d0             // Keypress + acknowledge
        not.b   d0
        ror.b   #1,d0                   // d0 now contains the raw key

        // Begin acknowledge on CNT pin
        // and start the CIAA Timer A in one shot mode
        move.b  #0b01001000,AMIGA_IO(0xbfee01)    // CIAA control register A (Timer A) + SPMODE = 1

        // The timer will start after writing the high byte
        // CIAA Timer A: keyboard acknowledge timer, value = 63 (85 ms)
        move.b  #0x3d,AMIGA_IO(0xbfe401)          // Low byte
        move.b  #0x00,AMIGA_IO(0xbfe501)          // High byte

        // Wait for timer expired
wait_kbd_ack:
        btst.b  #0,AMIGA_IO(0xbfed01)             // Wait for CIAA A Timer A interrupt flag
        jeq     wait_kbd_ack

        // End acknowledge on CNT pin
        andi.b  #~0b01000000,AMIGA_IO(0xbfee01)   // SPMODE = 0

        move.b  d0,d1
        andi.b  #0x80,d0
        andi.w  #0x007f,d1
        lea     C_SYM(scancode_atari_from_amiga),a0
        or.b    0(a0,d1.w),d0

        // d2 holds the CIAA interrupt status of the caller: the keyboard
        // vector is C code (or a program's), which may change it
        move.l  d2,-(sp)
        move.l  C_SYM(kbdvecs)-4,a0           // kbdvec
        jsr     (a0)
        move.l  (sp)+,d2
        rts

/* CIA A Timer B interrupt (for 200 Hz system timer) */

_amiga_int_ciaa_timer_b:
// Call vector_5ms. The return address is already on the stack.
// As it will return with RTE, we must setup a proper stack frame
        tst.w   C_SYM(longframe)              // CPU > 68000, long stack frame?
        jeq     nolong

        subq.l  #2,sp                   // Make room for additional word
        move.l  2(sp),(sp)              // Move return address
        clr.w   4(sp)                   // Format/Vector word
nolong:
        move.w  sr,-(sp)                // Push SR

        .extern C_SYM(vector_5ms)
        move.l  C_SYM(vector_5ms),a0
        jmp     (a0)                    // Call the 200 Hz system timer

/******************************************************************************/
/* Interrupt 5: RS-232 interrupt                                              */
/******************************************************************************/

/* Interrupt 5 handler */

        .globl  C_SYM(amiga_int_5)
C_SYM(amiga_int_5):
        movem.l d0-d2/a0-a1,-(sp)

        move.w  AMIGA_IO(0xdff01e),d0             // INTREQR
        btst    #11,d0                  // RBF interrupt?
        jeq     amiga_int_5_end

        jbsr    C_SYM(amiga_rs232_rbf_interrupt)

        move.w  #0x0800,AMIGA_IO(0xdff09c)        // INTREQ = interrupt processed.
        move.w  #0x0800,AMIGA_IO(0xdff09c)        // twice for compatibility

amiga_int_5_end:
        movem.l (sp)+,d0-d2/a0-a1
        rte

/******************************************************************************/
/* VBL interrupt                                                              */
/******************************************************************************/

        .extern C_SYM(copper_list)

        .globl  C_SYM(amiga_vbl)
C_SYM(amiga_vbl):
        movem.l d0-d2/a0-a1,-(sp)

        move.w  AMIGA_IO(0xdff01e),d0             // INTREQR
        btst    #5,d0                   // VBL interrupt?
        jeq     amivblend

        move.l  C_SYM(amiga_screenbase),d0    // Video Base address

        tst.w   AMIGA_IO(0xdff004)                // VPOSR: Test bit 15 = LOF bit
        jmi     setcopper               // LOF = 1, odd field: start at line 1

        moveq   #0,d1
        move.w  C_SYM(amiga_screen_width_in_bytes),d1
        add.l   d1,d0                   // LOF = 0, even field: start at line 2

setcopper:
        move.l  C_SYM(copper_list),a0
        move.w  d0,10(a0)               // BPL1PTL
        swap    d0
        move.w  d0,6(a0)                // BPL1PTH

        jbsr    C_SYM(int_vbl)                // Call the standard VBL handler

        .extern C_SYM(amiga_extra_vbl)
        jbsr    C_SYM(amiga_extra_vbl)        // Call extra VBL handler

        move.w  #0x0020,AMIGA_IO(0xdff09c)        // INTREQ: Clear VBL interrupt
        move.w  #0x0020,AMIGA_IO(0xdff09c)        // Twice for compatibility

amivblend:
        movem.l (sp)+,d0-d2/a0-a1
        rte

#endif /* MACHINE_AMIGA */
