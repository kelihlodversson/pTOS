/*
 * asm.h - Assembler help routines
 *
 * Copyright (C) 2001-2022 The EmuTOS development team
 *
 * Authors:
 *  LVL   Laurent Vogel
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

/*
 * This file contains two types of item:
 * . function prototypes for functions in miscasm.S
 * . macros/inline functions to perform functions not directly available from C
 *
 * available macros:
 *
 * WORD set_sr(WORD new);
 *   sets sr to the new value, and return the old sr value
 * WORD get_sr(void);
 *   returns the current value of sr. the CCR bits are not meaningful.
 * void regsafe_call(void *addr);
 *   Do a subroutine call with saving/restoring the CPU registers
 * void delay_loop(ULONG loopcount);
 *   Loops for the specified loopcount.
 *
 * For clarity, please add such two lines above when adding
 * new macros below.
 */

#ifndef ASM_H
#define ASM_H

#include "config.h"

/* External function doing nothing */
extern void just_rts(void);

/* GEMDOS Pexec() trap wrapper from miscasm.S: reentrant, and its
 * arguments are explicitly typed (not variadic), so unlike the old
 * "extern long trap1(int, ...)" it replaced, it needs no
 * -mshort-independent replacement -- see #300 and the trap1_v()/
 * trap1_w()/... comment below. */
#if !CONF_WITH_KCALL
extern long trap1_pexec(short mode, const char *path, const char *tail,
        const char *env);
#endif

/*
 * Typed trap #1 (GEMDOS) call primitives: trap1_<shape>(function, args...)
 * pushes the GEMDOS function number and each argument explicitly sized
 * ('w' a 16-bit word, 'l' a 32-bit long or pointer), one letter per
 * argument after the function number.
 *
 * A plain C varargs call -- the kernel used to route every GEMDOS call
 * through "extern long trap1(int, ...)", relying on the compiler to
 * push each argument at its declared width -- only produces the stack
 * layout GEMDOS expects when the C default argument promotion of a
 * vararg matches that width, i.e. when int is 16 bits (-mshort). With
 * -mshort no longer used for the kernel m68k build (#300), int is 32
 * bits and trap1(int, ...) would push every argument as a promoted
 * 32-bit int, corrupting calls that expect a word. These macros push
 * exactly the bytes GEMDOS expects regardless of int's width, modeled
 * on lib/pt-libc's arch/m68k trap_1_* bindings.
 *
 * Contract, uniform across every trap1_<shape> below: callee-cleanup
 * (the "addq.l #N,sp" after the trap undoes this macro's own pushes;
 * the caller pushes/frees nothing extra). Each 'w' argument is
 * explicitly narrowed to `short` before the push (see each macro's own
 * "short _a = ..." line), so it needs no pre-extension by the caller
 * regardless of -mfastcall -- the narrowing happens inside the macro,
 * not at the call site. Clobbers d1/d2/a0/a1/a2 plus memory/cc, listed
 * in each macro's own asm constraints, matching what a real GEMDOS
 * trap handler is free to touch.
 */
#define trap1_v(n)                                              \
__extension__                                                   \
({                                                               \
    register long retvalue __asm__("d0");                       \
                                                                  \
    __asm__ volatile                                             \
    (                                                            \
        "move.w  %1,-(sp)\n\t"                                   \
        "trap    #1\n\t"                                         \
        "addq.l  #2,sp"                                          \
    : "=r"(retvalue)                    /* outputs */            \
    : "g"((short)(n))                   /* inputs  */            \
    : "d1", "d2", "a0", "a1", "a2", "memory", "cc" /* clobbered */ \
    );                                                           \
    retvalue;                                                    \
})

#define trap1_w(n, a)                                            \
__extension__                                                    \
({                                                                \
    register long retvalue __asm__("d0");                        \
    short _a = (short)(a);                                       \
                                                                   \
    __asm__ volatile                                              \
    (                                                             \
        "move.w  %2,-(sp)\n\t"                                    \
        "move.w  %1,-(sp)\n\t"                                    \
        "trap    #1\n\t"                                          \
        "addq.l  #4,sp"                                           \
    : "=r"(retvalue)                    /* outputs */             \
    : "g"((short)(n)), "r"(_a)          /* inputs  */             \
    : "d1", "d2", "a0", "a1", "a2", "memory", "cc" /* clobbered */ \
    );                                                            \
    retvalue;                                                     \
})

