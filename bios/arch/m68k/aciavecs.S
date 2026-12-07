/*
 * aciavecs.S - exception handling for ikbd/midi acias.
 *
 * Copyright (C) 2001-2022 The EmuTOS development team
 *
 * Authors:
 *  LVL  Laurent Vogel
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

// the following text is taken from the Atari Compendium, xbios(0x22)
//
// Kbdvbase() returns a pointer to a system structure KBDVECS which
// is defined as follows:
//
// typedef struct
// {
//   void (*midivec)( UBYTE data );  /* MIDI Input */
//   void (*vkbderr)( UBYTE data );  /* IKBD Error */
//   void (*vmiderr)( UBYTE data );  /* MIDI Error */
//   void (*statvec)(UBYTE *buf);    /* IKBD Status */
//   void (*mousevec)(UBYTE *buf);   /* IKBD Mouse */
//   void (*clockvec)(UBYTE *buf);   /* IKBD Clock */
//   void (*joyvec)(UBYTE *buf);     /* IKBD Joystick */
//   void (*midisys)( void );        /* Main MIDI Vector */
//   void (*ikbdsys)( void );        /* Main IKBD Vector */
// } KBDVECS;
//
//- midivec is called with the received data byte in d0.
//- If an overrun error occurred on either ACIA, vkbderr or vmiderr
//  will be called (by ikbdsys or midisys as appropriate) with the
//  contents of the ACIA data register in d0.
//- statvec, mousevec, clockvec, and joyvec all are called with
//  the address of the packet in register a0.
//- midisys and ikbdsys are called by the MFP ACIA interrupt handler
//  when a character is ready to be read from either the midi or
//  keyboard ports.
//
// In addition to the documented features, it was deemed necessary to add
// the following undocumented features, located in memory immediately before
// and after the documented part of the KBDVECS structure:
//
// struct UNDOCUMENTED {
//   void (*kbdvec)( UBYTE data );   /* KBD Input, TOS >= 2.0 */
//   KBDVECS kbdvecs;
//   char ikbdstate;
//   char kbdlength;
// };
//
//- kbdvec (undocumented feature of TOS >= 2.0) is called with the
//  received data byte in d0, and a pointer to the ikbd iorec in a0.
//- The ikbdstate description in the Compendium is wrong. It should read:
//  "When the ikbdstate variable is non-zero, it means that a packet is
//  currently being retrieved. In that case, kbdlength represents the number
//  of remaining bytes to retrieve that are part of an IKBD packet."

/* Known differences between this and Atari TOS:
 *
 * Buffer usage: both EmuTOS and Atari TOS use a separate buffer for
 * joystick reports.  However EmuTOS uses kbdbuf to accumulate all other
 * IKBD packets, whereas Atari TOS uses four different buffers:
 *  . kbdbuf (for response 0xf6)
 *  . mousebuf (for response 0xf7)
 *  . relmousebuf (for response 0xf8-0xfb)
 *  . clockbuf (for response 0xfc)
 */

#include "asmdefs.h"

        .extern C_SYM(clockvec)
        .extern C_SYM(memmove)
        .extern C_SYM(mfpint)
        .extern C_SYM(kbd_int)
        .extern C_SYM(amiga_init_keyboard_interrupt)

        .globl  C_SYM(init_acia_vecs)
#if CONF_WITH_IKBD_ACIA || CONF_WITH_MIDI_ACIA
        .globl  C_SYM(int_acia)
#endif

#if CONF_WITH_EXTENDED_MOUSE
        .globl  C_SYM(mousexvec)
#endif
        .globl  C_SYM(kbdvecs)

        .globl  C_SYM(ikbdiorec)
        .globl  C_SYM(midiiorec)

        .globl  C_SYM(bios_call_mousevec)

        .bss

// ==== IOREC BUFFERS ======================================================
// Table of input-output buffers for kbd in, midi in

        .equ    ikbd_bufsize, 256
        .equ    midi_bufsize, 128

ikbdibufbuf:    .ds.b   ikbd_bufsize
midiibufbuf:    .ds.b   midi_bufsize

// ==== IORECS =============================================================
// Table of input-output records for kbd in, midi in

