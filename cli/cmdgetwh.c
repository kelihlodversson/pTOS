/*
 * cmdgetwh.c - portable screen-dimension helpers for EmuCON
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

/*
 * Native pTOS EmuCON queries its current console through
 * Ssystem(S_CONSOLE_DIM, ...). The standalone TOS-compatible m68k PRG
 * gets its console dimensions through the Line-A helper in cmdasm.S.
 */

#include "cmd.h"


#include <stddef.h>             /* offsetof() */
#include <mint/mintbind.h>     /* Ssystem() */

/*
 * Not in pt/libc's <mint/mintbind.h>: it only lists the modes that are
 * part of MiNT's documented Ssystem() protocol, and this one
 * deliberately isn't (see bdos/ssystem.h). Mirrors bdos/ssystem.h's
 * struct console_dim -- not shared via a header since this is
 * userland/pt/libc code, not kernel code (same as
 * tests/console_dim/console_dim.c).
 */
#define S_CONSOLE_DIM ((short)0xfffe)
struct console_dim {
    UWORD width;        /* columns */
    UWORD height;       /* rows */
    UWORD cell_width;   /* font cell width, in pixels -- always 8 */
    UWORD cell_height;  /* font cell height, in pixels */
};

static LONG get_console_dim(struct console_dim *dim)
{
    return Ssystem(S_CONSOLE_DIM, (long)dim, (long)sizeof(*dim));
}

/*
 * getwh - return columns and rows packed into a ULONG
 *
 * high word: columns - 1
 * low  word: rows - 1
 *
 * Callers add 1 to each half to obtain the actual dimensions, matching
 * the standalone m68k Line-A helper's last-index convention.
 *
 * Only requires enough bytes back to cover width/height, not the whole
 * (possibly larger) struct console_dim this file was built against: the
 * struct's size-versioned truncation contract (bdos/ssystem.h) means a
 * standalone binary can outlive the exact kernel it was built against,
 * and an older kernel that only ever implemented width/height (pre-
 * #238/#239) would otherwise get treated as a failure here even though
 * it filled in everything this function actually reads.
 *
 * The native EmuCON configuration enables Ssystem(). A short or invalid
 * reply falls back to one column and one row in cmdmain.c. Also
 * guard against a width/height of 0 specifically: subtracting 1 from
 * either would underflow to 0xffff, and cmdmain.c's screen_cols/
 * linesize computation (which adds 1 back) would then wrap to a huge
 * UWORD instead of failing safely.
 */
ULONG getwh(void)
{
    struct console_dim dim;
    LONG needed = offsetof(struct console_dim, height) + sizeof(dim.height);

    if (get_console_dim(&dim) < needed || !dim.width || !dim.height)
        return 0;

    return ((ULONG)(UWORD)(dim.width - 1) << 16) | (UWORD)(dim.height - 1);
}

/* MODE CON displays the pixel height when the kernel supplies that field. */
WORD getht(void)
{
    struct console_dim dim;

    if (get_console_dim(&dim) != (long)sizeof(dim))
        return 8;
    return (WORD)dim.cell_height;
}
