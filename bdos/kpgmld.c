/*
 * kpgmld.c - program load
 *
 * Copyright (C) 2001 Lineo, Inc.
 *               2013-2017 The EmuTOS development team
 *
 * Authors:
 *  SCC  Steven C. Cavender
 *  MAD  Martin Doering
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

/* #define ENABLE_KDEBUG */

#include "config.h"
#include "portab.h"
#include "fs.h"
#include "proc.h"
#if CONF_WITH_ELF_SHARED
#include "elfinterp.h"
#endif
#include "gemerror.h"
#include "pghdr.h"
#include "string.h"
#include "kprint.h"
#if CONF_WITH_BINFMT
#include "bdosstub.h"
#define HEADER_CALL(call) DISK_CALL_ERROR(call, error)
static BOOL pgmld_foreign;
BOOL kpgm_can_interpret(void) { return pgmld_foreign; }
#else
#define HEADER_CALL(call) (call)
#endif


/*
 * forward prototypes
 */

#if CONF_WITH_PRG_LOADER
static LONG pgmld01(PGM_FILE h, PD *pdptr, PGMHDR01 *hd);
#endif
#if CONF_WITH_PRG_LOADER || DETECT_NATIVE_FEATURES
static LONG pgfix01(UBYTE **lastcp, LONG nrelbytes, PGMINFO *pi);
#endif

/*
 * executable format detected by kpgmhdrld() and consumed by kpgmld().
 * xexec() (the only caller) loads a program's header and body in two
 * consecutive, strictly serial steps, so a single module variable is
 * enough to carry the format between them; it never needs to nest.
 */
static WORD pgmld_format;

/* TRUE iff the program kpgmhdrld() just read is a classic GEMDOS PRG */
BOOL kpgm_is_prg(void)
{
#if CONF_WITH_PRG_LOADER
    return pgmld_format == PGMLD_PRG;
#else
    return FALSE;
#endif
}

/*
 * kpgmhdrld - load program header
 *
 * contrary to what was before, we load the prg header first,
 * then allocate the basepage, choosing the memory pool according to
 * the flags and the amount of memory needed. Then, we actually load
 * the program.
 */
#if CONF_WITH_BINFMT
LONG kpgmhdrld_error(char *s, PGMHDR01 *hd, PGM_FILE *h, DISK_ERROR *error)
#else
LONG kpgmhdrld(char *s, PGMHDR01 *hd, PGM_FILE *h)
#endif
{
    LONG r;
    UBYTE magic[4];

#if CONF_WITH_BINFMT
    pgmld_foreign = FALSE;
#endif
    r = HEADER_CALL(pgm_file_open(s, h)); /* open file for read */
#if CONF_WITH_XFS
    /* Pexec has historically reported a missing executable as EFILNF,
     * including when its parent directory or drive was absent. Preserve
     * that result now that the loader opens through the VFS directly. */
    if (r == EPTHNF || r == EDRIVE)
        return EFILNF;
#endif
    if (r < 0L)
        return r;

    r = HEADER_CALL(pgm_file_read(*h, 0, magic, 4L)); /* read magic number */
    if (r < 0L)
        goto fail;
    if (r != 4) {
#if CONF_WITH_BINFMT
        pgmld_foreign = TRUE;
#if CONF_WITH_PRG_LOADER
        if (r >= 2 && magic[0] == 0x60 && magic[1] == 0x1a) pgmld_foreign = FALSE;
#endif
#endif
        r = EPLFMT;
        goto fail;
    }

#if CONF_WITH_ELF_LOADER
    /* ELF binary linked with ld --emit-relocs (see elfld.c) */
    if (magic[0] == 0x7f && magic[1] == 'E' && magic[2] == 'L' && magic[3] == 'F')
    {
        pgmld_format = PGMLD_ELF;
        r = HEADER_CALL(elf_pgmhdrld(*h, hd,
#if CONF_WITH_BINFMT
                                   &pgmld_foreign
#else
                                   NULL
#endif
                                   ));
        if (r)
            goto fail;
        return 0;
    }
#endif

#if CONF_WITH_PRG_LOADER
    /* classic Atari GEMDOS PRG */
    if (magic[0] == 0x60 && magic[1] == 0x1a)
    {
        pgmld_format = PGMLD_PRG;

        r = HEADER_CALL(pgm_file_read(*h, 2, hd, (LONG)sizeof(*hd)));
        if (r < 0L)
            goto fail;
        if (r != (LONG)sizeof(PGMHDR01)) {
            r = EPLFMT;
            goto fail;
        }

        return 0;
    }
#endif

    KDEBUG(("BDOS kpgmhdrld: Unknown executable format!\n"));
#if CONF_WITH_BINFMT
    pgmld_foreign = TRUE;
#endif
    r = EPLFMT;
fail:
#if CONF_WITH_BINFMT
    {
        LONG closed = pgm_file_close(*h, error);
        if (closed < 0) {
            pgmld_foreign = FALSE;
            r = error->code ? error->code : closed;
        }
    }
#else
    pgm_file_close(*h, NULL);
#endif
    return r;
}

