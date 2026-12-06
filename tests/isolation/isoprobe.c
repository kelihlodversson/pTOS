/*
 * isoprobe.c - the program the isolation suite (isolation.c) launches (#572)
 *
 * A standalone TOS program, not a ptest suite: it does the one thing the
 * first character of its command tail names, at the address after it, and
 * says what became of it.  The suite starts it once per forbidden access.
 *
 *     0            exit with 42 (a program enters user mode and leaves it)
 *     r <addr>     read a long word at the address
 *     w <addr>     write a long word there
 *     x <addr>     jump to it
 *     p            execute an instruction only the supervisor may
 *     c <a> <v>    read a long word at <a>; 99 if it is <v>, a value another
 *                  process put there that this one must not see
 *     s <a> <v>    store <v> at <a>
 *
 * An access that is allowed returns 7 (SURVIVED).  One that is not is a fault
 * of this process, which the kernel ends: the exit code the suite sees is
 * the kernel's, and nothing after the access runs.
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

#include "../launch.h"
#include "../entry_args.h"
#include <mint/osbind.h>
#include "include/mmapcall.h"
#if defined(__m68k__) && defined(TEST_WITH_USER_ASPACE)
#include <mint/mintbind.h>
#include "../../include/psetunimpl.h"
#include "../../include/gemerror.h"
#endif

#define SURVIVED 7
#define BROKEN   99

static unsigned long hex(const char **p)
{
    unsigned long v = 0;

    while (**p == ' ')
        (*p)++;
    for (;; (*p)++)
    {
        char c = **p;

        if (c >= '0' && c <= '9')
            v = v << 4 | (unsigned long)(c - '0');
        else if (c >= 'a' && c <= 'f')
            v = v << 4 | (unsigned long)(c - 'a' + 10);
        else
            return v;
    }
}

#if defined(__m68k__) && defined(TEST_WITH_USER_ASPACE)
static long unexpected_fallback(void)
{
    Pterm(BROKEN);
    return BROKEN;
}

extern void line_a_handler(void) __asm__("isolation_line_a_handler");
__asm__(".text\n"
        ".even\n"
        ".globl isolation_line_a_handler\n"
        "isolation_line_a_handler:\n"
        "move.l (%sp),%a0\n"
        "moveq #0,%d0\n"
        "move.w -2(%a0),%d0\n"
        "rts");

#ifdef TEST_WITH_MMAP
static long executable_stub(unsigned short instruction)
{
    long page = mm_map(0, 1, PROT_READ | PROT_WRITE, 0);
    volatile unsigned short *words = (volatile unsigned short *)page;

    if (page <= 0)
        return 0;
    words[0] = instruction;
    words[1] = 0x4e75;                 /* RTS */
    /* Adding EXEC pushes the data and invalidates the instruction cache. */
    return mm_prot(page, 1, PROT_READ | PROT_EXEC) == 0 ? page : 0;
}
#endif

#ifdef TEST_WITH_M68K_LINE_F
extern void line_f_handler(void) __asm__("isolation_line_f_handler");
__asm__(".text\n"
        ".even\n"
        ".globl isolation_line_f_handler\n"
        "isolation_line_f_handler:\n"
        "move.l (%sp),%a0\n"
        "cmpi.w #0xf880,-2(%a0)\n"
        "bne 1f\n"
        "cmpi.w #0x4afc,(%a0)\n"
        "bne 1f\n"
        "addq.l #2,(%sp)\n"
        "moveq #37,%d0\n"
        "rts\n"
        "1: illegal");
#endif
#endif

#if defined(__mc68000__) || defined(__arm__)
/*
 * The address-translation cache and the context switch (#737): the parent
 * has a page of its own at an address, and so has each of these probes; what
 * each sees there is its own.  The calls that change a mapping the CPU has
 * already used (a warm entry) must take effect at once.
 */
#define RW (PROT_READ | PROT_WRITE)

/* a page of our own at <a>: it is new (zeros, not the page of another process there), and holds what is written */
static int own_page(unsigned long a, unsigned long v)
{
    volatile unsigned long *q = (volatile unsigned long *)a;

    if (mm_map((long)a, 1, RW, 1) != (long)a)
        return 0;
    if (*q != 0)
        return 0;
    *q = v;
    return *q == v;
}
#endif

