/*
 * EmuCON2 assembler routines
 *
 * Copyright (C) 2013-2021 The EmuTOS development team
 *
 * Authors:
 *  RFB    Roger Burrows
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */
/* The standalone build does not include the kernel configuration headers. */
#define C_SYM1(prefix, name) prefix ## name
#define C_SYM0(prefix, name) C_SYM1(prefix, name)
#define C_SYM(name) C_SYM0(__USER_LABEL_PREFIX__, name)

/*
 * getwh()/getht() are called from C on both builds, but the two builds'
 * compilers disagree on whether a C symbol gets an assembly-visible leading
 * underscore.  C_SYM() in asmdefs.h uses GCC's own predefined macro for
 * whichever convention is actually active.
 */
        .globl  C_SYM(getwh),C_SYM(getht)

        .text


C_SYM(getwh):
        move.l  a2,-(sp)                // not a scratch reg for gcc
#ifdef __mcoldfire__
        .dc.w   0xa920                  // lineA init
#else
        .dc.w   0xa000                  // lineA init
#endif
        move.l  -44(a0),d0              // v_cel_mx/v_cel_my
        movea.l (sp)+,a2
        rts

C_SYM(getht):
        move.l  a2,-(sp)                // not a scratch reg for gcc
#ifdef __mcoldfire__
        .dc.w   0xa920                  // lineA init
#else
        .dc.w   0xa000                  // lineA init
#endif
        moveq   #0,d0
        move.w  -46(a0),d0              // v_cel_ht
        movea.l (sp)+,a2
        rts
