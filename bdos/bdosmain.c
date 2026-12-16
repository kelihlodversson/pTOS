/*
 * bdosmain.c - GEMDOS main function dispatcher
 *
 * Copyright (C) 2001 Lineo, Inc.
 *               2002-2024 The EmuTOS development team
 *
 * Authors:
 *  EWF  Eric W. Fleischman
 *  JSL  Jason S. Loveman
 *  SCC  Steven C. Cavender
 *  LTG  Louis T. Garavaglia
 *  KTB  Karl T. Braun (kral)
 *  ACH  Anthony C. Hay (DR UK)
 *  MAD  Martin Doering
 *  THH  Thomas Huth
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

/* #define ENABLE_KDEBUG */

#include "emutos.h"
#include "ksched.h"
#include "ksched_lifetime.h"
#include "asm.h"
#include "fs.h"
#include "biosdefs.h"
#include "mem.h"
#include "proc.h"
#include "kproc.h"
#include "process_files.h"
#include "../lib/pt-libc/include/mint/fopen.h"
#include "xfs_namespace.h"
#include "mint_fat.h"
#include "directory.h"
#include "xfs_namespace.h"
#include "../lib/pt-libc/include/mint/dreadents.h"
#include "console.h"
#include "time.h"
#include "gemerror.h"
#include "biosbind.h"
#include "biosext.h"
#include "string.h"
#include "kprint.h"
#include "ssystem.h"
#include "shutdown.h"
#include "mintproc.h"
#include "pexecve.h"
#include "../lib/pt-libc/include/mint/pinfo.h"
#include "fpoll_kernel.h"
#include "fpipe.h"
#include "unix_socket.h"
#include "process_fd.h"
#include "process_fd_abi.h"
#include "native_fd_abi.h"
#include "hosted_runtime.h"
#include "uaccess.h"
#include "bdosstub.h"
#include "tosvars.h"


/*
**  externals
*/

/*
 * in rwa.S
 */

void enter(void);       /* defined in rwa.S */
void bdos_trap2(void);
#if ARCH_ARM
PFVOID old_trap2; /* ARM legacy VDI chaining. */
#endif

/*
 *  prototypes / forward declarations
 */

static long ni(void);
static long xgetver(void);


/*
 *  defines for some standard GEMDOS calls
 */
#define GEMDOS_FCREATE  0x3c
#define GEMDOS_FOPEN    0x3d
#define GEMDOS_FCLOSE   0x3e
#define GEMDOS_FREAD    0x3f
#define GEMDOS_FWRITE   0x40
#define GEMDOS_FSEEK    0x42
#define GEMDOS_FDUP     0x45
#define GEMDOS_FFORCE   0x46
#define GEMDOS_FDATIME  0x57
#define GEMDOS_SUPER    0x20
#define GEMDOS_MXALLOC  0x44
#define GEMDOS_MALLOC   0x48
#define GEMDOS_PSETLIMIT 0x11f
#define GEMDOS_MVALIDATE 0x141
#define GEMDOS_MACCESS  0x17d
#define GEMDOS_MFREE    0x49
#define GEMDOS_MSHRINK  0x4a


/*
 *  MiNT-compatible EOF indicator for character
 *  devices redirected to files
 */
#define EOF_INDICATOR   0x0000ff1aL


/*
 * the basepage for the initial process
 *
 * this used to be obtained via MGET, but that was a bit pointless,
 * since it was never freed
 *
 * Not a compiled BSS symbol on x86-64: its address is stored as the
 * first Pexec()'d process's own p_parent (bdos/proc.c's proc_go()),
 * which -- like every other PD pointer field -- is a USERPTR_T, so it
 * must survive a narrow-then-widen round trip. An ordinary higher-half
 * kernel symbol can't (PR #361/#360's own review caught this: xterm()
 * widens p_parent back and dereferences it on every Pterm(), faulting
 * the moment a real Pexec()'d process actually terminates). Allocated
 * from the same low, sub-4GiB pool alloc_tpa()/alloc_env() already use
 * instead, in osinit_after_xmaddalt() below, once that pool exists.
 */
#if CONF_WITH_PROCMEM
#include "procmem.h"
#else
static PD initial_basepage;
#endif

/* initial environment string -- x86-64 uses p_cmdlin instead, see
 * osinit_after_xmaddalt()'s own comment */
#if !CONF_WITH_PROCMEM
static const char double_nul[2] __attribute__ ((aligned (2))) = { 0, 0 };
#endif


#if !CONF_WITH_VOLUMEFS
/*
 * SPECNAME - special name descriptor
 *
 * Each entry in the special name table (below) contains a special
 * name with the corresponding handle
 */
typedef struct {
    char *name;
    long handle;
} SPECNAME;


/*
 * table of special names, used by Fopen()/Fcreate() to access
 * a character device.  note that special names can be upper or
 * lower case, but NOT mixed case.
 */
static const SPECNAME specname_table[] =
{
    { "CON:", 0x0000ffffL },
    { "con:", 0x0000ffffL },
    { "AUX:", 0x0000fffeL },
    { "aux:", 0x0000fffeL },
    { "PRN:", 0x0000fffdL },
    { "prn:", 0x0000fffdL },
};
#define SN_ENTRIES  ARRAY_SIZE(specname_table)
#endif


/*
 * FND - Function Descriptor
 *
 * Each entry in the function table (below) consists of the address of
 * the function which corresponds to the function number, and a function
 * type.
 *
 * This, osif() below, and every other #if defined(__arm__) ||
 * defined(__x86_64__) in this file are one axis: whether GEMDOS
 * arguments arrive as one uniform native `long` per parameter (pw[]
 * indexed by parameter number) or packed m68k-native-width on the trap's
 * own stack frame (mixed WORD/LONG, requiring per-call offset
 * arithmetic). The x86-64 and ARM trap entries marshal arguments into
 * a uniform `long` array before calling osif(). On the x86-64 kernel,
 * keep the full register slot until user addresses have been checked.
 */