int main(int argc, char **argv)
{
    const char *t = test_entry_argument(argc, argv);
    char op = t[0];
    unsigned long a, v;
    volatile unsigned long *p;

#ifdef TEST_NATIVE_ELF_ENTRY
    t = argc > 2 ? argv[2] : "";
    a = hex(&t);
    t = argc > 3 ? argv[3] : "";
    v = hex(&t);
#else
    if (*t) t++;
    a = hex(&t);
    v = hex(&t);
#endif
    p = (volatile unsigned long *)a;

    switch (op)
    {
    case 'n':
    {
        if (test_launch(0, "C:\\ISOPROBE.TOS", "0") != 42)
            return BROKEN;
        if (test_launch(0, "C:\\ISOPROBE.TOS", "p") != 0xffffL)
            return BROKEN;
        if (test_launch(0, "C:\\ISOPROBE.TOS", "t") != 44)
            return BROKEN;
        return 43;
    }
    case 't':
        /* Deliberately retain a page: this checks resident exit ordering,
         * rather than the non-resident resource-baseline checks below. */
        Ptermres(4096L, 44);
        return BROKEN;
    case '0':
        return 42;
    case 'r':
        v = *p;
        break;
    case 'w':
        *p = 0x5a5a5a5aUL;
        break;
    case 'x':
        ((void (*)(void))a)();
        break;
    case 'p':
#if defined(__arm__)
        __asm__ volatile ("mrc p15, 0, %0, c1, c0, 0" : "=r" (v));
#elif defined(__mc68000__)
        __asm__ volatile ("reset");
#endif
        break;
    case 'c':
        if (*p == v)
            return BROKEN;
        break;
    case 's':
        *p = v;
        break;
#if defined(__m68k__) && defined(TEST_WITH_USER_ASPACE)
    case 'T':                        /* unbound software-trap class */
        if (v)
            __asm__ volatile ("trap #0");
        else
            __asm__ volatile ("trap #5");
        break;
    case 'A':                        /* unbound instruction class */
        __asm__ volatile (".word 0xa9ab");
        break;
    case 'a':
    {
        register long result __asm__("d0");

        if (Psetunimpl(0xa9, line_a_handler))
            return BROKEN;
        __asm__ volatile (".word 0xa9ab" : "=d"(result) : : "a0", "cc", "memory");
        return result == 0xa9ab ? 37 : BROKEN;
    }
    case 'I':                        /* vector 4 is independent of TRAP #4 */
        if (Psetunimpl(4, (ptos_trap_handler)unexpected_fallback))
            return BROKEN;
        __asm__ volatile ("illegal");
        break;
    case 'P':                        /* PFLUSHA must remain privileged */
    {
        long cpu = 0;

        if (Ssystem(S_GETCOOKIE, 0x5f435055L, &cpu) != 0)
            return BROKEN;
        if (cpu == 30) {
            if (Psetunimpl(0xf0, (ptos_trap_handler)unexpected_fallback))
                return BROKEN;
            __asm__ volatile (".word 0xf000,0x2400");
        } else if (cpu == 40 || cpu == 60) {
            if (Psetunimpl(0xf5, (ptos_trap_handler)unexpected_fallback))
                return BROKEN;
            __asm__ volatile (".word 0xf518");
        } else {
            return BROKEN;
        }
        break;
    }
#ifdef TEST_WITH_M68K_LINE_F
    case 'F':                        /* absent coprocessor branch, with a displacement */
    {
        register long result __asm__("d0");

        if (Psetunimpl(0xf8, line_f_handler))
            return BROKEN;
        __asm__ volatile (".word 0xf880,0x4afc" : "=d"(result) : : "a0", "cc", "memory");
        return result;
    }
    case 'L':                        /* 68060 LPSTOP with a bad extension word */
        if (Psetunimpl(0xf8, (ptos_trap_handler)unexpected_fallback))
            return BROKEN;
        __asm__ volatile (".word 0xf800,0,0x2700");
        break;
#endif
#ifdef TEST_WITH_MMAP
    case '2':                        /* preserve the refusal even from a logical non-exec page */
    {
        long page = executable_stub(0x4e42);
        long (*call)(void) = (long (*)(void))page;

        if (!page || mm_prot(page, 1, PROT_READ | PROT_WRITE) ||
            (v && Psetunimpl(2, (ptos_trap_handler)unexpected_fallback)))
            return BROKEN;
        return call() == (v ? EIMBA : -1) ? 37 : BROKEN;
    }
    case 'X':                        /* instruction address lacks logical executable rights */
    {
        long page = executable_stub(0xa9ab);
        long (*call)(void) = (long (*)(void))page;

        if (!page || Psetunimpl(0xa9, line_a_handler) || call() != 0xa9ab ||
            mm_prot(page, 1, PROT_READ | PROT_WRITE))
            return BROKEN;
        (void)call();
        break;
    }
#endif
#endif
#if defined(__mc68000__) || defined(__arm__)
    case 'M':           /* a page of our own */
        return own_page(a, v) ? SURVIVED : BROKEN;
    case 'R':           /* ... unmapped and mapped again: new zeros, not what the CPU remembers */
        if (!own_page(a, v))
            return BROKEN;
        if (mm_unmap((long)a, 1) != 0)
            return BROKEN;
        return own_page(a, v + 1) ? SURVIVED : BROKEN;
    case 'D':           /* permissions down and up again, with the page in the cache between */
        if (!own_page(a, v))
            return BROKEN;
        if (mm_prot((long)a, 1, PROT_READ) != 0 || *p != v)
            return BROKEN;
        if (mm_prot((long)a, 1, RW) != 0)
            return BROKEN;
        *p = v + 1;
        if (*p != v + 1 || mm_prot((long)a, 1, PROT_READ) != 0 || mm_prot((long)a, 1, RW) != 0)
            return BROKEN;
        *p = v + 2;
        return *p == v + 2 ? SURVIVED : BROKEN;
    case 'W':           /* read-only after a write: the next write must fault */
        if (!own_page(a, v))
            return BROKEN;
        if (mm_prot((long)a, 1, PROT_READ) != 0)
            return BROKEN;
        *p = v + 1;
        break;
    case 'N':           /* no access after a write: the next read must fault */
        if (!own_page(a, v))
            return BROKEN;
        if (mm_prot((long)a, 1, PROT_NONE) != 0)
            return BROKEN;
        v = *p;
        break;
    case 'U':           /* unmapped after a write: the next read must fault */
        if (!own_page(a, v))
            return BROKEN;
        if (mm_unmap((long)a, 1) != 0)
            return BROKEN;
        v = *p;
        break;
#endif
    default:
        return 1;
    }
    return SURVIVED;
}
