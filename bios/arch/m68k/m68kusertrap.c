/*
 * m68kusertrap.c - BIOS and XBIOS calls of a process in its own address space
 *                  (68040, 68060)
 *
 * The trap #13 and #14 handler (vectors.S) hands a call made in user mode to
 * the common user trap entry and m68k_user_biosxbios() on the process kernel stack,
 * unlike the classic handler, which runs the BIOS on the stack of its caller.
 * The arguments are on the user stack as the 68000 pushed them, tightly packed
 * words and longs; they are copied, decoded into the long arguments
 * bios/usertrap.c checks, and the shim of the vector table (bios.c, xbios.c)
 * is given the copy.
 *
 * Copyright (C) 2026 The pTOS development team.
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

#include "config.h"


#include "emutos.h"
#include "gemerror.h"
#include "xbios.h"

#include "../bdos/uaccess.h"
#include "../bdos/arch/m68k/usertrap.h"
long bios_user_check(WORD fn, const long *a, const long *rest, int xbios);
long bios_user_result_filter(long r, WORD fn, int xbios);

extern LONG xbios_unimpl(void);

extern const PFLONG bios_vecs[], xbios_vecs[];
extern const UWORD bios_ent, xbios_ent;

#define ARG_WORDS   10                  /* the function number, and the most a call takes */
#define XB_SUPEXEC  0x26

/* the words of the calls that take pointers (or are checked for another reason), after the function number */
struct shape {
    UBYTE fn;
    const char *w;
};

static const struct shape bshape[] = {
    { 0x04, "wlwww" },                  /* Rwabs(rw, buf, cnt, recno, dev): lrecno is not looked at */
    { 0x05, "wl" },                     /* Setexc */
};

static const struct shape xshape[] = {
    { 0x00, "wll" },                    /* Initmous(type, param, vec) */
    { 0x05, "llww" },                   /* Setscreen(log, phys, rez, mode) */
    { 0x06, "l" },                      /* Setpalette */
    { 0x0C, "wl" },                     /* Midiws(cnt, ptr) */
    { 0x12, "llww" },                   /* Protobt(buf, serial, type, exec) */
    { 0x19, "wl" },                     /* Ikbdws */
    { 0x20, "l" },                      /* Dosound */
    { 0x2A, "lwlw" },                   /* DMAread(sector, count, buf, major) */
    { 0x2B, "lwlw" },                   /* DMAwrite */
    { 0x2C, "w" },                      /* Bconmap */
};

#if CONF_ATARI_HIGHER_HALF
/*
 * The Atari has far more XBIOS calls than the shared checks of
 * bios/biosaccess.c know of, and several of them hand an address to the
 * kernel that it would use in supervisor mode: Mfpint() and Xbtimer() install
 * an interrupt handler, VgetRGB() writes to a pointer, Keytbl() and Prtblk()
 * read tables at one; Jdisint(), Jenabint() and the sound chip's Giaccess(),
 * Offgibit() and Ongibit() change what the machine runs on (the 200 Hz tick,
 * the floppy select lines) for everyone. Only the implemented calls below
 * take numeric arguments or have their arguments checked. Empty slots have
 * no kernel implementation and may use the process's userspace fallback.
 */
static BOOL atari_xbios_allowed(WORD fn)
{
    switch (fn) {
    case 0x00: case 0x02: case 0x03: case 0x04: case 0x05: case 0x06:
    case 0x07: case 0x0C: case 0x0F: case 0x11: case 0x12: case 0x15:
    case 0x16: case 0x17: case 0x18: case 0x19: case 0x20: case 0x21:
    case 0x23:
    case 0x25: case 0x27: case 0x2A: case 0x2B: case 0x2C: case 0x40:
    case 0x58: case 0x59: case 0x5A: case 0x5B: case 0x5C:
        return TRUE;
    default:
        return FALSE;
    }
}
#endif

/* the arguments of the call as the longs bios/usertrap.c looks at; a[0-3] the first four, rest[0] the fifth */
static void decode(const char *w, const WORD *pw, long *a, long *rest)
{
    int n = 0, word = 0;

    for (; *w; w++, n++) {
        long v;

        if (*w == 'w') {
            v = pw[word++];
        } else {
            v = ((long)(UWORD)pw[word] << 16) | (UWORD)pw[word + 1];
            word += 2;
        }
        if (n < 4)
            a[n] = v;
        else if (n == 4)
            rest[0] = v;
    }
}

static LONG bios_call(SYSCALL_M68K_FRAME *frame, UWORD trap, BOOL *missing, BOOL *redirected)
{
    BOOL xbios = trap == 14;
    const PFLONG *vecs = xbios ? xbios_vecs : bios_vecs;
    UWORD count_vecs = xbios ? xbios_ent : bios_ent;
    WORD pw[ARG_WORDS];
    long a[4] = { 0, 0, 0, 0 };
    long rest[2] = { 0, 0 };
    const char *w = NULL;
    const struct shape *tab = xbios ? xshape : bshape;
    int count = xbios ? (int)ARRAY_SIZE(xshape) : (int)ARRAY_SIZE(bshape);
    WORD fn;
    PFLONG vector;
    long rc;
    int i, words;
    LONG r;

    words = user_stack_words(frame->usp, pw, ARG_WORDS);
    if (!words)
        return ERANGE;
    fn = pw[0];
    if (((xbios && fn == XB_SUPEXEC && words >= 3) ||
         (!xbios && fn == 5 && words >= 4)) &&
        m68k_virtual_super_trap(frame, trap)) {
        *redirected = TRUE;
        return E_OK;
    }
    if (fn < 0 || (UWORD)fn >= count_vecs) {
        *missing = TRUE;
        return (LONG)(UWORD)fn;         /* TOS returns the number. */
    }
    vector = vecs[fn];

    for (i = 0; i < count; i++)
        if (tab[i].fn == fn)
            w = tab[i].w;
    if (w)
        decode(w, pw + 1, a, rest);
    if (xbios && fn == XB_SUPEXEC)
        return EACCDN;
#if CONF_ATARI_HIGHER_HALF
    if (xbios && vector != (PFLONG)xbios_unimpl && !atari_xbios_allowed(fn))
        return EACCDN;
    /* a mode or resolution change sizes the screen the video hardware scans out
     * (which bypasses the MMU), and the kernel's buffer for it is of the default
     * one: only the queries are for a program (Vsetmode(-1), Setscreen(rez -1)) */
    if (xbios && fn == 0x58 && pw[1] != -1)
        return EACCDN;
    if (xbios && fn == 0x05 && (WORD)a[2] != -1)
        return EACCDN;
#endif
    rc = bios_user_check(fn, a, rest, (int)xbios);
    if (rc != E_OK)
        return rc;

    if (vector == (PFLONG)xbios_unimpl) {
        *missing = TRUE;
        r = xbios_do_unimpl(fn);
    } else {
        r = ((LONG (*)(const WORD *))vector)(pw + 1);
    }
    return bios_user_result_filter(r, fn, (int)xbios);
}

void m68k_user_biosxbios(SYSCALL_M68K_FRAME *frame, UWORD trap)
{
    BOOL missing = FALSE, redirected = FALSE;
    LONG result = bios_call(frame, trap, &missing, &redirected);

    if (redirected)
        return;
    if (missing)
        m68k_trap_miss(frame, trap, result);
    else
        frame->d[0] = result;
}