typedef struct
{
#if CONF_WITH_NATIVE_ABI
    union {
        long  (*p0)(void);
        long  (*p1)(long);
        long  (*p2)(long, long);
        long  (*p3)(long, long, long);
        long  (*p4)(long, long, long, long);
    } fncall;
    UBYTE stdio_typ;    /* Standard I/O channel (highest bit must be set, too) */
    UBYTE nparms;       /* Number of parameters */
#else
    /*
     * Shapes name each real parameter's width in order: 'w' a 16-bit
     * word, 'l' a 32-bit long or pointer -- matching the trap1_v()/
     * trap1_w()/... naming in include/arch/m68k/asm.h. Calling any of
     * these through a cast from a function whose *declared* parameter
     * types merely happen to share the same shape (e.g. WORD vs plain
     * int, both 4 bytes wide once promoted -- see below) is safe: GCC
     * gives every non-long stack parameter a full 4-byte slot on this
     * target once int is 32 bits, so only the long/short *shape*
     * matters, not the exact declared type.
     *
     * Before #300 removed -mshort for the kernel m68k build, plain int
     * was 16 bits, matching WORD exactly, and no stack parameter -- of
     * any type -- was ever padded: total byte count alone determined
     * every argument's stack offset, so shape didn't matter either,
     * only wparms (the raw word count) did. That is what the dispatch
     * below used to switch on, calling through homogeneous-short union
     * members (www, wwww, ...) regardless of which "words" were really
     * one WORD argument or one half of a LONG one. Once int widens to
     * 32 bits, GCC pads *only* the short/WORD slots (a real LONG
     * parameter needs no padding, already being 4 bytes), so a WORD
     * ahead of a LONG argument and a LONG ahead of a WORD argument stop
     * being interchangeable, and wparms alone can no longer select a
     * correct union member -- e.g. wparms=2 covers both xforce(WORD,
     * WORD) and xconws(a single LONG pointer). Shape says which.
     */
    union {
        long  (*v)(void);
        long  (*w)(short);
        long  (*l)(long);
        long  (*ww)(short, short);
        long  (*ll)(long, long);
        long  (*lw)(long, short);
        long  (*lww)(long, short, short);
        /*
         * xexec(WORD, char*, char*, char*) is the sole WLLL-shaped
         * function, and all three "L" slots are real pointers (path,
         * tail, env) -- not scalar longs. Under the plain stack ABI
         * that made no difference (every argument gets an identically
         * positioned 4-byte stack slot regardless of type), but under
         * -mfastcall pointer- and long-typed arguments go to different
         * register classes (a0/a1 vs d1/d2), so calling through a
         * long-typed union member here would send xexec's path/tail
         * pointers to the wrong registers. Use void* to match its real
         * signature; harmless on the plain ABI since void* and long
         * share the same stack layout there.
         */
        long  (*wlll)(short, void*, void*, void*);
        /*
         * The "L" letter in every shape above names a wire slot's
         * *width* (32 bits), not its C type -- but under -mfastcall a
         * pointer-typed argument and a scalar long-typed argument in
         * that same slot go to different register classes (a0/a1 vs.
         * d0-d2), unlike the plain stack ABI where both share the same
         * 4-byte stack layout regardless of type (see the wlll comment
         * above). Every shape below is the pointer-carrying twin of an
         * existing long-shape, added because at least one function
         * using that wire shape has a real pointer in an "L" slot;
         * calling it through the long-typed union member would send
         * that pointer to a data register instead of an address one.
         */
        long  (*p)(void*);
        long  (*pl)(void*, long);
        long  (*pw)(void*, short);
        long  (*pww)(void*, short, short);
        long  (*wlp)(short, long, void*);
        long  (*wpl)(short, void*, long);
        long  (*wpp)(short, void*, void*);
        /*
         * Same mismatch as above, but on the *return* side: xmalloc(),
         * srealloc(), xmxalloc() and xgetdta() all return a pointer, not
         * a scalar long, even though their arguments are plain longs/words.
         * Under -mfastcall a function's return value comes back in a0 when its own declared return type is a pointer, but
         * in d0 when it is a scalar long/int -- unlike the plain stack
         * ABI, where every GEMDOS return value is read from d0 regardless
         * of C type. Calling through a long-returning union member (l,
         * lw, ...) would read the stale d0 left over from whatever ffit()
         * or shrinkit() last did internally, instead of the a0 the callee
         * actually returned its result in. rv/rl/rlw are the pointer-
         * returning twins of v/l/lw, used only for the functions whose real
         * C signature returns a pointer -- xtermres, the other LW-shaped
         * function, genuinely returns a scalar long and still uses lw.
         */
        void  *(*rv)(void);
        void  *(*rl)(long);
        void  *(*rlw)(long, short);
    } fncall;
    UBYTE stdio_typ;    /* Standard I/O channel (highest bit must be set, too) */
    UBYTE shape;        /* FSHAPE_* -- which fncall union member to use */
#endif
} FND;

#if !CONF_WITH_NATIVE_ABI
enum {
    FSHAPE_V, FSHAPE_W, FSHAPE_L, FSHAPE_WW, FSHAPE_LL,
    FSHAPE_LW, FSHAPE_LWW, FSHAPE_WLLL,
    FSHAPE_P, FSHAPE_PL, FSHAPE_PW, FSHAPE_PWW,
    FSHAPE_WLP, FSHAPE_WPL, FSHAPE_WPP,
    FSHAPE_RV, FSHAPE_RL, FSHAPE_RLW
};
#endif


/*
 * funcs - table of os functions, indexed by function number
 *
 * Each entry is for an FND structure. NI is used
 * as the address for functions not implemented.
 */

#define STDIO_WRITE 0x40