#if CONF_WITH_BINFMT
LONG kpgmhdrld(char *s, PGMHDR01 *hd, PGM_FILE *h)
{
    DISK_ERROR error = {0};
    LONG rc = kpgmhdrld_error(s, hd, h, &error);
    DISK_RETHROW(error);
    return rc;
}
#endif


/*
 *  kpgmld - load program except the header (which has already been read)
 *
 *  The program space follows PD
 *
 * Arguments:
 * p - ptr to PD
 * h - file handle opened by kpgmhdrld
 * hd - the program header read by kpgmhdrld
 */
LONG kpgmld(PD *p, PGM_FILE h, PGMHDR01 *hd, const char *filename,
            const struct dl_start_vectors *vectors, BOOL legacy_elf_vectors,
            BOOL accessory)
{
    LONG r;

    (void)filename;
    (void)vectors;
    (void)legacy_elf_vectors;
    (void)accessory;
    switch (pgmld_format) {
#if CONF_WITH_ELF_LOADER
    case PGMLD_ELF:
#if CONF_WITH_ELF_SHARED
        r = elf_interp_load(h, p, filename, vectors);
        if (r != 1)
            break;
#endif
#if CONF_WITH_USER_ASPACE
        r = elf_pgmld(h, p, filename, vectors, legacy_elf_vectors);
#elif CONF_WITH_SHARED_EXEC
        r = elf_pgmld(h, p, filename, vectors, legacy_elf_vectors, accessory);
#else
        r = vectors ? EINVFN : elf_pgmld(h, p);
#endif
        break;
#endif
#if CONF_WITH_PRG_LOADER
    case PGMLD_PRG:
        r = vectors ? EINVFN : pgmld01(h, p, hd);
        break;
#endif
    default:
        r = EPLFMT;
        break;
    }

    KDEBUG(("BDOS pgmld: return code=0x%lx\n",r));

    pgm_file_close(h, NULL);
    return r;
}


/*
 * pgmld01 - oldest known gemdos load format
 * It is very similar to cp/m 68k load in the (open) program file with
 * handle 'h' using load file strategy like cp/m 68k.  Specifically:
 *
 * - read in program header and determine format parameters
 * - seek past the symbol table to the start of the relo info
 * - read in the first offset (it's different than the rest in that
 *   it is a longword instead of a byte).
 * - make the first adjustment until we run out of relocation info or
 *   we have an error
 * - read in relocation info into the bss area
 * - call pgfix01() to fix up the code using that info
 * - zero out the bss
 */
