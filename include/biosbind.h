/*
 * biosbind.h - Bindings for BIOS access
 *
 * Copyright (C) 2001-2016 The EmuTOS development team
 *
 * Authors:
 *  MAD   Martin Doering
 *  LVL   Laurent Vogel
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */



#ifndef BIOSBIND_H
#define BIOSBIND_H

#include "config.h"
#include "../bios/bios.h"

#if CONF_WITH_NATIVE_ABI
#include "biosargs.h"
#endif
#ifdef __x86_64__
#include "asm.h"        /* kernel_trap() */
#endif

#define Getmpb(a) bios_v_l(0x0,a)
/* Kernel callers use physical devices, including the GEMDOS BIOS aliases.
 * The application-facing BIOS trap dispatch handles PROCESS redirection. */
#define Bconstat(a) bconstat(a)
#define Bconin(a) bconin(a)
#define Bconout(a,b) bconout(a,b)
#define Rwabs(a,b,c,d,e,lrec) bios_l_wlwwwl(0x4,a,b,c,d,e,lrec)
#define Setexc(a,b) bios_l_wl(0x5,a,b)
#define Tickcal() bios_l_v(0x6)
#define Getbpb(a) bios_l_w(0x7,a)
#define Bcostat(a) bcostat(a)
#define Mediach(a) bios_l_w(0x9,a)
#define Drvmap() bios_l_v(0xa)
#define Kbshift(a) bios_l_w(0xb,a)

/*
 * x86-64 calling convention (bios/arch/x86_64/trap.h): kernel_trap()'s
 * first argument packs trap_class << 32 | function_number (13 = the
 * historic m68k BIOS trap number, kept here as a literal the same way
 * m68k's own "trap #13" below is a literal -- neither wants a dependency
 * on that arch-internal header), the next four are the real arguments.
 * Every one of these calls fits in the 4 the convention provides except
 * Rwabs, which -- like ARM -- passes a bios_lrwabs_args struct pointer as
 * its one real argument instead. This is a plain, ordinary C function
 * call, not `syscall`: see trap.h's own comment on why kernel-mode code
 * (every caller of these bindings, there being no real ring-3 process yet)
 * must not use the actual `syscall` instruction to reach the dispatcher.
 */

static __inline__ void bios_v_l(int op, long a)
{
#ifdef __arm__
    register long _r0 __asm__("r0")=(long)(op);
    register long _r1 __asm__("r1")=(long)(a);
    __asm__ volatile (
        "svc 13"
        :
          /* r0-r1 are marked as output, as they are clobbered, but since they are used for input, we can't put them in the clobber list */
          "=r"(_r0), "=r"(_r1)
        : "r"(_r0), "r"(_r1)
        : "r2", "r3", "r12", "lr",  "memory", "cc"
    );
#elif defined(__x86_64__)
    kernel_trap(((long)13 << 32) | (unsigned)op, a, 0, 0, 0);
#else
    __asm__ volatile (
        "move.l  %1,-(sp)\n\t"
        "move.w  %0,-(sp)\n\t"
        "trap    #13\n\t"
        "addq.l  #6,sp"
         :
         : "nr"(op), "ir"(a)
         : "d0", "d1", "d2", "a0", "a1", "a2", "memory", "cc"
        );
#endif
}

static __inline__ void bios_v_ww(int op, short a, short b)
{
#ifdef __arm__
    register long _r0 __asm__("r0")=(long)(op);
    register long _r1 __asm__("r1")=(long)(a);
    register long _r2 __asm__("r2")=(long)(b);
    __asm__ volatile (
        "svc 13"
        :
          /* r0-r2 are marked as output, as they are clobbered, but since they are used for input, we can't put them in the clobber list */
          "=r"(_r0), "=r"(_r1), "=r"(_r2)
        : "r"(_r0), "r"(_r1), "r"(_r2)
        : "r3", "r12", "lr",  "memory", "cc"
    );
#elif defined(__x86_64__)
    kernel_trap(((long)13 << 32) | (unsigned)op, a, b, 0, 0);
#else
    __asm__ volatile (
        "move.w  %2,-(sp)\n\t"
        "move.w  %1,-(sp)\n\t"
        "move.w  %0,-(sp)\n\t"
        "trap    #13\n\t"
        "addq.l  #6,sp"
         :
         : "nr"(op), "nr"(a), "nr"(b)
         : "d0", "d1", "d2", "a0", "a1", "a2", "memory", "cc"
        );
#endif
}



