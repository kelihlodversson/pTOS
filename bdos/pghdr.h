/*
 * pghdr.h - header file for program loaders, 'size' pgms, etc.
 *
 * Copyright (C) 2001 Lineo, Inc.
 * Copyright (C) 2015-2019 The EmuTOS development team
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

#ifndef PGHDR_H
#define PGHDR_H

/* Allocation requirements returned by the native ELF probe. */
typedef struct
{
    LONG text_bytes;
    LONG data_bytes;
    LONG bss_bytes;
    ULONG flags;
} PGM_REQUIREMENTS;

#endif /* PGHDR_H */