#if CONF_WITH_PRG_LOADER
static LONG pgmld01(PGM_FILE h, PD *pdptr, PGMHDR01 *hd)
{
    PGMINFO *pi;
    PD      *p;
    PGMINFO pinfo;
    UBYTE   *cp;
    LONG    relst;
    LONG    flen;
    LONG    r;

    ULONG offset;

    pi = &pinfo;
    p = pdptr;
    relst = 0;

    /* calculate program load info */

    pi->pi_tlen=hd->h01_tlen;
    pi->pi_dlen=hd->h01_dlen;
    flen = pi->pi_tlen + pi->pi_dlen;

    pi->pi_blen = hd->h01_blen;
    pi->pi_slen = hd->h01_slen;
    pi->pi_tpalen = p->p_hitpa - p->p_lowtpa - sizeof(PD);
    pi->pi_tbase = (UBYTE *)(p+1);      /*  1st byte after PD   */
    pi->pi_bbase = pi->pi_tbase + flen;
    pi->pi_dbase = pi->pi_tbase + pi->pi_tlen;


    /*
     * see if there is enough room to load in the file, then see if
     * the requested bss space is larger than the space we have to offer
     */

    if ((flen > pi->pi_tpalen) || (pi->pi_tpalen-flen < pi->pi_blen))
        return ENSMEM;

    /* initialize PD fields */

    memcpy(&p->p_tbase, &pi->pi_tbase, 6 * sizeof(long));

    /*
     * read in the program file (text and data)
     * if there is an error reading in the file or if it is an abs
     * file, then we are finished
     */

    r = pgm_file_read(h, 0x1c, pi->pi_tbase, flen);
    if (r < 0)
        return r;

    if (r != flen)
        return EPLFMT;

    if (hd->h01_abs)
        return 0;           /* do we need to clr bss here? */

    /*
     * if not an absolute format, position past the symbols and start
     * the reloc pointer (flen is tlen + dlen).
     */

    /**********  should change hard coded 0x1c  ******************/

    KDEBUG(("BDOS pgmld01: flen=0x%lx, pi_slen=0x%lx\n",flen,pi->pi_slen));

    if (flen < 0 || (ULONG)flen > INT32_MAX - 0x1cUL ||
        (ULONG)pi->pi_slen > INT32_MAX - 0x1cUL - (ULONG)flen)
        return EPLFMT;
    offset = 0x1cUL + (ULONG)flen + (ULONG)pi->pi_slen;
    r = pgm_file_read(h, offset, &relst, (LONG)sizeof(relst));

    KDEBUG(("BDOS pgmld01: relst=0x%lx\n",relst));

    if (r < 0L)
        return r;

    if (r != sizeof(relst))
        return EPLFMT;
    offset += sizeof(relst);

    if (relst != 0)
    {
        cp = pi->pi_tbase + relst;

        /*  make sure we didn't wrap memory or overrun the bss  */

        if ((cp < pi->pi_tbase) || (cp >= pi->pi_bbase))
            return EPLFMT;

        *((long *)(cp)) += (long)pi->pi_tbase ; /*  1st fixup     */

        flen = (long)p->p_hitpa - (long)pi->pi_bbase;   /* M01.01.0925.01 */

        for ( ; ; )
        {
            /*  read in more relocation info  */
            r = pgm_file_read(h, offset, pi->pi_bbase, flen);
            if (r <= 0)
                break;

            offset += (ULONG)r;
            /*  do fixups using that info  */
            r = pgfix01(&cp, r, pi);
            if (r <= 0)
                break;
        }

        if (r < 0)                      /* M01.01.1023.01 */
            return r;
    }

    /* clear the bss or the whole heap */

    if (hd->h01_flags & PF_FASTLOAD)
    {
        flen =  pi->pi_blen;                            /* clear only the bss */
    }
    else
    {
        flen = (long)p->p_hitpa - (long)pi->pi_bbase;   /* clear the whole heap */
    }
    if (flen > 0)
        bzero(pi->pi_bbase, flen);

    return 0;
}
#endif /* CONF_WITH_PRG_LOADER */


/*
 * pgfix01 - do the next set of fixups
 *
 *  returns:
 *      stat01:
 *              >0: all offsets in bss used up, read in more
 *              =0: offset of 0 encountered, no more fixups
 *              <0: EPLFMT (load file format error)
 *
 * Arguments:
 *  lastcp    - the last longword fixed up, which the fixups go on from;
 *              updated, for the next chunk of relocation info
 *  nrelbytes - number of avail rel values
 *  pi        - program info pointer
 */