static const FND funcs[] =
{
#define F(x) { (long (*)(void))(x) }    /* the first fncall member */
#define NI F(ni)
#if CONF_WITH_NATIVE_ABI
#   define W_N(n, shape) (n)
#else
#   define W_N(n, shape) FSHAPE_##shape
#endif

     { F(x0term), 0, W_N(0,V) },       /* 0x00 */

    /*
     * console functions
     *
     * on these functions, the 0x80 flag indicates std file used
     * 0x80 is std in, 0x81 is stdout, 0x82 is stdaux, 0x83 stdprn.
     * STDIO_WRITE also marks calls that need output access.
     */

    { F(xconin),   0x80, W_N(0,V) },   /* 0x01 */
    { F(xconout),  0x81 | STDIO_WRITE, W_N(1,W) },   /* 0x02 */
    { F(xauxin),   0x82, W_N(0,V) },   /* 0x03 */
    { F(xauxout),  0x82 | STDIO_WRITE, W_N(1,W) },   /* 0x04 */
    { F(xprtout),  0x83 | STDIO_WRITE, W_N(1,W) },   /* 0x05 */
    { F(xrawio),   0,    W_N(1,W) },   /* 0x06 */
    { F(xrawcin),  0x80, W_N(0,V) },   /* 0x07 */
    { F(xnecin),   0x80, W_N(0,V) },   /* 0x08 */
    { F(xconws),   0x81 | STDIO_WRITE, W_N(1,P) },   /* 0x09 */
    { F(xconrs),   0x80, W_N(1,P) },   /* 0x0A */
    { F(xconstat), 0x80, W_N(0,V) },   /* 0x0B */

    /*
     * disk functions
     *
     * File operations resolve their handle in the common I/O path.
     */

    { NI, 0, 0 },
    { NI, 0, 0 },

    { F(xsetdrv),  0, W_N(1,W) },      /* 0x0E */

    { NI, 0, 0 },

    /*
     * extended console functions
     *
     * Here the 0x80 flag indicates std file used, as above
     */

    { F(xconostat), 0x81 | STDIO_WRITE, W_N(0,V) },  /* 0x10 */
    { F(xprtostat), 0x83 | STDIO_WRITE, W_N(0,V) },  /* 0x11 */
    { F(xauxistat), 0x82, W_N(0,V) },  /* 0x12 */
    { F(xauxostat), 0x82 | STDIO_WRITE, W_N(0,V) },  /* 0x13 */

#if CONF_WITH_ALT_RAM
    { F(xmaddalt),  0, W_N(2,PL) },    /* 0x14 */
#else
    { NI, 0, 0 },               /* 0x14 */
#endif

#if CONF_WITH_VIDEL
    { F(srealloc),  0, W_N(1,RL) },    /* 0x15 */
#else
    { NI, 0, 0 },               /* 0x15 */
#endif

    { NI, 0, 0 },
    { NI, 0, 0 },
    { NI, 0, 0 },

    { F(xgetdrv),  0, W_N(0,V) },      /* 0x19 */
    { NI, 0, 0 },               /* 0x1A Fsetdta (userspace) */

    { NI, 0, 0 },
    { NI, 0, 0 },
    { NI, 0, 0 },
    { NI, 0, 0 },
    { NI, 0, 0 },

    /* xgsps */

    { NI, 0, 0 },               /* 0x20 */
    { NI, 0, 0 },
    { NI, 0, 0 },
    { NI, 0, 0 },
    { NI, 0, 0 },
    { NI, 0, 0 },
    { NI, 0, 0 },
    { NI, 0, 0 },
    { NI, 0, 0 },
    { NI, 0, 0 },

    { F(xgetdate), 0, W_N(0,V) },      /* 0x2A */
    { F(xsetdate), 0, W_N(1,W) },      /* 0x2B */
    { F(xgettime), 0, W_N(0,V) },      /* 0x2C */
    { F(xsettime), 0, W_N(1,W) },      /* 0x2D */

    { NI, 0, 0 },

    { NI, 0, 0 },               /* 0x2F Fgetdta (userspace) */
    { F(xgetver),  0, W_N(0,V) },      /* 0x30 */
    { F(xtermres), 0, W_N(2,LW) },     /* 0x31 */

    { NI, 0, 0 },
    { NI, 0, 0 },
    { NI, 0, 0 },
    { NI, 0, 0 },

    { F(xgetfree), 0, W_N(2,PW) },     /* 0x36 */

    { NI, 0, 0 },
    { NI, 0, 0 },

    { F(xmkdir),   0, W_N(1,P) },      /* 0x39 */
    { F(xrmdir),   0, W_N(1,P) },      /* 0x3A */
    { F(xchdir),   0, W_N(1,P) },      /* 0x3B */
    { F(xcreat),   0, W_N(2,PW) },     /* 0x3C */
    { F(xopen),    0, W_N(2,PW) },     /* 0x3D */
    { F(xclose),   0, W_N(1,W) },      /* 0x3E - will handle its own redirection */
    { F(xread_user),  0, W_N(3,WLP) }, /* 0x3F */
    { F(xwrite_user), 0, W_N(3,WLP) }, /* 0x40 */
    { F(xunlink),  0, W_N(1,P) },      /* 0x41 */
    { F(xlseek),   0, W_N(3,LWW) }, /* 0x42 */
    { F(xchmod),   0, W_N(3,PWW) },    /* 0x43 */
    { F(xmxalloc), 0, W_N(2,RLW) },    /* 0x44 */
    { F(xdup),     0, W_N(1,W) },      /* 0x45 */
    { F(xforce),   0, W_N(2,WW) },     /* 0x46 */
    { F(xgetdir),  0, W_N(2,PW) },     /* 0x47 */
    { F(xmalloc),  0, W_N(1,RL) },     /* 0x48 */
    { F(xmfree),   0, W_N(1,P) },      /* 0x49 */
    { F(xsetblk),  0, W_N(3,WPL) },    /* 0x4A */
    { NI,          0, W_N(0,V) },      /* 0x4B: historical Pexec */
    { F(xterm),    0, W_N(1,W) },      /* 0x4C */

    { NI, 0, 0 },

    { NI, 0, 0 },               /* 0x4E Fsfirst (userspace) */
    { NI, 0, 0 },               /* 0x4F Fsnext (userspace) */

    { NI, 0, 0 },               /* 0x50 */
    { NI, 0, 0 },
    { NI, 0, 0 },
    { NI, 0, 0 },
    { NI, 0, 0 },
    { NI, 0, 0 },

    { F(xrename),  0, W_N(3,WPP) },    /* 0x56 */
    { F(xgsdtof),  0, W_N(3,PWW) }     /* 0x57 */
#undef F
#undef NI
#undef W_N
};
#define MAX_FNCALL (ARRAY_SIZE(funcs) - 1)


/*
 *  xgetver -
 *      return current version number
 */
static long xgetver(void)
{
    return (long)GEMDOS_VERSION;
}


/*
 *  ni -
 */
static long ni(void)
{
    return EINVFN;
}


/*
 *  osinit - the bios calls this routine to initialize the os
 */

void osinit_before_xmaddalt(void)
{
    /* take over the handling of TRAP #1 */
    Setexc(0x21, (long)enter);

#if ARCH_ARM
    old_trap2 = (PFVOID) Setexc(0x22, (long)bdos_trap2);
#else
    Setexc(0x22, (long)bdos_trap2);
#endif

    bufl_init();    /* initialize BDOS buffer list */

    osmem_init();
    umem_init();
}

/* BIOS may call xmaddalt() between those two calls */

void osinit_after_xmaddalt(void)
{
    /* Set up initial process. Required by Malloc() */
#if CONF_WITH_PROCMEM
    /* permanent: no owner, never freed */
    run = (PD *)procmem_alloc(sizeof(PD), PROCMEM_ZERO);
    if (!run)
        halt();
#else
    run = &initial_basepage;
#endif
    run->p_flags = PF_STANDARD;
    run->p_xdta = PTR_TO_USERPTR((DTA *)&run->p_cmdlin[0]);
    /*
     * double_nul is an ordinary kernel .rodata symbol -- higher-half on
     * x86-64, so (like bios.c's coma_start/exec_os) not something
     * PTR_TO_USERPTR() can narrow without trapping. Unlike those
     * p_tbase cases, this one isn't merely inert: Copilot's review of
     * #361 caught that any Pexec(..., env=NULL) call reachable while
     * initial_basepage is still `run` (bdos/proc.c's alloc_env(),
     * "env == NULL" branch -- e.g. aes/gemshlib.c's
     * aes_run_rom_program()) widens this exact field back and scans it
     * as a live string before ever replacing it, so a truncated address
     * here is a real dereference, not just corruption nothing reads.
     * Point x86-64 at p_cmdlin instead: already zeroed by the bzero()
     * above, so it's an equally valid empty string, at a genuinely low
     * address since `run` itself now is. */
#if CONF_WITH_PROCMEM
    run->p_env = PTR_TO_USERPTR(&run->p_cmdlin[0]);
#else
    run->p_env = PTR_TO_USERPTR_UNCHECKED(CONST_CAST(char *,double_nul));
#endif

    if (!kproc_create(run)) {
        KINFO(("Unable to allocate initial kernel process\n"));
        halt();
    }

    {
        PD *controller=procmem_alloc(sizeof(PD),PROCMEM_ZERO);
        if (!controller || !ksched_controller_install(controller)) halt();
    }
    time_init();

    KDEBUG(("BDOS: address of basepage = %p\n", run));

    stdhdl_init();  /* set up system initial standard handles */

    KDEBUG(("BDOS: cinit - osinit successful ...\n"));
}


/*
 *  freetree -  free the directory node tree
 */
static void freetree(DND *d)
{
    DIRTBL_ENTRY *p;
    int i;

    if (d->d_left)
        freetree(d->d_left);
    if (d->d_right)
        freetree(d->d_right);
    if (d->d_ofd)
    {
        xmfreblk(d->d_ofd);
    }
    for (i = 1, p = dirtbl+1; i < NCURDIR; i++, p++)
    {
        if (p->dnd == d)
        {
            p->dnd = NULL;
            /* Keep this slot reserved until its CWD owners drop it. */
        }
    }
    xmfreblk(d);
}


