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


/* Probe the native image before allocating process memory. */
#if CONF_WITH_BINFMT
LONG kpgmhdrld_error(char *s, PGM_REQUIREMENTS *hd, PGM_FILE *h, DISK_ERROR *error)
#else
LONG kpgmhdrld(char *s, PGM_REQUIREMENTS *hd, PGM_FILE *h)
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
#endif
        r = EPLFMT;
        goto fail;
    }

    /* Native ELF claims its own malformed headers. */
    if (magic[0] == 0x7f && magic[1] == 'E' && magic[2] == 'L' && magic[3] == 'F')
    {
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
LONG kpgmhdrld(char *s, PGM_REQUIREMENTS *hd, PGM_FILE *h)
{
    DISK_ERROR error = {0};
    LONG rc = kpgmhdrld_error(s, hd, h, &error);
    DISK_RETHROW(error);
    return rc;
}
#endif


/* Consume the open executable after probing its allocation requirements. */
LONG kpgmld(PD *p, PGM_FILE h, const char *filename,
            const struct dl_start_vectors *vectors, BOOL legacy_elf_vectors)
{
    LONG r;

#if CONF_WITH_ELF_SHARED
    r = elf_interp_load(h, p, filename, vectors);
    if (r == 1)
#endif
        r = elf_pgmld(h, p, filename, vectors, legacy_elf_vectors);
    pgm_file_close(h, NULL);
    return r;
}