C_SYM(ikbdiorec):
ikbdibuf:       .ds.l   1
ikbdibufsz:     .ds.w   1
ikbdibufhd:     .ds.w   1
ikbdibuftl:     .ds.w   1
ikbdibuflo:     .ds.w   1
ikbdibufhi:     .ds.w   1
C_SYM(midiiorec):
midiibuf:       .ds.l   1
midiibufsz:     .ds.w   1
midiibufhd:     .ds.w   1
midiibuftl:     .ds.w   1
midiibuflo:     .ds.w   1
midiibufhi:     .ds.w   1

// ==== KBDVBASE =============================================================
// This is now the table of routines for managing midi and keyboard data
// in packets from IKBD (shown by a0 and 4(sp))

#if CONF_WITH_EXTENDED_MOUSE
C_SYM(mousexvec):     .ds.l   1       // mouse-routine for additional buttons
#endif
kbdvec:         .ds.l   1       // must be right before C_SYM(kbdvecs)
C_SYM(kbdvecs):
midivec:        .ds.l   1       // MIDI input
vkbderr:        .ds.l   1       // keyboard error
vmiderr:        .ds.l   1       // MIDI-Error
statvec:        .ds.l   1       // IKBD-Status
mousevec:       .ds.l   1       // mouse-routine
kbd_clockvec:   .ds.l   1       // time-routine
joyvec:         .ds.l   1       // joystick-routinee
midisys:        .ds.l   1       // MIDI-systemvector
ikbdsys:        .ds.l   1       // IKBD-systemvector
ikbdstate:      .ds.b   1       // action to take upon packet completion
kbdlength:      .ds.b   1       // number of bytes remaining in current packet
        .even

        .text

C_SYM(init_acia_vecs):
        // initialize the kbdvecs structure
        lea     just_rts,a0             // dummy vector
        lea     C_SYM(kbdvecs),a1
#if CONF_WITH_EXTENDED_MOUSE
        move.l  a0,C_SYM(mousexvec)-C_SYM(kbdvecs)(a1)
#endif
#ifdef __mcoldfire__
        move.l  #_kbdvec,d0
        move.l  d0,kbdvec-C_SYM(kbdvecs)(a1)
#else
        move.l  #_kbdvec,kbdvec-C_SYM(kbdvecs)(a1)
#endif
#ifdef __mcoldfire__
        move.l  #_midivec,d0
        move.l  d0,midivec-C_SYM(kbdvecs)(a1)
#else
        move.l  #_midivec,midivec-C_SYM(kbdvecs)(a1)
#endif
        move.l  a0,vkbderr-C_SYM(kbdvecs)(a1)
        move.l  a0,vmiderr-C_SYM(kbdvecs)(a1)
        move.l  a0,statvec-C_SYM(kbdvecs)(a1)
        move.l  a0,mousevec-C_SYM(kbdvecs)(a1)
#if CONF_WITH_IKBD_CLOCK
#ifdef __mcoldfire__
        move.l  #C_SYM(clockvec),d0                        // in bios/clock.c
        move.l  d0,kbd_clockvec-C_SYM(kbdvecs)(a1)
#else
        move.l  #C_SYM(clockvec),kbd_clockvec-C_SYM(kbdvecs)(a1) // in bios/clock.c
#endif
#else
        move.l  a0,kbd_clockvec-C_SYM(kbdvecs)(a1)
#endif /* CONF_WITH_IKBD_CLOCK */
        move.l  a0,joyvec-C_SYM(kbdvecs)(a1)
#if CONF_WITH_MIDI_ACIA
#ifdef __mcoldfire__
        move.l  #_midisys,d0
        move.l  d0,midisys-C_SYM(kbdvecs)(a1)
#else
        move.l  #_midisys,midisys-C_SYM(kbdvecs)(a1)
#endif
#endif /* CONF_WITH_MIDI_ACIA */
#if CONF_WITH_IKBD_ACIA
#ifdef __mcoldfire__
        move.l  #_ikbdsys,d0
        move.l  d0,ikbdsys-C_SYM(kbdvecs)(a1)
#else
        move.l  #_ikbdsys,ikbdsys-C_SYM(kbdvecs)(a1)