/*
 *  offree - free up all handles associated with the specified DMD
 *
 *  this is used when media change is detected on a device, in order
 *  to cause subsequent I/Os to that device for those handles to fail
 */
static void offree(DMD *d)
{
    ofd_invalidate_drive(d);
}

#if CONF_WITH_XFS_BIO
#include "xfs_bio_disk.h"
#endif

LONG fs_media_changed(WORD drive)
{
    DMD *media;
    DND *directory;
    BPB *bpb;

#if CONF_WITH_XFS_BIO
    xfs_bio_media_lost(drive);
#endif
    if (drive < 0 || drive >= BLKDEVNUM)
        return EDRIVE;
    mint_fat_retire(drive);
    xfs_invalidate_fat_drive(drive);
    if (!drvtbl[drive])
        return E_OK;
    if (drive < 0 || drive >= BLKDEVNUM || !drvtbl[drive])
        return E_CHNG;
    media = drvtbl[drive];
    directory = media->m_dtl;
    kproc_invalidate_file_snapshots();
    offree(media);
    xmfreblk(media);
    drvtbl[drive] = NULL;
    if (directory)
        freetree(directory);
    mark_bcbs_invalid(drive);

    bpb = (BPB *)Getbpb(drive);
    if (!bpb || log_media(bpb, drive)) {
        drvsel &= ~(1UL << drive);
        return bpb ? ENSMEM : E_CHNG;
    }
    return E_OK;
}


/*
 * mark_bcbs_invalid - mark the BCBs for the specified drive as invalid
 */
void mark_bcbs_invalid(int drv)
{
    BCB *bx;
    int i;

    for (i = 0; i < 2; i++)
    {
        for (bx = bufl[i]; bx; bx = bx->b_link)
        {
            if (bx->b_bufdrv == drv)
                bx->b_bufdrv = -1;
        }
    }
}



#if CONF_WITH_USER_COPY && !CONF_WITH_NATIVE_ABI
/*
 * The argument frame of a call, one `long` per argument, for
 * bdos_check_user_args() (bdos/uaccess.c), which is written against that
 * view.  The trap frame packs the arguments in 16-bit words (a LONG or a
 * pointer takes two); the widths are the ones the dispatch below uses, so
 * they come from the same FSHAPE_* of the function.  av[0] is the function
 * number and av[i] the i-th argument, a WORD sign-extended and a LONG
 * as it is (a pointer is 32 bits wide here); what the function does not
 * take is 0.  A function outside the table is left to the dispatch, which
 * answers EINVFN.
 */
static long check_frame_args(const short *pw)
{
    /* 'w': one word, 'l': two words, in the order of the arguments */
    static const char *const widths[] =
    {
        /* V   */ "",    /* W   */ "w",   /* L   */ "l",   /* WW  */ "ww",
        /* LL  */ "ll",  /* LW  */ "lw",  /* LWW */ "lww", /* WLLL*/ "wlll",
        /* P   */ "l",   /* PL  */ "ll",  /* PW  */ "lw",  /* PWW */ "lww",
        /* WLP */ "wll", /* WPL */ "wll", /* WPP */ "wll",
        /* RV  */ "",    /* RL  */ "l",   /* RLW */ "lw"
    };
    /* the calls beyond the table that take pointers (see bdos_check_user_args()) */
    static const struct { WORD fn; const char *w; } extra[] =
    {
#define FILE_FRAME(op, legacy, shape, words) { op, shape },
        GEMDOS_NATIVE_FILE_OPS(FILE_FRAME)
#undef FILE_FRAME
        { GEMDOS_SSYSTEM, "wll" },      /* mode, arg1, arg2 */
        { GEMDOS_MVALIDATE, "wlll" }    /* pid, addr, size, flags */
    };
    long av[5];
    const char *w = NULL;
    unsigned i, word;
    int fn = pw[0];

    if (fn >= 0 && (unsigned)fn <= MAX_FNCALL)
        w = widths[funcs[fn].shape];
    else
        for (i = 0; i < ARRAY_SIZE(extra); i++)
            if (extra[i].fn == fn)
                w = extra[i].w;
    if (!w)
        return E_OK;
    av[0] = fn;
    for (i = 1; i < ARRAY_SIZE(av); i++)
        av[i] = 0;
    word = 1;
    i = 1;
    for (; *w; w++, i++)
    {
        if (*w == 'w')
            av[i] = pw[word++];
        else
        {
            av[i] = (long)pwlong((const WORD *)pw, word);
            word += 2;
        }
    }
    return bdos_check_user_args(av);
}
#endif
#if CONF_WITH_NATIVE_ABI
typedef long OSARG;
#else
typedef short OSARG;
#endif
#if ARCH_M68K
#include "arch/m68k/usertrap.h"
#else
long osif(OSARG *pw);
#endif

/* Only the dispatcher can distinguish an absent entry from EINVFN returned
 * by an implemented function. The m68k user entry consumes that distinction. */
static long osif_impl(OSARG *pw, BOOL *missing)
{
    char *pb2, *p, ctmp;
    int typ, h, i, fn;
    BOOL redirected;
    int max;
    long rc;
    const FND *f;
    BOOL native_fd;

#if CONF_WITH_USER_COPY
#if CONF_WITH_NATIVE_ABI
    rc = bdos_check_user_args(pw);
#else
    rc = check_frame_args(pw);
#endif
    if (rc)
        return rc;
#endif

restrt:
    fn = pw[0];
    native_fd = TRUE;
    switch (fn) {
#define FILE_LEGACY(op, legacy, shape, words) case op: fn = legacy; break;
        GEMDOS_NATIVE_FILE_OPS(FILE_LEGACY)
#undef FILE_LEGACY
    default: native_fd = FALSE; break;
    }

#if CONF_WITH_NATIVE_ABI
    /* A wide register value must never alias a low legacy descriptor. */
    if ((pw[0] == GEMDOS_FCLOSE || pw[0] == GEMDOS_FREAD || pw[0] == GEMDOS_FWRITE ||
         pw[0] == GEMDOS_FDUP || pw[0] == GEMDOS_FCNTL || pw[0] == GEMDOS_FFORCE) &&
        (LONG)pw[1] != (WORD)pw[1])
        return EIHNDL;
    if ((pw[0] == GEMDOS_FSEEK || pw[0] == GEMDOS_FDATIME || pw[0] == GEMDOS_FFORCE) &&
        (LONG)pw[2] != (WORD)pw[2])
        return EIHNDL;
#endif

#if CONF_WITH_GEMDOS_SYNC
    /* FreeMiNT Fsync takes a WORD but synchronizes all filesystems. */
    if (fn == GEMDOS_SYNC || fn == GEMDOS_FSYNC)
        return fs_sync();
#endif
    if (fn == GEMDOS_DREADENTS) {
#if CONF_WITH_NATIVE_ABI
        if ((unsigned long)pw[3] > UINT32_MAX || (unsigned long)pw[4] > UINT32_MAX)
            return EINVAL;
        return xfs_dreadents((LONG)pw[1], (uintptr_t)pw[2], pw[3], pw[4]);
#else
        return xfs_dreadents((LONG)pwlong(pw, 1), (ULONG)pwlong(pw, 3),
                             (ULONG)pwlong(pw, 5), (ULONG)pwlong(pw, 7));
#endif
    }
    if (fn == GEMDOS_DPATHCONF || fn == GEMDOS_DREADLABEL || fn == GEMDOS_DWRITELABEL ||
        fn == GEMDOS_DCNTL || fn == GEMDOS_FCHOWN || fn == GEMDOS_FCHMOD)
        return directory_call(fn, pw);

    if (fn == GEMDOS_FSTAT64 || fn == GEMDOS_FFSTAT64 || fn == GEMDOS_FFSTAT64_32)
        return gemdos_stat64(fn, pw);
    if (fn == GEMDOS_FSYMLINK || fn == GEMDOS_FREADLINK)
        return gemdos_symlink_call(fn, pw);

#if CONF_WITH_NATIVE_ABI
#define HOSTED_LONG(slot, word) ((uintptr_t)pw[slot])
#else
#define HOSTED_LONG(slot, word) ((ULONG)pwlong((const WORD *)pw, word))
#endif
    if (fn == GEMDOS_TGETTIMEOFDAY)
        return gemdos_gettimeofday(HOSTED_LONG(1,1), HOSTED_LONG(2,3));
    if (fn == GEMDOS_TSETTIMEOFDAY)
        return gemdos_settimeofday(HOSTED_LONG(1,1), HOSTED_LONG(2,3));
    if (fn == GEMDOS_TCLOCK_GETTIME64)
        return gemdos_clock_gettime((WORD)pw[1], HOSTED_LONG(2,2));
    if (fn == GEMDOS_PWAITWORD)
        return gemdos_wait_word(HOSTED_LONG(1,1), (ULONG)HOSTED_LONG(2,3), HOSTED_LONG(3,5),
#if CONF_WITH_NATIVE_ABI
                                (WORD)pw[4]);
#else
                                pw[7]);