#if CONF_WITH_PRG_LOADER || DETECT_NATIVE_FEATURES
static LONG pgfix01(UBYTE **lastcp, LONG nrelbytes, PGMINFO *pi)
{
    UBYTE *cp;              /*  code pointer                */
    UBYTE *rp;              /*  relocation info pointer     */
    LONG  n;                /*  nbr of relocation bytes     */
    UBYTE *bbase;           /*  base addr of bss segment    */
    LONG  tbase;            /*  base addr of text segment   */

    cp = *lastcp;
    rp = (UBYTE *)pi->pi_bbase;
    n = nrelbytes;
    tbase = (LONG)pi->pi_tbase;
    bbase = (UBYTE *)pi->pi_bbase;

    while(n-- && (*rp != 0))
    {
        /* the distance to the end of text and data is checked before cp
         * moves, so that a long run of escapes cannot wrap it around */
        ULONG rem, step;

        if (cp > bbase)
            return EPLFMT;
        rem = (ULONG)(bbase - cp);
        if (*rp == 1)
        {
            if (rem < 0xfe)
                return EPLFMT;
            cp += 0xfe;
        }
        else
        {
            step = *rp;     /* the byte at rp, not sign extended */
            if (rem < step + 4)             /* room for the longword written */
                return EPLFMT;
            cp += step;
            if (((LONG)cp) & 1)
                return EPLFMT;
            *((long *)cp) += tbase;
        }
        ++rp;
    }

    *lastcp = cp;               /* the next chunk of relocation info goes on from here */
    return (++n == 0) ? 1 : 0;
}
#endif /* CONF_WITH_PRG_LOADER || DETECT_NATIVE_FEATURES */


#if DETECT_NATIVE_FEATURES
LONG kpgm_relocate(PD *p, long length)
{
    UBYTE   *cp;
    LONG    *rp;
    LONG    flen;
    PGMINFO pinfo;
    PGMINFO *pi;
    PGMHDR01 *hd;
    UWORD   abs_flag;

    KDEBUG(("BDOS kpgm_relocate: lotpa=%p hitpa=%p len=0x%lx\n",p->p_lowtpa,p->p_hitpa,length));

    hd = (PGMHDR01*)(((char*)(p+1)) + 2);
    pi = &pinfo;
    abs_flag = hd->h01_abs;

    pi->pi_tlen=hd->h01_tlen;
    pi->pi_dlen=hd->h01_dlen;
    flen = pi->pi_tlen + pi->pi_dlen;

    pi->pi_blen = hd->h01_blen;
    pi->pi_slen = hd->h01_slen;
    pi->pi_tpalen = p->p_hitpa - p->p_lowtpa - sizeof(PD);
    pi->pi_tbase = (UBYTE *)(p+1);      /*  1st byte after PD   */
    pi->pi_bbase = pi->pi_tbase + flen;
    pi->pi_dbase = pi->pi_tbase + pi->pi_tlen;

    /* move the code to the right position (after the PD - basepage) */
    memmove(p+1, (char*)(p+1) +2+sizeof(PGMHDR01), flen);

    KDEBUG(("BDOS kpgm_relocate: tlen=0x%lx, dlen=0x%lx, slen=0x%lx\n",
            pi->pi_tlen,pi->pi_dlen,pi->pi_slen));
    KDEBUG(("BDOS kpgm_relocate: flen=0x%lx, tpalen=0x%lx\n",flen,pi->pi_tpalen));

    /*
     * see if there is enough room to load in the file, then see if
     * the requested bss space is larger than the space we have to offer
     */

    if ((flen > pi->pi_tpalen) || (pi->pi_tpalen-flen < pi->pi_blen))
    {
        KDEBUG(("BDOS kpgm_relocate: ENSMEM\n"));
        return ENSMEM;
    }

    KDEBUG(("BDOS kpgm_relocate: abs=0x%x\n",abs_flag));

    /* initialize PD fields */

    memcpy(&p->p_tbase, &pi->pi_tbase, 6*sizeof(long));

    if (abs_flag)
        return 0;

    /* relocation information present */
    rp = (LONG*) (pi->pi_tbase+2+sizeof(PGMHDR01)+flen+pi->pi_slen);
    if (*rp)
    {
        cp = pi->pi_tbase + *rp++;

        /*  make sure we didn't wrap memory or overrun the bss  */
        if ((cp < pi->pi_tbase) || (cp >= pi->pi_bbase))
            return EPLFMT;

        *((long *)(cp)) += (long)pi->pi_tbase;  /*  1st fixup     */

        /* move the relocation info to the pi_bbase */
        length -= ((long)rp) - (long)pi->pi_tbase;
        memmove(pi->pi_bbase, rp, length);

        /* fixup with the reloc information available */
        pgfix01(&cp, length, pi);
    }

    /* clear the whole heap */
    flen = (long)p->p_hitpa - (long)pi->pi_bbase;
    if (flen > 0)
        bzero(pi->pi_bbase, flen);

    return 0;
}
#endif