static __inline__ short bios_w_w(int op, short a)
{
#ifdef __arm__
    register long _r0 __asm__("r0")=(long)(op);
    register long _r1 __asm__("r1")=(long)(a);
    __asm__ volatile (
        "svc 13"
        : "=r"(_r0),
          /* r1 is marked as output, as it's clobbered, but since they are used for input, we can't put it in the clobber list */
          "=r"(_r1)
        : "r"(_r0), "r"(_r1)
        : "r2", "r3", "r12", "lr",  "memory", "cc"
    );
    return (short)_r0;
#elif defined(__x86_64__)
    return (short)kernel_trap(((long)13 << 32) | (unsigned)op, a, 0, 0, 0);
#else
    register long retval __asm__("d0");

    __asm__ volatile (
        "move.w  %2,-(sp)\n\t"
        "move.w  %1,-(sp)\n\t"
        "trap    #13\n\t"
        "addq.l  #4,sp"
         : "=r"(retval)
         : "nr"(op), "nr"(a)
         : "d1", "d2", "a0", "a1", "a2", "memory", "cc"
        );
    return retval;
#endif
}

static __inline__ long bios_l_v(int op)
{
#ifdef __arm__
    register long _r0 __asm__("r0")=(long)(op);
    __asm__ volatile (
        "svc 13"
        : "=r"(_r0)
        : "r"(_r0)
        : "r1", "r2", "r3", "r12", "lr",  "memory", "cc"
    );
    return _r0;
#elif defined(__x86_64__)
    return kernel_trap(((long)13 << 32) | (unsigned)op, 0, 0, 0, 0);
#else
    register long retval __asm__("d0");

    __asm__ volatile (
        "move.w  %1,-(sp)\n\t"
        "trap    #13\n\t"
        "addq.l  #2,sp"
         : "=r"(retval)
         : "nr"(op)
         : "d1", "d2", "a0", "a1", "a2", "memory", "cc"
        );
    return retval;
#endif
}

static __inline__ long bios_l_w(int op, short a)
{
#ifdef __arm__
    register long _r0 __asm__("r0")=(long)(op);
    register long _r1 __asm__("r1")=(long)(a);
    __asm__ volatile (
        "svc 13"
        : "=r"(_r0),
          /* r1 is marked as output, as it's clobbered, but since they are used for input, we can't put it in the clobber list */
          "=r"(_r1)
        : "r"(_r0), "r"(_r1)
        : "r2", "r3", "r12", "lr",  "memory", "cc"
    );
    return _r0;
#elif defined(__x86_64__)
    return kernel_trap(((long)13 << 32) | (unsigned)op, a, 0, 0, 0);
#else
    register long retval __asm__("d0");

    __asm__ volatile (
        "move.w  %2,-(sp)\n\t"
        "move.w  %1,-(sp)\n\t"
        "trap    #13\n\t"
        "addq.l  #4,sp"
         : "=r"(retval)
         : "nr"(op), "nr"(a)
         : "d1", "d2", "a0", "a1", "a2", "memory", "cc"
        );
    return retval;
#endif
}