#endif
    if (fn == GEMDOS_PWAKEWORD)
        return gemdos_wake_word(HOSTED_LONG(1,1), (ULONG)HOSTED_LONG(2,3));
    if (fn == GEMDOS_PSETTHREADPTR)
        return gemdos_set_thread_pointer(HOSTED_LONG(1,1));
    if (fn == GEMDOS_PGETTHREADPTR)
        return gemdos_get_thread_pointer(HOSTED_LONG(1,1));
#undef HOSTED_LONG

    if (fn == GEMDOS_PFDOPEN)
        return xpfdopen();

    /* The canonical timeout is two ABI LONGs, high word first. */
#if CONF_WITH_NATIVE_ABI
#define POLL_ARG(n) ((UQUAD)(unsigned long)pw[n])
#else
#define POLL_ARG(n) ((ULONG)pwlong((const WORD *)pw, 2 * (n) - 1))
#endif
    if (fn == GEMDOS_FPOLL_TIME64) {
        QUAD timeout = (QUAD)(((UQUAD)(ULONG)POLL_ARG(3) << 32) | (ULONG)POLL_ARG(4));
        return xfpoll_time64(POLL_ARG(1), POLL_ARG(2), timeout);
    }
    if (fn == GEMDOS_FPOLL)
        return xfpoll_legacy(POLL_ARG(1), POLL_ARG(2), (LONG)POLL_ARG(3));
    if (fn == GEMDOS_FSELECT) {
#if CONF_WITH_NATIVE_ABI
        return xfselect_legacy((UWORD)pw[1], POLL_ARG(2), POLL_ARG(3), POLL_ARG(4));
#else
        return xfselect_legacy((UWORD)pw[1], (ULONG)pwlong(pw, 2),
                               (ULONG)pwlong(pw, 4), (ULONG)pwlong(pw, 6));
#endif
    }
    if (fn == GEMDOS_FPIPE || fn == GEMDOS_FPIPE32)
        return xfpipe(POLL_ARG(1), fn == GEMDOS_FPIPE32);
    if ((fn >= GEMDOS_FSOCKET && fn <= GEMDOS_FSHUTDOWN) ||
        (fn >= GEMDOS_FSOCKET32 && fn <= GEMDOS_FSHUTDOWN32)) {
        ULONG args[6] = {0};
        unsigned n;
        BOOL wide = fn >= GEMDOS_FSOCKET32;
        unsigned count;

        if (wide)
            fn -= GEMDOS_FSOCKET32 - GEMDOS_FSOCKET;
        count = gemdos_socket_arg_count(fn);
#if !CONF_WITH_NATIVE_ABI
        /* Only the legacy socket calls which consume a descriptor have a WORD. */
        unsigned short_fd = !wide && fn >= GEMDOS_FACCEPT;

        if (short_fd)
            args[0] = (LONG)pw[1];
        for (n = short_fd; n < count; n++)
            args[n] = (ULONG)pwlong(pw, 1 + 2 * n - short_fd);
#else
        for (n = 0; n < count; n++)
            args[n] = (ULONG)pw[n + 1];
#endif
        return unix_socket_call(fn, args, wide ? INT32_MAX : INT16_MAX);
    }
#undef POLL_ARG

#if CONF_WITH_KPROC
    if (fn == GEMDOS_PINFO) {
#if CONF_WITH_NATIVE_ABI
        return kproc_pinfo(pw[1], (VADDR)(unsigned long)pw[2], (unsigned long)pw[3]);
#else
        return kproc_pinfo(pw[1], (ULONG)pwlong((const WORD *)pw, 2),
                           (ULONG)pwlong((const WORD *)pw, 4));
#endif
    }
#endif

#if CONF_WITH_PEXECVE
    if (fn == GEMDOS_PEXECVE) {
#if CONF_WITH_NATIVE_ABI
        /* The mode is a signed WORD. Keep the pointer slots full width
         * until checked by launch_args, including the upper half on x32. */
        if (pw[1] != (WORD)pw[1])
            return EINVFN;
        return xpexecve((WORD)pw[1], (UQUAD)(unsigned long)pw[2],
                        (UQUAD)(unsigned long)pw[3], (UQUAD)(unsigned long)pw[4]);
#else
        return xpexecve(pw[1], (ULONG)pwlong((const WORD *)pw, 2),
                        (ULONG)pwlong((const WORD *)pw, 4),
                        (ULONG)pwlong((const WORD *)pw, 6));
#endif
    }
#endif

#if CONF_WITH_MMAP
    /*
     * The native arguments are unsigned, full-width values: a slot is
     * widened as unsigned, so that a 32-bit value with its top bit set is not
     * sign-extended into a "high half".  The m68k frame is packed (a WORD
     * function, then LONGs); the other ports have a slot per argument.
     */
#if CONF_WITH_NATIVE_ABI
#define MMAP_ARG(n)     ((UQUAD)(unsigned long)pw[n])
#else
#define MMAP_ARG(n)     ((UQUAD)(ULONG)pwlong((const WORD *)pw, 2 * (n) - 1))
#endif
    switch (fn)
    {
#if ARCH_M68K
    case GEMDOS_MBINDALLOC:
        return kproc_bind_alloc(run, MMAP_ARG(1), (LONG)MMAP_ARG(2), MMAP_ARG(3));
#endif
    case GEMDOS_MMAP:
        return kproc_mmap(run, MMAP_ARG(1), MMAP_ARG(2), MMAP_ARG(3),
                          MMAP_ARG(4), MMAP_ARG(5), MMAP_ARG(6));
    case GEMDOS_MUNMAP:
        return kproc_munmap(run, MMAP_ARG(1), MMAP_ARG(2));
    case GEMDOS_MPROT:
        return kproc_mprot(run, MMAP_ARG(1), MMAP_ARG(2), MMAP_ARG(3));
    }
