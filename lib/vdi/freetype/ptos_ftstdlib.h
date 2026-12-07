/* Native descriptor policy for FreeType streams. SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef PTOS_FTSTDLIB_H
#define PTOS_FTSTDLIB_H

#include <freetype/config/ftstdlib.h>
#include <mint/fopen.h>
#include <mint/osbind.h>

static inline FILE *ptos_ft_fopen(const char *path, const char *mode)
{
    const short share_deny_write = 0x20;
    /* A cloned image can still own the copied FreeType face and stream. */
    long fd = Fopen(path, share_deny_write | FO_NOINHERIT);
    FILE *stream;

    if (fd < 0) return NULL;
    stream = fdopen(fd, mode);
    if (!stream) Fclose(fd);
    return stream;
}

#undef ft_fopen
#define ft_fopen ptos_ft_fopen

#endif
