/*
 * ssystem.h - GEMDOS Ssystem() -- the cookie jar and system variables,
 * without direct memory access or Supexec()
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

#ifndef SSYSTEM_H
#define SSYSTEM_H

#include "portab.h"

#define GEMDOS_SSYSTEM  0x154
#define GEMDOS_SYSCONF  0x122

/*
 * Sysconf(which), as FreeMiNT numbers it (sys/dos.c): the limits and sizes the
 * kernel has.  A number it does not know is EINVFN (FreeMiNT: ENOSYS, the same
 * -32).  See doc/mint-calls.txt for what each answers here.
 */
#define SC_LAST             (-1)    /* the highest number */
#define SC_MEMR_MAX         0       /* memory regions per process */
#define SC_ARG_MAX          1       /* length of the command tail of Pexec() */
#define SC_OPEN_MAX         2       /* open files */
#define SC_NGROUPS_MAX      3       /* supplementary group ids */
#define SC_CHILD_MAX        4       /* processes per user */
#define SC_CLK_TCK          5       /* ticks per second */
#define SC_PAGE_SIZE        6       /* bytes per page */
#define SC_AVPHYS_PAGES     7       /* free physical pages */
#define SC_GETPW_R_SIZE_MAX 8       /* passwd buffer size */
#define SC_GETGR_R_SIZE_MAX 9       /* group buffer size */
#define SC_PHYS_PAGES       10      /* physical pages */
#define SC_MAX              SC_PHYS_PAGES

LONG xsysconf(WORD which);

/*
 * Ssystem() mode values, as documented for MiNT. Only the subset below
 * is implemented (plus the mandatory S_INQUIRE discovery probe) --
 * every other mode returns EINVFN. See
 * https://github.com/kelihlodversson/pTOS/issues/219.
 *
 * S_INQUIRE is -1, not 0xffff: mode arrives here as a signed WORD, so
 * a case label of plain 0xffff (type int, value 65535) would never
 * match it after the switch's usual arithmetic promotion.
 */
#define S_INQUIRE       ((WORD)0xffff)
#define S_OSNAME        0x0000
#define S_OSXNAME       0x0001
#define S_OSVERSION     0x0002
#define S_OSBUILDDATE   0x0004
#define S_OSFEATURES    0x0007
#define S_GETCOOKIE     0x0008
#define S_SETCOOKIE     0x0009
#define S_GETLVAL       0x000a
#define S_GETWVAL       0x000b
#define S_GETBVAL       0x000c
#define S_SETLVAL       0x000d
#define S_SETWVAL       0x000e
#define S_SETBVAL       0x000f
#define S_DELCOOKIE     0x001a
#define S_KNAME         900
#define S_CNAME         910
#define S_CVERSION      911

/* The strings of S_KNAME, S_CNAME and S_CVERSION.  The bytes the call writes (the
 * string and its NUL) are what the pointer check of bdos/uaccess.c looks at. */
#define SSYSTEM_KNAME       "pTOS"
#ifdef __clang__
#define SSYSTEM_CNAME       "clang"
#else
#define SSYSTEM_CNAME       "gcc"
#endif
#define SSYSTEM_CVERSION    __VERSION__

/*
 * S_CONSOLE_DIM - pTOS-only extension, NOT part of MiNT's Ssystem()
 * protocol. Deliberately given a mode value outside the documented MiNT
 * range (a negative WORD, the same idiom S_INQUIRE already uses) so it
 * can never collide with a real MiNT mode.
 *
 * Returns the console's text-cell dimensions without Line-A: on m68k
 * that's a genuine CPU trap, but it doesn't exist at all on ARM (see
 * kelihlodversson/pTOS#235), where the only other way to read
 * v_cel_mx/v_cel_my (bios/lineavars.h) is compiling straight into the
 * kernel's own address space -- not usable from a standalone userland
 * program.
 *
 * arg1 is a struct console_dim*, arg2 is sizeof(*arg1) as the caller
 * knows it -- not a fixed size, so the struct can grow in a later pTOS
 * version without breaking callers built against an older one. Exactly
 * min(arg2, sizeof(struct console_dim)) bytes are copied from the
 * kernel's own struct into the caller's, so an old caller passing a
 * smaller sizeof() only gets the fields that existed when it was built,
 * and a caller built against a newer, larger struct than the running
 * kernel implements only gets however many bytes that kernel actually
 * has to give -- compare the return value against the caller's own
 * sizeof() to tell which happened. Returns the number of bytes copied
 * (>= 0), or EINVFN if arg1 is NULL or arg2 <= 0.
 *
 * arg2 == -1 is not a separate Ssystem() mode -- it's still
 * S_CONSOLE_DIM, just called with this one reserved size value instead
 * of a real sizeof(). Called that way, arg1 is ignored (may be NULL,
 * nothing is written) and the call instead returns sizeof(struct
 * console_dim) as the running kernel implements it -- the largest
 * arg2 a real call could ever use productively. This lets a caller
 * discover which struct version it's talking to up front, instead of
 * inferring it after the fact from a real call's return value.
 */
#define S_CONSOLE_DIM   ((WORD)0xfffe)

/*
 * S_MEMINFO - pTOS-only as well, a negative WORD next to S_CONSOLE_DIM: what the
 * memory is, in one call, for programs that would otherwise ask Sysconf() four
 * times.  arg1 is a struct mem_info*, arg2 its size, the same protocol as
 * S_CONSOLE_DIM (min(arg2, sizeof) bytes are copied, the number of bytes is
 * returned, arg2 == -1 returns sizeof and ignores arg1).  A field the machine
 * cannot say is 0xffffffff.
 */