#endif

#if CONF_WITH_SSYSTEM
    /*
     * Ssystem() (0x154) is far outside the funcs[] table above, and
     * unlike every other call handled through it, its arguments don't
     * follow the table's implicit stdio/handle conventions -- so it's
     * special-cased here instead of getting its own funcs[] slot.
     * The architecture and external clients select CONF_WITH_SSYSTEM,
     * including EmuCON's native console-dimension query.
     */
    if (fn == GEMDOS_SSYSTEM)
#if CONF_WITH_NATIVE_ABI
        return xssystem((WORD)pw[1], pw[2], pw[3]);
#else
        /* mode.w, arg1.l, arg2.l: three words in a row after the mode */
        return xssystem(pw[1], *(LONG_ALIAS *)&pw[2], *(LONG_ALIAS *)&pw[4]);
#endif
    if (fn == GEMDOS_SYSCONF)               /* the same, and for the same reason */
        return xsysconf((WORD)pw[1]);
#endif

#if CONF_WITH_GEMDOS_SHUTDOWN
    /*
     * Shutdown() (0x151) is far outside the funcs[] table too.  Its one
     * argument is a LONG: two words on the m68k stack, the narrowed low 32
     * bits of a slot elsewhere.
     */
    if (fn == GEMDOS_SHUTDOWN)
#if CONF_WITH_NATIVE_ABI
        return xshutdown((LONG)pw[1]);
#else
        return xshutdown(*(LONG_ALIAS *)&pw[1]);
#endif
#endif

#if CONF_WITH_KPROC
    /* the MiNT process calls, outside the table too (bdos/mintproc.c) */
    {
        BOOL handled;

        rc = mintproc_call(fn, pw, &handled);
        if (handled)
            return rc;
    }
#endif

    /*
     * Malloc(), Mxalloc(), Mfree() and Mshrink() of a process with an address
     * space of its own are served from private pages of that address space,
     * not from the kernel's pools (and not from the small window the
     * basepage and environment are in).  Anything else -- a block Mfree()
     * is given that is not one of those, say the process's own environment
     * -- takes the ordinary path below.
     */
    if (kproc_has_heap(run))
    {
        long amount;
#if CONF_WITH_NATIVE_ABI
        long *lw = pw;
#else
        /* the calls below, decoded from the words of the 68000 trap frame */
        long lwbuf[6];
        long *lw = lwbuf;

        memset(lwbuf, 0, sizeof lwbuf);
        switch (fn)
        {
        case GEMDOS_PSETLIMIT:          /* limit.w, value.l */
            lw[1] = pw[1];
            lw[2] = pwlong((const WORD *)pw, 2);
            break;
        case GEMDOS_MACCESS:            /* addr.l, size.l, mode.w */
            lw[1] = pwlong((const WORD *)pw, 1);
            lw[2] = pwlong((const WORD *)pw, 3);
            lw[3] = pw[5];
            break;
        case GEMDOS_MVALIDATE:          /* pid.w, addr.l, size.l, flags.l */
            lw[1] = pw[1];
            lw[2] = pwlong((const WORD *)pw, 2);
            lw[3] = pwlong((const WORD *)pw, 4);
            lw[4] = pwlong((const WORD *)pw, 6);
            break;
        case GEMDOS_MXALLOC:            /* size.l, mode.w */
            lw[1] = pwlong((const WORD *)pw, 1);
            lw[2] = pw[3];
            break;
        case GEMDOS_MALLOC:             /* size.l */
        case GEMDOS_MFREE:              /* addr.l */
            lw[1] = pwlong((const WORD *)pw, 1);
            break;
        case GEMDOS_MSHRINK:            /* 0.w, addr.l, size.l */
            lw[2] = pwlong((const WORD *)pw, 2);
            lw[3] = pwlong((const WORD *)pw, 4);
            break;
        default:
            break;
        }
#endif

        /* the arguments are x32 values in 64-bit syscall slots: a LONG is
         * its low 32 bits (Malloc(-1) arrives as 0xffffffff, or sign-extended),
         * a pointer is zero-extended.  They are narrowed in the slots
         * themselves, so that the ordinary path below -- Mfree() of the
         * environment, Mshrink() of a basepage loaded for the caller -- gets
         * the same values. */
        switch (fn)
        {
        case GEMDOS_PSETLIMIT:
            return kproc_psetlimit(run, (WORD)lw[1], (LONG)lw[2]);
        case GEMDOS_MACCESS:
            /* (the addresses stay the whole 64-bit slots: bits above 32 make
             * it no x32 address, which the checks reject) */
            return kproc_maccess(run, (VADDR)lw[1], (LONG)lw[2], (WORD)lw[3]);
        case GEMDOS_MVALIDATE:
            return kproc_mvalidate(run, (WORD)lw[1], (VADDR)lw[2], (LONG)lw[3],
                                   (UQUAD)lw[4]);
        case GEMDOS_MXALLOC:
            /* the protection bits of the mode word: only what this memory
             * model can give is allocated (kproc_uheap_mode()) */
            rc = kproc_uheap_mode((WORD)lw[2]);
            if (rc)
                return rc;
            /* fall through: the size is read as Malloc() does */
        case GEMDOS_MALLOC:
            lw[1] = (LONG)lw[1];
            amount = lw[1];
            if (amount == -1L)
                return (long)kproc_uheap_largest(run);
            if (amount <= 0L)
                return 0;
            return (long)kproc_uheap_alloc(run, (ULONG)amount);
        case GEMDOS_MFREE:
            lw[1] = (ULONG)lw[1];
#if ARCH_M68K && CONF_WITH_MMAP
            rc = kproc_resize_bound(run, (ULONG)lw[1], 0);
            if (rc != EINVFN) return rc;
#endif
            if (lw[1] >= USER_HEAP_BASE && lw[1] < USER_STACK_TOP)
                return kproc_uheap_free(run, (ULONG)lw[1]);
#ifndef __x86_64__                      /* (its user space is all of the 32-bit x32 range) */
            if ((ULONG)lw[1] >= USER_VA_LIMIT)
                return EIMBA;           /* kernel memory is not the process's to free */
#endif
            break;
        case GEMDOS_MSHRINK:
            lw[2] = (ULONG)lw[2];
            lw[3] = (LONG)lw[3];
#if ARCH_M68K && CONF_WITH_MMAP
            rc = kproc_resize_bound(run, (ULONG)lw[2], lw[3]);
            if (rc != EINVFN) return rc;
#endif
            if (lw[2] >= USER_HEAP_BASE && lw[2] < USER_STACK_TOP)
                return kproc_uheap_shrink(run, (ULONG)lw[2], lw[3]);
#ifndef __x86_64__
            if ((ULONG)lw[2] >= USER_VA_LIMIT)
                return EIMBA;
#endif
            break;
        }
    }

    /*
     * Super() (function 0x20): m68k/ARM intercept this directly in their
     * own assembly GEMDOS trap entry (bdos/arch/{m68k,arm}/rwa.S) before
     * ever reaching osif(), doing real supervisor-mode/user-stack
     * switching there -- neither ever falls through to here for this
     * function, so funcs[0x20] being NI (below) has never mattered for
     * them. x86-64's trap.c dispatches straight into osif() with no
     * equivalent entry-level interception, and has no real CPL0/CPL3
     * distinction for a GEMDOS caller's own code to toggle yet either:
     * every current caller, kernel-mode internal or the as-yet-unused
     * ring-3 syscall path alike, is already executing at CPL0 by the
     * time osif() runs -- #334's real per-process ring-3 application
     * execution, the actual point of Super(), doesn't exist yet.
     *
     * Until it does, this is a degenerate but honest stand-in: every
     * call (query, switch-to-supervisor, switch-to-user) reports
     * "already supervisor" by returning 0, rather than falling through
     * to funcs[0x20]'s NI and returning EINVFN -- which a caller like
     * kprint.c's vkprintf() (see its own Super()/SuperToUser() pattern)
     * would otherwise misread as a real (bogus) stack pointer to later
     * restore.
     */
    if (fn == GEMDOS_SUPER)
        return 0;

    if (fn == GEMDOS_FCNTL) {
        if (native_fd)
#if CONF_WITH_NATIVE_ABI
            return xfcntl((LONG)pw[1], (UQUAD)(unsigned long)pw[2], (UWORD)pw[3]);
#else
            return xfcntl((LONG)pwlong(pw, 1), (ULONG)pwlong(pw, 3), (UWORD)pw[5]);
#endif
#if CONF_WITH_NATIVE_ABI
        return xfcntl((WORD)pw[1], (UQUAD)(unsigned long)pw[2], (UWORD)pw[3]);
#else
        return xfcntl(pw[1], (ULONG)pwlong((const WORD *)pw, 2), (UWORD)pw[4]);
#endif
    }
    if (fn < 0 || fn > MAX_FNCALL
#if ARCH_M68K
        || funcs[fn].fncall.v == ni
#endif
        ) {
        if (missing)
            *missing = TRUE;
        return EINVFN;
    }

    KDEBUG(("BDOS (fn=0x%04x)\n",fn));

    if (setjmp(errbuf))
    {
        rc = errcode;
        /* hard error processing */
        KDEBUG(("Error code gotten from some longjmp(), back in osif(): %ld\n",rc));

        /* is this a media change ? */
        if (rc == E_CHNG)
        {
            rc = fs_media_changed(errdrv);
            if (rc < 0)
                return rc;

            rwerr = 0;
            errdrv = 0;
            goto restrt;
        }

        /* else handle as hard error on disk for now */
        mark_bcbs_invalid(errdrv);

        return rc;
    }

    /* Finish interrupted directory removal before another filesystem call
     * can reuse its directory slot or released clusters. Keep process exit
     * and memory services usable even if the disk remains unavailable. */
    if ((fn >= 0x36 && fn < 0x48) || (fn >= 0x4e && fn <= 0x57))
        ofd_reap();
