/*
 * elfinterp.c - standard ELF interpreter loading, no symbol resolution (#660)
 * Copyright (C) 2026 The pTOS development team.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "emutos.h"
#include "fs.h"
#include "gemerror.h"
#include "kheap.h"
#include "tosvars.h"
#include "bdosstub.h"
#include "kproc.h"
#include "fileback.h"
#include "elfinterp.h"
#include "../lib/ldso/image.h"

/*
 * Both images are admitted through bounded reads of their retained file
 * backings (#1102): the loader never holds the files in the kernel heap, and
 * the mappings keep the files' identity after the loader's handles close.
 */
typedef struct {
    DL_IMAGE_SOURCE source;
    FILE_BACKING *backing;
    LONG error;
} BACKED_SOURCE;

static int backed_read(void *context, uint32_t offset, uint32_t size, void *out)
{
    BACKED_SOURCE *source = context;
    LONG rc = fileback_current(source->backing) ?
              fileback_read_at(source->backing, offset, out, (LONG)size) : EREADF;

    if (rc != (LONG)size && !source->error)
        source->error = rc < 0 ? rc : EREADF;
    return rc != (LONG)size;
}

static void backed_source(BACKED_SOURCE *source, FILE_BACKING *backing)
{
    source->source.read = backed_read;
    source->source.context = source;
    source->backing = backing;
    source->error = E_OK;
}

/* pgm_file_read() reports the transferred length; dispatch needs E_OK. */
static LONG read_at(PGM_FILE h, ULONG offset, void *buffer, LONG count)
{
    LONG rc = DISK_CALL(pgm_file_read(h, offset, buffer, count));

    return rc < 0 ? rc : rc == count ? E_OK : EPLFMT;
}

static LONG plan_read(BACKED_SOURCE *source, uint32_t role, DL_IMAGE *plan)
{
    int status = dl_image_read_source(plan, &source->source,
                                      fileback_size(source->backing),
                                      role, &dl_image_abi);

    if (status == DL_OK)
        return E_OK;
    return source->error ? source->error : EPLFMT;
}

/* a field of the ELF header or of a program header, in the byte order of the
 * file (EI_DATA: 1 little endian, 2 big endian) */
static ULONG word(const UBYTE *p, BOOL big)
{
    if (big)
        return ((ULONG)p[0] << 24) | ((ULONG)p[1] << 16) | ((ULONG)p[2] << 8) | (ULONG)p[3];
    return (ULONG)p[0] | ((ULONG)p[1] << 8) | ((ULONG)p[2] << 16) | ((ULONG)p[3] << 24);
}

static ULONG half(const UBYTE *p, BOOL big)
{
    return big ? ((ULONG)p[0] << 8) | p[1] : (ULONG)p[0] | ((ULONG)p[1] << 8);
}

LONG elf_interp_load(PGM_FILE h, PD *pd, const char *filename,
                     const struct dl_start_vectors *vectors)
{
    UBYTE header[52], ph[32], interp[DL_MAX_INTERP];
    char pathname[DL_MAX_INTERP + 3];
    BACKED_SOURCE main_source = { {NULL, NULL}, NULL, E_OK };
    BACKED_SOURCE interp_source = { {NULL, NULL}, NULL, E_OK };
    FILE_BACKING *backing = NULL;
    DL_IMAGE main_plan, interp_plan;
    ULONG phoff, entsize, count, i;
    LONG rc;
    PGM_FILE handle = 0;
    BOOL opened = FALSE;
    BOOL big;

    rc = read_at(h, 0, header, sizeof(header));
    if (rc)
        return rc;
    /* The sizing pass has checked class/machine/endian. Do not parse an
     * unbounded or overflowing program-header table even for dispatch. */
    big = header[5] == 2;
    phoff = word(header + 28, big);
    entsize = half(header + 42, big);
    count = half(header + 44, big);
    if (!count || entsize < 32 ||
        phoff > 0x7fffffffUL || count * entsize > 0x7fffffffUL - phoff)
        return EPLFMT;
    for (i = 0; i < count; i++) {
        rc = read_at(h, phoff + i * entsize, ph, sizeof(ph));
        if (rc)
            return rc;
        if (word(ph, big) == 3)
            break;
    }
    if (i == count)
        return 1;                       /* ordinary static ELF/PIE */
    rc = fileback_get_description(h, &backing);
    if (rc < 0)
        return rc;
    backed_source(&main_source, backing);
    rc = plan_read(&main_source, DL_IMAGE_EXECUTABLE, &main_plan);
    if (rc)
        goto done;
    /* ELF absolute paths are rooted on the boot filesystem. Translate
     * separators for GEMDOS explicitly; never inherit a caller's drive/CWD. */
    if (bootdev < 0 || bootdev >= 26) {
        rc = EPLFMT;
        goto done;
    }
    rc = fileback_current(main_source.backing) ?
         fileback_read_at(main_source.backing, main_plan.interp_offset,
                          interp, (LONG)main_plan.interp_size) : EREADF;
    if (rc < 0)
        goto done;
    if (rc != (LONG)main_plan.interp_size) {
        rc = EPLFMT;
        goto done;
    }
    /* The admission pass validated the path bytes in an earlier read; a
     * retained backing does not promise the file has not changed since. */
    if (interp[0] != '/' || interp[main_plan.interp_size - 1]) {
        rc = EPLFMT;
        goto done;
    }
    for (i = 1; i < main_plan.interp_size - 1; i++) {
        if (!interp[i]) {
            rc = EPLFMT;
            goto done;
        }
    }
    pathname[0] = 'A' + bootdev;
    pathname[1] = ':';
    for (i = 0; i < main_plan.interp_size; i++) {
        UBYTE c = interp[i];

        if (c == ':' || c == '\\' || (c && (c < 32 || c == 127))) {
            rc = EPLFMT;
            goto done;
        }
        pathname[i + 2] = c == '/' ? '\\' : c;
    }
    rc = DISK_CALL(pgm_file_open(pathname, &handle));
    if (rc < 0)
        goto done;
    opened = TRUE;
    rc = fileback_get_description(handle, &backing);
    if (rc < 0)
        goto done;
    backed_source(&interp_source, backing);
    rc = plan_read(&interp_source, DL_IMAGE_INTERPRETER, &interp_plan);
    if (rc)
        goto done;
    rc = kproc_set_interpreter(pd, &main_plan, main_source.backing,
                               &interp_plan, interp_source.backing,
                               filename, vectors);
done:
    if (opened) {
        LONG closed = pgm_file_close(handle, NULL);
        if (!rc && closed < 0)
            rc = closed;
    }
    fileback_put(interp_source.backing);
    fileback_put(main_source.backing);
    return rc;
}