#define trap1_ww(n, a, b)                                        \
__extension__                                                    \
({                                                                \
    register long retvalue __asm__("d0");                        \
    short _a = (short)(a);                                       \
    short _b = (short)(b);                                       \
                                                                   \
    __asm__ volatile                                              \
    (                                                             \
        "move.w  %3,-(sp)\n\t"                                    \
        "move.w  %2,-(sp)\n\t"                                    \
        "move.w  %1,-(sp)\n\t"                                    \
        "trap    #1\n\t"                                          \
        "addq.l  #6,sp"                                           \
    : "=r"(retvalue)                    /* outputs */             \
    : "g"((short)(n)), "r"(_a), "r"(_b) /* inputs  */             \
    : "d1", "d2", "a0", "a1", "a2", "memory", "cc" /* clobbered */ \
    );                                                            \
    retvalue;                                                     \
})

#define trap1_wl(n, a)                                            \
__extension__                                                     \
({                                                                 \
    register long retvalue __asm__("d0");                         \
    long _a = (long)(a);                                          \
                                                                    \
    __asm__ volatile                                               \
    (                                                              \
        "move.l  %2,-(sp)\n\t"                                     \
        "move.w  %1,-(sp)\n\t"                                     \
        "trap    #1\n\t"                                           \
        "addq.l  #6,sp"                                            \
    : "=r"(retvalue)                    /* outputs */              \
    : "g"((short)(n)), "r"(_a)          /* inputs  */              \
    : "d1", "d2", "a0", "a1", "a2", "memory", "cc" /* clobbered */  \
    );                                                              \
    retvalue;                                                       \
})

#define trap1_wlw(n, a, b)                                          \
__extension__                                                       \
({                                                                   \
    register long retvalue __asm__("d0");                           \
    long _a = (long)(a);                                            \
    short _b = (short)(b);                                          \
                                                                      \
    __asm__ volatile                                                 \
    (                                                                \
        "move.w  %3,-(sp)\n\t"                                       \
        "move.l  %2,-(sp)\n\t"                                       \
        "move.w  %1,-(sp)\n\t"                                       \
        "trap    #1\n\t"                                             \
        "addq.l  #8,sp"                                              \
    : "=r"(retvalue)                    /* outputs */                \
    : "g"((short)(n)), "r"(_a), "r"(_b) /* inputs  */                \
    : "d1", "d2", "a0", "a1", "a2", "memory", "cc" /* clobbered */    \
    );                                                                \
    retvalue;                                                         \
})

#define trap1_wlww(n, a, b, c)                                        \
__extension__                                                         \
({                                                                     \
    register long retvalue __asm__("d0");                             \
    long _a = (long)(a);                                              \
    short _b = (short)(b);                                            \
    short _c = (short)(c);                                            \
                                                                        \
    __asm__ volatile                                                   \
    (                                                                  \
        "move.w  %4,-(sp)\n\t"                                         \
        "move.w  %3,-(sp)\n\t"                                         \
        "move.l  %2,-(sp)\n\t"                                         \
        "move.w  %1,-(sp)\n\t"                                         \
        "trap    #1\n\t"                                               \
        "lea     10(sp),sp"                                            \
    : "=r"(retvalue)                              /* outputs */        \
    : "g"((short)(n)), "r"(_a), "r"(_b), "r"(_c)  /* inputs  */        \
    : "d1", "d2", "a0", "a1", "a2", "memory", "cc" /* clobbered */      \
    );                                                                  \
    retvalue;                                                           \
})

#define trap1_wwll(n, a, b, c)                                          \
__extension__                                                           \
({                                                                       \
    register long retvalue __asm__("d0");                               \
    short _a = (short)(a);                                              \
    long  _b = (long)(b);                                               \
    long  _c = (long)(c);                                               \
                                                                          \
    __asm__ volatile                                                     \
    (                                                                    \
        "move.l  %4,-(sp)\n\t"                                           \
        "move.l  %3,-(sp)\n\t"                                           \
        "move.w  %2,-(sp)\n\t"                                           \
        "move.w  %1,-(sp)\n\t"                                           \
        "trap    #1\n\t"                                                 \
        "lea     12(sp),sp"                                              \
    : "=r"(retvalue)                              /* outputs */          \
    : "g"((short)(n)), "r"(_a), "r"(_b), "r"(_c)  /* inputs  */          \
    : "d1", "d2", "a0", "a1", "a2", "memory", "cc" /* clobbered */        \
    );                                                                    \
    retvalue;                                                             \
})

/* MiNT directory records have two WORDs followed by four LONGs.
 * Label reads have two LONG pointers and a final WORD capacity. */