#endif
#endif /* CONF_WITH_IKBD_ACIA */

        // initialize the iorecs
#if CONF_WITH_MFASTCALL
        lea     C_SYM(ikbdiorec),a0
        lea     iorec_table,a1
        move.l  #iorec_table_end-iorec_table,d0
        jsr     C_SYM(memmove)
#else
        pea     iorec_table_end-iorec_table
        pea     iorec_table
        pea     C_SYM(ikbdiorec)
        jsr     C_SYM(memmove)
        lea     12(sp),sp
#endif

        // initialize IKBD-related variables
        moveq.l #0,d0
        move.b  d0,ikbdstate
        move.b  d0,joybuf+1
        move.b  d0,joybuf+2

#if CONF_WITH_IKBD_ACIA
        // clear any pending data from IKBD ACIA
        .equ    ikbd_acia_stat, 0xfffffc00
        .equ    ikbd_acia_data, 0xfffffc02
        move.b  ikbd_acia_data,d0
#endif

#if CONF_WITH_IKBD_ACIA || CONF_WITH_MIDI_ACIA
        /*
         * mfpint(WORD num, LONG vector) is an ordinary internal C
         * function. Under -mfastcall num/vector arrive in d0/d1 (vector
         * is a plain LONG scalar, not a pointer type, so it goes in a
         * data register like any other LONG argument -- same reasoning
         * as protect_wlwwwl's LONG b above -- not in a0); without
         * -mshort num's slot is a full 4 bytes now, not a tightly
         * packed WORD.
         */
#if CONF_WITH_MFASTCALL
        moveq   #6,d0
        move.l  #C_SYM(int_acia),d1
        jsr     C_SYM(mfpint)
#else
        pea     C_SYM(int_acia)
        move.l  #6,-(sp)
        jsr     C_SYM(mfpint)
        addq.l  #8,sp
#endif
#endif /* CONF_WITH_IKBD_ACIA || CONF_WITH_MIDI_ACIA */

#ifdef MACHINE_AMIGA
        jsr     C_SYM(amiga_init_keyboard_interrupt)
#endif
        rts

        // FIXME: The iorec stuff should go into the .data segment (if
        // EmuTOS had a functional one) instead of copying the following to
        // the .bss segment at run time.
        SECTION_RODATA
        .even   // Mandatory in ELF section .rodata
iorec_table:
        //          sz,       hd, tl,       lo,             hi
        .dc.l   ikbdibufbuf
        .dc.w   ikbd_bufsize,  0,  0, ikbd_bufsize/4, 3*ikbd_bufsize/4
        .dc.l   midiibufbuf
        .dc.w   midi_bufsize,  0,  0, midi_bufsize/4, 3*midi_bufsize/4
iorec_table_end:
        .text

#if CONF_WITH_IKBD_ACIA || CONF_WITH_MIDI_ACIA

// ==== Int 0x118 - midi/kbd interrupt routine ================
//

C_SYM(int_acia):
        // save scratch regs
        /* LVL: Strictly speaking there is no specification telling what
         * registers can be freely used by the vectors of the kbdvecs struct.
         * Theoretically d0-d1/a0-a1 would be sufficient here.
         */
#ifdef __mcoldfire__
        lea     -32(sp),sp
        movem.l d0-d3/a0-a3,(sp)
#else
        movem.l d0-d3/a0-a3,-(sp)
#endif

int_acia_loop:
#if CONF_WITH_MIDI_ACIA
        move.l  midisys,a0
        jsr     (a0)
#endif
#if CONF_WITH_IKBD_ACIA
        move.l  ikbdsys,a0
        jsr     (a0)
#endif
        lea     0xfffffa00.w,a1
        btst.b  #4,0x1(a1)                // while still interrupting
        jeq     int_acia_loop
        move.b  #0xbf,0x11(a1)            // clear in service bit

        // restore scratch regs
#ifdef __mcoldfire__
        movem.l (sp),d0-d3/a0-a3
        lea     32(sp),sp
#else
        movem.l (sp)+,d0-d3/a0-a3
#endif
        rte

#endif /* CONF_WITH_IKBD_ACIA || CONF_WITH_MIDI_ACIA */