#define S_MEMINFO       ((WORD)0xfffd)

struct mem_info {
    ULONG page_size;    /* bytes per page */
    ULONG phys_pages;   /* pages of physical memory */
    ULONG free_pages;   /* of which free */
    ULONG processes;    /* process records, the caller's and its launchers' included;
                         * 0xffffffff where there are none (no CONF_WITH_KPROC) */
    ULONG shared_pages; /* clean pages of mapped files kept for sharing (Mmap(), doc/mmap.txt);
                         * 0xffffffff without CONF_WITH_MMAP */
    ULONG shared_refs;  /* the mappings of them, in all address spaces: more than the pages
                         * where two processes share one */
    ULONG shared_cross; /* since boot, how often a process mapped a page another address space
                         * had brought in */
};

/*
 * S_DESKINFO and S_DESKSET - pTOS-only too, for the desktop when it is a
 * program (CONF_EXTERNAL_DESK, desk/deskrt.c): what EmuDesk reads from
 * variables of the kernel when it is linked into it, and the two things it
 * sets there.  A program cannot read the kernel's variables (on m68k they
 * are at fixed addresses, but not for a process of its own), so it asks.
 *
 * S_DESKINFO has the protocol of S_CONSOLE_DIM (arg1 a struct desk_info*,
 * arg2 its size, -1 asks for the size).  S_DESKSET takes the item in arg1
 * and the value in arg2 and returns 0.
 */
#define S_DESKINFO      ((WORD)0xfffc)

/*
 * S_MMUPROBE - pTOS-only, and only in a build with the regression tests on an
 * m68k MMU image (CONF_WITH_MMU_PROBE): the MMU registers and the translation
 * of an address of the caller, by the CPU's own instruction (PTEST).  arg1 is
 * a struct mmu_probe* (include/mmuprobe.h), in and out, arg2 its size, the
 * protocol of S_MEMINFO.  For the tests of the page tables (tests/mmu_state).
 */
#define S_MMUPROBE      ((WORD)0xfffa)
#define S_DESKSET       ((WORD)0xfffb)

/* Current PROCESS loaded-image basename, not an AES label. arg1 is a buffer,
 * arg2 its full native-width capacity. Returns length excluding NUL; ERANGE
 * leaves short buffers untouched. No GUI registration is needed. EINVFN
 * without KPROC; EFILNF without a current PROCESS identity. */
#define S_PROCNAME      ((WORD)0xfff9)

/* Fixed-size PROCESS_IDENTITY in/out snapshot; arg2 must equal its size.
 * Lookup by current PROCESS, non-recycled number or PID. No GUI discovery,
 * ownership transfer, completion consumption or wait/reap authority. */
#define S_PROCIDENT     ((WORD)0xfff8)

/* PROCESS launch and observation through PROCESS_EXEC_REQUEST. arg1 is a
 * native pointer and arg2 must equal 72 bytes. S_INQUIRE advertises the
 * service with CONF_WITH_PROCESS_EXEC. CONF_WITH_PROCESS_EXEC_DISPATCH
 * also enables calls in test builds with discovery suppressed. */
#define S_PROCEXEC      ((WORD)0xfff7)

/* Opaque userspace runtime record. See doc/process-search-snapshot.md. */
#define S_RUNTIME_CONTEXT ((WORD)-11)

/* items of S_DESKSET */
#define DESKSET_CEH         1   /* the critical error handler shows alerts: 0 or 1 */
#define DESKSET_BACKGROUND  2   /* the pattern and colour of the AES desktop (a byte) */
#define DESKSET_CACHE       3   /* the CPU caches on or off (0 or 1), where there is cache control */

struct desk_info {
    ULONG bootflags;        /* BOOTFLAG_* (include/biosext.h) */
    UWORD rez_changeable;   /* the resolution can be changed */
    UWORD has_alt_ram;      /* there is alternative (TT) RAM */
    UWORD cache_exists;     /* DESKSET_CACHE has an effect */
    UWORD can_shutdown;     /* Shutdown() can power off or reset the machine */
    UWORD has_videl;        /* a Falcon VIDEL */
    UWORD has_tt_shifter;   /* a TT shifter */
};

struct console_dim {
    UWORD width;        /* columns */
    UWORD height;       /* rows */
    UWORD cell_width;   /* font cell width, in pixels -- always 8 (see
                          * bios/lineavars.h's v_cel_ht comment) */
    UWORD cell_height;  /* font cell height, in pixels (v_cel_ht) */
};

/*
 * arg1/arg2 are native `long`, not `LONG`: on LP64 (x86-64), S_GETCOOKIE's
 * arg2 and S_CONSOLE_DIM's arg1 are genuine caller-supplied destination
 * pointers that xssystem() itself never dereferences, only forwards --
 * truncating them here, before the mode-specific helper ever sees them,
 * would corrupt a higher-half pointer regardless of what that helper
 * does afterward. A no-op on m68k/ARM, where long and LONG are already
 * the same width. See ssystem.c's own comment on xssystem() for which
 * of its helpers keep LONG (opaque cookie tag/value data, or sysvar
 * addresses/sizes -- never a pointer the helper itself dereferences).
 */
LONG xssystem(WORD mode, long arg1, long arg2);

#endif /* SSYSTEM_H */