static __inline__ long trap1_wwllll(short fn, short size, long handle,
                                    void *name, void *attr, void *status)
{
    register long result __asm__("d0");
    __asm__ volatile ("move.l %6,-(sp)\n\tmove.l %5,-(sp)\n\t"
                      "move.l %4,-(sp)\n\tmove.l %3,-(sp)\n\t"
                      "move.w %2,-(sp)\n\tmove.w %1,-(sp)\n\t"
                      "trap #1\n\tlea 20(sp),sp"
                      : "=r"(result)
                      : "r"(fn), "r"(size), "r"(handle), "r"(name),
                        "r"(attr), "r"(status)
                      : "d1", "d2", "a0", "a1", "a2", "memory", "cc");
    return result;
}

static __inline__ long trap1_llw(short fn, long first, long second, short last)
{
    register long result __asm__("d0");
    __asm__ volatile ("move.w %4,-(sp)\n\tmove.l %3,-(sp)\n\t"
                      "move.l %2,-(sp)\n\tmove.w %1,-(sp)\n\t"
                      "trap #1\n\tlea 12(sp),sp"
                      : "=r"(result)
                      : "r"(fn), "r"(first), "r"(second), "r"(last)
                      : "d1", "d2", "a0", "a1", "a2", "memory", "cc");
    return result;
}

static __inline__ long trap1_wllw(short fn, const char *path, char *label, short size)
{
    return trap1_llw(fn, (long)path, (long)label, size);
}

#if CONF_WITH_PROCESS_FILES
static __inline__ long trap1_lll(short fn, long first, long second, long third)
{
    register long result __asm__("d0");
    __asm__ volatile ("move.l %4,-(sp)\n\tmove.l %3,-(sp)\n\t"
                      "move.l %2,-(sp)\n\tmove.w %1,-(sp)\n\t"
                      "trap #1\n\tlea 14(sp),sp"
                      : "=r"(result)
                      : "r"(fn), "r"(first), "r"(second), "r"(third)
                      : "d1", "d2", "a0", "a1", "a2", "memory", "cc");
    return result;
}
#endif

/* Wrapper around the STOP instruction. This preserves SR. */
extern void stop_until_interrupt(void);

/* The kernel has an assembly entry, while native userspace compiles for
 * the library's own ABI. */
#if defined(LIBAES_CONTEXTS) || defined(DESK_USERLAND)
static __inline__ WORD mul_div_round(WORD a, WORD b, WORD divisor)
{
    LONG doubled = ((LONG)a * b * 2) / divisor;
    return (WORD)((doubled + (doubled >= 0 ? 1 : -1)) / 2);
}
#else
WORD mul_div_round(WORD mult1, WORD mult2, WORD divisor);
#endif

/* protect d2/a2 when calling external user-supplied code */
LONG protect_v(LONG (*func)(void));
LONG protect_w(LONG (*func)(WORD), WORD);
void protect_wv(void (*func)(WORD), WORD);
LONG protect_l(LONG (*func)(LONG), LONG);
void protect_lv(void (*func)(LONG), LONG);
LONG protect_ww(LONG (*func)(WORD, WORD), WORD, WORD);
LONG protect_wlwwwl(LONG (*func)(WORD, LONG, WORD, WORD, WORD, LONG), WORD, LONG, WORD, WORD, WORD, LONG);
ULONG protect_wwwwww(ULONG (*func)(WORD, WORD, WORD, WORD, WORD, WORD), WORD, WORD, WORD, WORD, WORD, WORD);

/*
 * Push/Pop registers from stack, with ColdFire support.
 * This is intended to be used inside inline assembly.
 * Borrowed from MiNTLib:
 * https://github.com/freemint/mintlib/blob/master/include/compiler.h
 */
#ifdef __mcoldfire__

#define PUSH_SP(regs,size)              \
    "lea     -" #size "(sp),sp\n\t"     \
    "movem.l " regs ",(sp)\n\t"

#define POP_SP(regs,size)               \
    "movem.l (sp)," regs "\n\t"         \
    "lea     " #size "(sp),sp\n\t"

#else

#define PUSH_SP(regs,size)              \
    "movem.l " regs ",-(sp)\n\t"

#define POP_SP(regs,size)               \
    "movem.l (sp)+," regs "\n\t"

#endif

/*
 * Important note for the macros below:
 * Source: https://gcc.gnu.org/onlinedocs/gcc/Extended-Asm.html#InputOperands
 * Do not modify the contents of input-only operands (except for inputs tied to
 * outputs). The compiler assumes that on exit from the asm statement these
 * operands contain the same values as they had before executing the statement.
 */

/*
 * Pseudo-prototype for macro: void swpw(byref WORD val);
 *   swap endianness of val, 16 bits only.
 */