#if CONF_WITH_MIDI_ACIA

// ==== MIDI stuff ================
//

        .equ    midi_acia_stat, 0xfffffc04
        .equ    midi_acia_data, 0xfffffc06

_midisys:
        move.b  midi_acia_stat,d0
        jpl     midirts                 // not interrupting
        btst    #0,d0
        jeq     midirts                 // no data there anyway
        move.w  d0,-(sp)                // save status byte across midivec call
        move.b  midi_acia_data,d0
        move.l  midivec,a0
        jsr     (a0)                    // call midivec
        move.w  (sp)+,d0                // d0 = status byte
        btst    #5,d0                   // receiver overrun ?
        jeq     midirts                 // no, done
        move.b  midi_acia_data,d0       // get data byte again
        move.l  vmiderr,a0
        jsr     (a0)                    // call vmiderr
midirts:
        rts

#endif /* CONF_WITH_MIDI_ACIA */

_midivec:
        // push byte data in d0 into midi iorec.
#ifdef __mcoldfire__
        moveq   #0,d1
#endif
        move.w  midiibuftl,d1
#ifdef __mcoldfire__
        addq.l  #1,d1
#else
        addq.w  #1,d1
#endif
        cmp.w   midiibufsz,d1
        jlt     1f
        moveq   #0,d1
1:      cmp.w   midiibufhd,d1
        jeq     1f
        movea.l midiibuf,a0             // must use ptr, user may have changed it
#ifdef __mcoldfire__
        move.b  d0,0(a0,d1.l)
#else
        move.b  d0,0(a0,d1.w)
#endif
        move.w  d1,midiibuftl
1:      rts

// ==== IKBD stuff ================
//
// Packets received from the IKBD are accumulated into the kbdbuf buffer.
// The packet header (F6 to FF) determines the packet length and the
// action to be taken once the packet has been received completely.
// During the reception of a packet, variable ikbdstate contains the
// action number, and variable kbdlength contains the number of bytes
// not received yet.
//
// action <--whole IKBD packet-->  Comment
// number    <-given to routine->
//
//  1     F6 a1 a2 a3 a4 a5 a6 a7 (miscellaneous, 7 bytes)
//  2     F7 0b xh xl yh yl       (absolute mouse)
//  3     F8 dx dy                (relative mouse, no button)
//  3     F9 dx dy                (relative mouse, button 1)
//  3     FA dx dy                (relative mouse, button 2)
//  3     FB dx dy                (relative mouse, both buttons)
//  4     FC yy MM dd hh mm ss    (date and time)
//  5     FD j0 j1                (both joysticks)
//  6     FE bj                   (joystick 0)
//  7     FF bj                   (joystick 1)
//
        .bss
        .even
kbdindex:
        .ds.w   1   // position of next byte in buffer
kbdbuf: .ds.b   8   // buffer where packets are being reconstructed
joybuf: .ds.b   3

        .text

_kbdvec:
        /*
         * kbd_int(UBYTE scancode) is an ordinary internal C function.
         * _kbdvec is entered (per the KBDVECS convention documented
         * above) with the byte already in d0, zero-extended by every
         * caller (_ikbdsys, call_ikbdraw()) -- under -mfastcall that's
         * exactly where kbd_int expects its one scalar arg, no push
         * needed; without -mshort the plain ABI now wants a full 4-byte
         * slot instead of a tightly packed WORD.
         */
#if CONF_WITH_MFASTCALL
        jsr     C_SYM(kbd_int)
#else
        move.l  d0,-(sp)
        jsr     C_SYM(kbd_int)
        addq.l  #4,sp
#endif
just_rts:
        rts

#if CONF_WITH_IKBD_ACIA

_ikbdsys:
        moveq   #0,d0
        move.b  ikbd_acia_stat,d1
        move.b  d1,d0
        jpl     ikbdrts                 // not interrupting
        btst    #0,d0
        jeq     ikbdrts                 // no data there anyway
        move.w  d0,-(sp)                // save status byte across ikbdraw call
        move.b  ikbd_acia_data,d0
        jsr     ikbdraw
        move.w  (sp)+,d0                // d0 = status byte
        btst    #5,d0                   // receiver overrun ?
        jeq     ikbdrts                 // no, done
        move.b  ikbd_acia_data,d0       // get data byte again
        move.l  vkbderr,a0
        jsr     (a0)                    // call vkbderr