static __inline__ long bios_l_ww(int op, short a, short b)
{
#ifdef __arm__
    register long _r0 __asm__("r0")=(long)(op);
    register long _r1 __asm__("r1")=(long)(a);
    register long _r2 __asm__("r2")=(long)(b);
    __asm__ volatile (
        "svc 13"
        : "=r"(_r0),
          /* r1-r2 are marked as output, as they are clobbered, but since they are used for input, we can't put them in the clobber list */
          "=r"(_r1), "=r"(_r2)
        : "r"(_r0), "r"(_r1), "r"(_r2)
        : "r3", "r12", "lr",  "memory", "cc"
    );
    return _r0;
#elif defined(__x86_64__)
    return kernel_trap(((long)13 << 32) | (unsigned)op, a, b, 0, 0);
#else
    register long retval __asm__("d0");

    __asm__ volatile (
        "move.w  %3,-(sp)\n\t"
        "move.w  %2,-(sp)\n\t"
        "move.w  %1,-(sp)\n\t"
        "trap    #13\n\t"
        "addq.l  #6,sp"
         : "=r"(retval)
         : "nr"(op), "nr"(a), "nr"(b)
         : "d1", "d2", "a0", "a1", "a2", "memory", "cc"
        );
    return retval;
#endif
}

static __inline__ long bios_l_wl(int op, short a, long b)
{
#ifdef __arm__
    register long _r0 __asm__("r0")=(long)(op);
    register long _r1 __asm__("r1")=(long)(a);
    register long _r2 __asm__("r2")=(long)(b);
    __asm__ volatile (
        "svc 13"
        : "=r"(_r0),
          /* r1-r2 are marked as output, as they are clobbered, but since they are used for input, we can't put them in the clobber list */
          "=r"(_r1), "=r"(_r2)
        : "r"(_r0), "r"(_r1), "r"(_r2)
        : "r3", "r12", "lr",  "memory", "cc"
    );
    return _r0;
#elif defined(__x86_64__)
    return kernel_trap(((long)13 << 32) | (unsigned)op, a, b, 0, 0);
#else
    register long retval __asm__("d0");

    __asm__ volatile (
        "move.l  %3,-(sp)\n\t"
        "move.w  %2,-(sp)\n\t"
        "move.w  %1,-(sp)\n\t"
        "trap    #13\n\t"
        "addq.l  #8,sp"
         : "=r"(retval)
         : "nr"(op), "nr"(a), "ir"(b)
         : "d1", "d2", "a0", "a1", "a2", "memory", "cc"
        );
    return retval;
#endif
}

static __inline__ long
bios_l_wlwwwl(int op, short a, long b, short c, short d, short e, long f)
{
#if CONF_WITH_NATIVE_ABI
    /*
     * lrwabs() needs 6 real arguments; the trap convention only delivers
     * 4 in registers (ARM's _biostrap, x86-64's trap.c dispatch alike),
     * so pass them via a bios_lrwabs_args struct instead (biosargs.h).
     * See kelihlodversson/pTOS#217.
     */
    struct bios_lrwabs_args args;

    args.r_w = a;
    args.adr = (void *)b;
    args.numb = c;
    args.first = d;
    args.drive = e;
    args.lfirst = f;
#endif
#ifdef __arm__
    register long _r0 __asm__("r0")=(long)(op);
    register long _r1 __asm__("r1");

    _r1 = (long)&args;

    __asm__ volatile (
        "svc 13"
        : "=r"(_r0)
        : "r"(_r0), "r"(_r1)
        : "r2", "r3", "r4", "r12", "lr",  "memory", "cc"
    );
    return _r0;
#elif defined(__x86_64__)
    return kernel_trap(((long)13 << 32) | (unsigned)op, (long)&args, 0, 0, 0);
#else
    register long retval __asm__("d0");

    __asm__ volatile (
        "move.l  %7,-(sp)\n\t"
        "move.w  %6,-(sp)\n\t"
        "move.w  %5,-(sp)\n\t"
        "move.w  %4,-(sp)\n\t"
        "move.l  %3,-(sp)\n\t"
        "move.w  %2,-(sp)\n\t"
        "move.w  %1,-(sp)\n\t"
        "trap    #13\n\t"
        "lea     18(sp),sp"
         : "=r"(retval)
         : "nr"(op), "nr"(a), "ir"(b), "nr"(c), "nr"(d), "nr"(e), "ir"(f)
         : "d1", "d2", "a0", "a1", "a2", "memory", "cc"
        );
    return retval;
#endif
}

#endif /* BIOSBIND_H */