#ifdef __mcoldfire__
#define swpw(a)                           \
  __extension__                           \
  ({long _tmp;                            \
    __asm__ volatile                      \
    ("move.w  %0,%1\n\t"                  \
     "lsl.l   #8,%0\n\t"                  \
     "lsr.l   #8,%1\n\t"                  \
     "move.b  %1,%0"                      \
    : "=d"(a), "=d"(_tmp) /* outputs */   \
    : "0"(a)     /* inputs  */            \
    : "cc"       /* clobbered */          \
    );                                    \
  })
#else
#define swpw(a)                           \
  __asm__ volatile                        \
  ("ror   #8,%0"                          \
  : "=d"(a)          /* outputs */        \
  : "0"(a)           /* inputs  */        \
  : "cc"             /* clobbered */      \
  )
#endif

/* Copy and swap an UWORD from *src to *dest */
static __inline__ void swpcopyw(const UWORD* src, UWORD* dest)
{
    const UBYTE_ALIAS* s = (const UBYTE_ALIAS*)src;
    UBYTE_ALIAS* d = (UBYTE_ALIAS*)dest;

    d[0] = s[1];
    d[1] = s[0];
}

/*
 * Pseudo-prototype for macro: void swpl(byref LONG val);
 *   swap endianness of val, 32 bits only.
 *   e.g. ABCD => DCBA
 */

#ifdef __mcoldfire__
#define swpl(a)                           \
  __extension__                           \
  ({long _tmp;                            \
    __asm__ volatile                      \
    ("move.b  (%1),%0\n\t"                \
     "move.b  3(%1),(%1)\n\t"             \
     "move.b  %0,3(%1)\n\t"               \
     "move.b  1(%1),%0\n\t"               \
     "move.b  2(%1),1(%1)\n\t"            \
     "move.b  %0,2(%1)"                   \
    : "=d"(_tmp)      /* outputs */       \
    : "a"(&a)        /* inputs  */        \
    : "cc", "memory" /* clobbered */      \
    );                                    \
  })
#else
#define swpl(a)                           \
  __asm__ volatile                        \
  ("ror   #8,%0\n\t"                      \
   "swap  %0\n\t"                         \
   "ror   #8,%0"                          \
  : "=d"(a)          /* outputs */        \
  : "0"(a)           /* inputs  */        \
  : "cc"             /* clobbered */      \
  )
#endif


/*
 * Pseudo-prototype for macro: void swpw2(byref ULONG val);
 *   swap endianness of val, treated as two 16-bit words.
 *   e.g. ABCD => BADC
 */

#ifdef __mcoldfire__
#define swpw2(a)                          \
  __extension__                           \
  ({unsigned long _tmp;                   \
    __asm__ volatile                      \
    ("move.b  (%1),%0\n\t"                \
     "move.b  1(%1),(%1)\n\t"             \
     "move.b  %0,1(%1)\n\t"               \
     "move.b  2(%1),%0\n\t"               \
     "move.b  3(%1),2(%1)\n\t"            \
     "move.b  %0,3(%1)"                   \
    : "=d"(_tmp)     /* outputs */        \
    : "a"(&a)        /* inputs  */        \
    : "cc", "memory" /* clobbered */      \
    );                                    \
  })
#else
#define swpw2(a)                          \
  __asm__ volatile                        \
  ("ror   #8,%0\n\t"                      \
   "swap  %0\n\t"                         \
   "ror   #8,%0\n\t"                      \
   "swap  %0"                             \
  : "=d"(a)          /* outputs */        \
  : "0"(a)           /* inputs  */        \
  : "cc"             /* clobbered */      \
  )
#endif


/*
 * Pseudo-prototype for macro: void rolw1(byref WORD x);
 *  rotates x leftwards by 1 bit
 */
#ifndef __mcoldfire__
#define rolw1(x)                    \
    __asm__ volatile                \
    ("rol.w #1,%1"                  \
    : "=d"(x)       /* outputs */   \
    : "0"(x)        /* inputs */    \
    : "cc"          /* clobbered */ \
    )
#else
#define rolw1(x)    ((x)=((x)>>15)|((x)<<1))
#endif


/*
 * Pseudo-prototype for macro: void rorw1(byref WORD x);
 *  rotates x rightwards by 1 bit
 */
#ifndef __mcoldfire__
#define rorw1(x)                    \
    __asm__ volatile                \
    ("ror.w #1,%1"                  \
    : "=d" (x)      /* outputs */   \
    : "0" (x)       /* inputs */    \
    : "cc"          /* clobbered */ \
    )
#else
#define rorw1(x)    ((x)=((x)>>1)|((x)<<15))
#endif


/*
 * Pseudo-prototype for macro: void roll(byref ULONG x, WORD count);
 *  rotates x leftwards by count bits
 */