ikbdrts:
        rts

#endif /* CONF_WITH_IKBD_ACIA */

// Process a raw byte received from IKBD protocol.
// This routine is hardware independent.
// The byte to process is in d0.l
        .globl  ikbdraw
ikbdraw:
        tst.b   ikbdstate       // inside a multi-byte packet?
        jne     in_packet       // ikbdstate != 0 => go and add to the packet
        cmp.w   #0xf6,d0        // is byte a packet header?
        jcc     begin_packet    // byte >= 0xf6 => go begin receiving a packet
        lea     C_SYM(ikbdiorec),a0   // set args for kbdvec: a0->iorec (d0=ikbd byte)
        move.l  kbdvec,-(sp)    // push vector onto stack
        rts                     // and go there (stack is clean, no need to jsr)

begin_packet:
        move.b  d0,kbdbuf       // put the byte at beginning of the buffer
#ifdef __mcoldfire__
        lea     kbdindex,a0
        move.w  #1,(a0)         // next position in buffer is byte number 1
        sub.l   #0xf6,d0
        lea     ikbdstate,a0
        move.b  ikbdstate_table(pc,d0),(a0)
        lea     kbdlength,a0
        move.b  kbdlength_table(pc,d0),(a0)
#else
        move.w  #1,kbdindex     // next position in buffer is byte number 1
        sub.b   #0xf6,d0
        move.b  ikbdstate_table(pc,d0),ikbdstate
        move.b  kbdlength_table(pc,d0),kbdlength
#endif
        rts
ikbdstate_table:
        .dc.b   1, 2, 3, 3, 3, 3, 4, 5, 6, 7
kbdlength_table:
        .dc.b   7, 5, 2, 2, 2, 2, 6, 2, 1, 1
        .even

in_packet:
#ifdef __mcoldfire__
        moveq   #0,d1
#endif
        move.w  kbdindex,d1
        lea     kbdbuf,a0
#ifdef __mcoldfire__
        move.b  d0,0(a0,d1.l)
        moveq   #0,d1           // preserve d0 by using d1 as work reg
        move.b  kbdlength,d1
        subq.l  #1,d1
        move.b  d1,kbdlength
        jeq     got_packet
        moveq   #0,d1
        move.w  kbdindex,d1
        addq.l  #1,d1
        move.w  d1,kbdindex
#else
        move.b  d0,0(a0,d1.w)
        sub.b   #1,kbdlength
        jeq     got_packet
        addq.w  #1,kbdindex
#endif
        rts

// now I've got a full packet in buffer kbdbuf, and d0.b is the last byte received
got_packet:
        moveq.l #0,d1           // preserve d0 by using d1 as work reg
        move.b  ikbdstate,d1
#ifdef __mcoldfire__
        asl.l   #2,d1
#else
        asl.w   #2,d1
#endif
        move.l  action_table-4(pc,d1),a1
        lea     kbdbuf,a0
        jmp     (a1)
action_table:
        .dc.l   kbd_status      // 1
        .dc.l   kbd_abs_mouse   // 2
        .dc.l   kbd_rel_mouse   // 3
        .dc.l   kbd_clock       // 4
        .dc.l   kbd_joys        // 5
        .dc.l   kbd_joy0        // 6
        .dc.l   kbd_joy1        // 7
kbd_status:
        addq.l  #1,a0
        move.l  statvec,a1
        jra     kbd_jump_vec
kbd_abs_mouse:
        addq.l  #1,a0
#if CONF_WITH_CUIS
        jra     kbd_legacy_mouse
#endif
kbd_rel_mouse:
#if CONF_WITH_CUIS
        lea     C_SYM(cuis_mouse_packet),a1
        jra     kbd_jump_vec
kbd_legacy_mouse:
#endif
        move.l  mousevec,a1
        jra     kbd_jump_vec
kbd_clock:
        addq.l  #1,a0
        move.l  kbd_clockvec,a1
        jra     kbd_jump_vec