#if CONF_WITH_MMAP
    if (fn == GEMDOS_DFREE || fn == GEMDOS_DGETPATH)
        return directory_legacy_query(fn,pw);
#endif
    f = &funcs[fn];
    typ = f->stdio_typ;

    if (typ && fn && ((fn<12) || ((fn>=16) && (fn<=19)))) /* std funcs */
    {
        WORD standard = typ & 0x3f;

        h = PD_UFT(run)[standard];
        redirected=h>0;
        if (process_files_managed(run) || redirected) {
            FS_HANDLE handle;
            WORD bios;

            if (fs_handle_lookup(standard, &handle) != E_OK) return EIHNDL;
            bios = console_bios_access(&handle, (typ & STDIO_WRITE) != 0);
            if (bios == EACCDN) return EACCDN;
            /* The device driver reads available bytes without entering the
             * classic blocking console or line editor. */
            redirected = !bios || (!handle.bios && !(typ & STDIO_WRITE) &&
                         (xfs_handle_status_flags(&handle) & GEMDOS_O_NDELAY));
            if (process_files_managed(run)) h = standard;
        }
        if (redirected)
        {   /* handle standard device functions redirected to a file */
            switch(fn)
            {
            case 6:                 /* Crawio() */
                if (pw[1] != 0xFF)
                    goto rawout;
                FALLTHROUGH;
            case 1:                 /* Cconin() */
            case 3:                 /* Cauxin() */
            case 7:                 /* Crawcin() */
            case 8:                 /* Cnecin() */
                /*
                 * if an error occurs when reading the file, we handle it
                 * the same way as MiNT (standard TOS returns garbage here)
                 */
                if (xread(h,1L,&ctmp) != 1L)
                    return EOF_INDICATOR;
                return ctmp;

            case 2:                 /* Cconout */
            case 4:                 /* Cauxout() */
            case 5:                 /* Cprnout() */
                /*  M01.01.07  */
                /*  write the char in the int at pw[1]  */
            rawout:
                ofd_reap();
#if CONF_WITH_NATIVE_ABI
                xwrite(h , 1L , (char *) &pw[1]);
#else
                xwrite(h , 1L , ((char*) &pw[1])+1);
#endif
                return 0; /* dummy */

            case 9:                 /* Cconws() */
                ofd_reap();
                pb2 = *((char **) &pw[1]);
                xwrite_user(h,strlen(pb2),pb2);
                return 0; /* dummy */

            case 10:                /* Cconrs() */
                pb2 = *((char **) &pw[1]);
                max = (unsigned char)*pb2++;
                rc = xfs_read_console_line(h, (UBYTE *)pb2, max);
                if (rc != EINVFN)
                    return rc;
                p = pb2 + 1;
                for (i = 0; max--; i++, p++)
                {
                    if (xread(h,1L,p) == 1)
                    {
                        if (*p == 0x0d)
                        {       /* eat the lf */
                            xread(h,1L,&ctmp);
                            break;
                        }
                    }
                    else
                        break;
                }
                *pb2 = i;
                return 0;

            case 11:                /* Cconis() */
            case 18:                /* Cauxis() */
                if (eof(h))
                    return 0L;
                FALLTHROUGH;

            case 16:                /* Cconos() */
            case 17:                /* Cprnos() */
            case 19:                /* Cauxos() */
                return -1L;
            }
        }

    }

    rc = 0;
    if ((fn == GEMDOS_FOPEN) || (fn == GEMDOS_FCREATE)) /* open, create */
    {
#if !CONF_WITH_VOLUMEFS
        const SPECNAME *entry;
#endif
#if CONF_WITH_NATIVE_ABI
        WORD mode = (WORD)pw[2];
#else
        WORD mode = pw[3];
#endif
#if CONF_WITH_NATIVE_ABI
        p = (char *)(uintptr_t)pw[1];
#else
        p = (char *)(uintptr_t)pwlong(pw, 1);
#endif
        if (fn == GEMDOS_FOPEN && !strncasecmp(p, "CON:", sizeof("CON:")) &&
            process_files_binding_generation(run, PROCESS_CONSOLE_FD)) {
            UBYTE fd_flags = 0;

            if ((mode & MODE_FSM) == FO_DIRECTORY)
                return EPTHNF;
            if (mode & MODE_FSM) {
                if (mode & FO_NOINHERIT) fd_flags |= GEMDOS_FD_CLOEXEC;
                if (mode & FO_CLOFORK) fd_flags |= GEMDOS_FD_CLOFORK;
            }
            return process_files_open_console(native_fd ? INT32_MAX : INT16_MAX, fd_flags);
        }
#if !CONF_WITH_VOLUMEFS
        for (i = 0, entry = specname_table; i < SN_ENTRIES; i++, entry++)
        {
            if (strcmp(p,entry->name) == 0)
            {
                if (fn == GEMDOS_FOPEN && (mode & 0x70) == FO_DIRECTORY)
                    rc = EPTHNF;
                else
                    rc = entry->handle;
                break;
            }
        }
#endif
        if (fn == GEMDOS_FOPEN) {
            if (rc)
                return native_fd && rc > 0
                    ? process_files_open_bios(run, (WORD)rc, INT32_MAX) : rc;
            return xopen_bounded(p, mode, native_fd ? INT32_MAX : INT16_MAX);
        }
        if (native_fd) {
            if (rc)
                return rc > 0 ? process_files_open_bios(run, (WORD)rc, INT32_MAX) : rc;
            return xcreat_bounded(p, (UBYTE)mode, INT32_MAX);
        }
    }

    if (native_fd) {
#if CONF_WITH_NATIVE_ABI
#define FD_LONG(reg, word) pw[reg]
#define FD_WORD(reg, word) ((WORD)pw[reg])
#else
#define FD_LONG(reg, word) pwlong(pw, word)
#define FD_WORD(reg, word) pw[word]
#endif
        LONG first = (LONG)FD_LONG(1, 1);

        switch (fn) {
        case GEMDOS_FCLOSE:
            return first < BIOS_HANDLE_MIN ? EIHNDL : xclose_fd(first);
        case GEMDOS_FREAD:
            return xread_user_fd(first, (LONG)FD_LONG(2, 3), (void *)(uintptr_t)FD_LONG(3, 5));
        case GEMDOS_FWRITE:
            return xwrite_user_fd(first, (LONG)FD_LONG(2, 3), (void *)(uintptr_t)FD_LONG(3, 5));
        case GEMDOS_FSEEK:
            return xlseek_fd(first, (LONG)FD_LONG(2, 3), FD_WORD(3, 5));
        case GEMDOS_FDUP:
            return process_files_managed(run) ? process_files_duplicate(run, first, run, -1, INT32_MAX) :
                first >= 0 && first < NUMSTD ? xdup(first) : EIHNDL;
        case GEMDOS_FFORCE:
            return xforce_fd(first, (LONG)FD_LONG(2, 3));
        case GEMDOS_FDATIME:
            return xgsdtof_fd((DOSTIME *)(uintptr_t)FD_LONG(1, 1), (LONG)FD_LONG(2, 3), FD_WORD(3, 5));
        default:
            return EINVFN;
        }
#undef FD_LONG
#undef FD_WORD
    }

    if (!rc)
    {
#if CONF_WITH_NATIVE_ABI
        switch(f->nparms)
        {
        case 0:
            rc = (*f->fncall.p0)();
            break;

        case 1:
            rc = (*f->fncall.p1)(pw[1]);
            break;

        case 2:
            rc = (*f->fncall.p2)(pw[1],pw[2]);
            break;

        case 3:
            rc = (*f->fncall.p3)(pw[1],pw[2],pw[3]);
            break;

        case 4:
            rc = (*f->fncall.p4)(pw[1],pw[2],pw[3],pw[4]);
            break;
        default:
            rc = EINTRN;    /* Internal error */
        }
#else
        /*
         * A LONG argument spans two consecutive words in pw[]; pwlong()
         * reassembles it from those two big-endian WORDs by value
         * (shift+or), not by reinterpreting pw's storage as a LONG --
         * that would alias a WORD lvalue through a LONG pointer, which
         * is undefined behaviour under strict aliasing even though
         * m68k itself never faults on a word-aligned-but-not-longword-
         * aligned access.
         */
#define PWLONG(i) pwlong(pw, i)
        switch(f->shape)
        {
        case FSHAPE_V:
            rc = (*f->fncall.v)();
            break;

        case FSHAPE_W:
            rc = (*f->fncall.w)(pw[1]);
            break;

        case FSHAPE_L:
            rc = (*f->fncall.l)(PWLONG(1));
            break;

        case FSHAPE_WW:
            rc = (*f->fncall.ww)(pw[1],pw[2]);
            break;

        case FSHAPE_LL:
            rc = (*f->fncall.ll)(PWLONG(1),PWLONG(3));
            break;

        case FSHAPE_LW:
            rc = (*f->fncall.lw)(PWLONG(1),pw[3]);
            break;

        case FSHAPE_LWW:
            rc = (*f->fncall.lww)(PWLONG(1),pw[3],pw[4]);
            break;

        case FSHAPE_WLLL:
            rc = (*f->fncall.wlll)(pw[1],(void*)PWLONG(2),(void*)PWLONG(4),(void*)PWLONG(6));
            break;

        case FSHAPE_P:
            rc = (*f->fncall.p)((void*)PWLONG(1));
            break;

        case FSHAPE_PL:
            rc = (*f->fncall.pl)((void*)PWLONG(1),PWLONG(3));
            break;

        case FSHAPE_PW:
            rc = (*f->fncall.pw)((void*)PWLONG(1),pw[3]);
            break;

        case FSHAPE_PWW:
            rc = (*f->fncall.pww)((void*)PWLONG(1),pw[3],pw[4]);
            break;

        case FSHAPE_WLP:
            rc = (*f->fncall.wlp)(pw[1],PWLONG(2),(void*)PWLONG(4));
            break;

        case FSHAPE_WPL:
            rc = (*f->fncall.wpl)(pw[1],(void*)PWLONG(2),PWLONG(4));
            break;

        case FSHAPE_WPP:
            rc = (*f->fncall.wpp)(pw[1],(void*)PWLONG(2),(void*)PWLONG(4));
            break;

        case FSHAPE_RV:
            rc = (long)(*f->fncall.rv)();
            break;

        case FSHAPE_RL:
            rc = (long)(*f->fncall.rl)(PWLONG(1));
            break;

        case FSHAPE_RLW:
            rc = (long)(*f->fncall.rlw)(PWLONG(1),pw[3]);
            break;

        default:
            rc = EINTRN;    /* Internal error */
        }
#undef PWLONG
#endif
    }


    KDEBUG(("BDOS returns: 0x%08lx\n",rc));

    return rc;
}

#if ARCH_M68K
long m68k_osif(OSARG *pw, BOOL *missing)
#else
long osif(OSARG *pw)
#endif
{
#if !ARCH_M68K
    BOOL *missing = NULL;
#endif
    long result;
    FS_ERROR_STATE enclosing_error = *fs_error_current();
    ksched_cancel_point();
    result = osif_impl(pw, missing);
    /* Restore the enclosing disk-error target before cancellation or return. */
    *fs_error_current() = enclosing_error;
    ksched_cancel_point();
    return result;
}