#ifdef __mcoldfire__
#define roll(x,n)    x=(x>>(32-(n)))|(x<<(n))
#else
#define roll(x,n)                   \
    __asm__ volatile                \
    ("rol.l %2,%1"                  \
    : "=d"(x)       /* outputs */   \
    : "0"(x),"I"(n) /* inputs */    \
    : "cc"          /* clobbered */ \
    )
#endif


/*
 * Pseudo-prototype for macro: void rorl(byref ULONG x, WORD count);
 *  rotates x rightwards by count bits
 */
#ifdef __mcoldfire__
#define rorl(x,n)    x=(x<<(32-(n)))|(x>>(n))
#else
#define rorl(x,n)                   \
    __asm__ volatile                \
    ("ror.l %2,%1"                  \
    : "=d"(x)       /* outputs */   \
    : "0"(x),"I"(n) /* inputs */    \
    : "cc"          /* clobbered */ \
    )
#endif


/*
 * Warning: The following macros use "memory" in the clobber list,
 * even if the memory is not modified. On ColdFire, this is necessary
 * to prevent these instructions being reordered by the compiler.
 *
 * Apparently, this is standard GCC behaviour (RFB 2012).
 */


/*
 * WORD set_sr(WORD new);
 *   sets sr to the new value, and return the old sr value
 */

extern void disable_interrupts(void);
extern void enable_interrupts(void);

#define set_sr(a)                         \
__extension__                             \
({short _r, _a = (a);                     \
  __asm__ volatile                        \
  ("move.w sr,%0\n\t"                     \
   "move.w %1,sr"                         \
  : "=&d"(_r)        /* outputs */        \
  : "nd"(_a)         /* inputs  */        \
  : "cc", "memory"   /* clobbered */      \
  );                                      \
  _r;                                     \
})


/*
 * WORD get_sr(void);
 *   returns the current value of sr.
 */

#define get_sr()                          \
__extension__                             \
({short _r;                               \
  __asm__ volatile                        \
  ("move.w sr,%0"                         \
  : "=dm"(_r)        /* outputs */        \
  :                  /* inputs  */        \
  : "cc", "memory"   /* clobbered */      \
  );                                      \
  _r;                                     \
})

/*
 * void regsafe_call(void *addr)
 *   Saves all registers to the stack, calls the function
 *   that addr points to, and restores the registers afterwards.
 */
#ifdef __mcoldfire__
#define regsafe_call(addr)                         \
__extension__                                      \
({__asm__ volatile ("lea     -60(sp),sp\n\t"       \
                    "movem.l d0-d7/a0-a6,(sp)\n\t" \
                    "jsr (%0)\n\t"                 \
                    "movem.l (sp),d0-d7/a0-a6\n\t" \
                    "lea     60(sp),sp"            \
                    : : "a"(addr): "memory");      \
})
#else
#define regsafe_call(addr)                         \
__extension__                                      \
({__asm__ volatile ("movem.l d0-d7/a0-a6,-(sp)\n\t"\
                    "jsr (%0)\n\t"                 \
                    "movem.l (sp)+,d0-d7/a0-a6"    \
                    : : "a"(addr): "memory");      \
})
#endif

/*
 * Loops for the specified count; for a 1 millisecond delay on the
 * current system, use the value in the global 'loopcount_1_msec'.
 */
#define delay_loop(count)                   \
  __extension__                             \
  ({ULONG _count = (count);                 \
    __asm__ volatile                        \
    ("0:\n\t"                               \
     "subq.l #1,%0\n\t"                     \
     "jpl    0b"                            \
    : "=d"(_count)      /* outputs */       \
    : "0"(_count)       /* inputs  */       \
    : "cc", "memory"    /* clobbered */     \
    );                                      \
  })

/*
 * Reassembles a LONG from two big-endian WORDs by value, not by
 * reinterpreting the WORD array's storage as a LONG: pw[i]/pw[i+1] are
 * read as WORDs and combined arithmetically, so this never aliases a
 * WORD lvalue through a LONG pointer (undefined behaviour under
 * strict aliasing, however harmless it happens to be on this target).
 * Used to reconstruct a real LONG/pointer argument that spans two
 * consecutive words of a packed BIOS/XBIOS/GEMDOS trap frame -- see
 * bios/bios.c, bios/xbios.c and bdos/bdosmain.c's own PWLONG macros.
 */
static __inline__ ULONG pwlong(const WORD *pw, unsigned i)
{
    return ((ULONG)(UWORD)pw[i] << 16) | (UWORD)pw[i + 1];
}

#endif /* ASM_H */