//
// Joystick support is special, and requires a separate joybuf.
//
// IKBD packet 0xFD (the response to command 0x16) is treated the same as
// most packets: the buffer passed to the joyvec function just contains
// the data (joystick 0, joystick 1).
//
// However, for IKBD packets 0xFE and 0xFF, the buffer will contain
// (package header, joystick 0, joystick 1).
//
// For TOS compatibility (true up to at least TOS 3.06), we support the
// following undocumented feature: on entry to the 'joyvec' routine,
// d0.b contains the last data byte received.
//

kbd_joys:
        addq.l  #1,a0           // 0xfd packet: point after src header
kbd_joy0:
        moveq.l #1,d1           // 0xfd, 0xfe: dest offset for second byte
        jra     joy_next
kbd_joy1:
        moveq.l #2,d1           // 0xff packet: dest offset for second byte
joy_next:
        lea     joybuf,a1
        move.b  (a0)+,(a1)
        move.b  (a0),(a1,d1)
        move.l  a1,a0
        move.l  joyvec,a1

kbd_jump_vec:
        move.l  a0,-(sp)
        jsr     (a1)
        addq.l  #4,sp
        clr.b   ikbdstate
        rts

/******************************************************************************/
/* Call mousevec from C                                                       */
/******************************************************************************/

C_SYM(bios_call_mousevec):
        /*
         * bios_call_mousevec(SBYTE *packet) is an ordinary internal C
         * function called from various C files: under -mfastcall its
         * one pointer arg arrives in a0 already, not on the stack.
         */
#if !CONF_WITH_MFASTCALL
        move.l  4(sp),a0
#endif
        move.l  mousevec,a1
#ifdef __mcoldfire__
        lea     -44(sp),sp
        movem.l d2-d7/a2-a6,(sp)
#else
        movem.l d2-d7/a2-a6,-(sp)
#endif
        jsr     (a1)
#ifdef __mcoldfire__
        movem.l (sp),d2-d7/a2-a6
        lea     44(sp),sp
#else
        movem.l (sp)+,d2-d7/a2-a6
#endif
        rts

#if CONF_WITH_FLEXCAN || CONF_SERIAL_IKBD || defined(MACHINE_LISA)

/******************************************************************************/
/* Call ikbdraw from C                                                        */
/******************************************************************************/

        .globl  C_SYM(call_ikbdraw)
C_SYM(call_ikbdraw):
        /*
         * call_ikbdraw(UBYTE b) is an ordinary internal C function.
         * ikbdraw's cmp.w #0xf6,d0 needs a clean, zero-extended byte in
         * d0 -- under -mfastcall b arrives there already, but only the
         * low byte is defined, so mask off the rest; without -mshort
         * the plain ABI now gives b a full 4-byte slot (low byte at
         * 7(sp)) instead of a 2-byte one.
         */
#if CONF_WITH_MFASTCALL
        and.l   #0xff,d0
#else
        moveq   #0,d0
        move.b  7(sp),d0                // raw IKBD byte (low byte of its slot)
#endif
        jra     ikbdraw

#endif /* CONF_WITH_FLEXCAN || CONF_SERIAL_IKBD || defined(MACHINE_LISA) */

#ifdef MACHINE_AMIGA

/******************************************************************************/
/* Call joyvec from C                                                         */
/******************************************************************************/

        .globl  C_SYM(call_joyvec)
C_SYM(call_joyvec):
        /*
         * call_joyvec(UBYTE *packet) is an ordinary internal C function:
         * under -mfastcall its one pointer arg arrives in a0 already,
         * not on the stack.
         */
#if !CONF_WITH_MFASTCALL
        move.l  4(sp),a0
#endif
        move.l  joyvec,a1
#ifdef __mcoldfire__
        lea     -44(sp),sp
        movem.l d2-d7/a2-a6,(sp)
#else
        movem.l d2-d7/a2-a6,-(sp)
#endif
        jsr     (a1)
#ifdef __mcoldfire__
        movem.l (sp),d2-d7/a2-a6
        lea     44(sp),sp
#else
        movem.l (sp)+,d2-d7/a2-a6
#endif
        rts

#endif /* MACHINE_AMIGA */
