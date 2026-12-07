/*
 * gemsuper.h - header for EmuTOS AES function call handler
 *
 * Copyright (C) 2002-2022 The EmuTOS development team
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

#ifndef GEMSUPER_H
#define GEMSUPER_H
#include "aesglobal.h"
#include "aes_prg.h"

typedef struct aespb {
    WORD *control;
    AESGLOBAL *global;
    WORD *intin;
    WORD *intout;
    intptr_t *addrin;
    intptr_t *addrout;
} AESPB;

/* Native userspace parameter-block entry. */
LONG aes(AESPB *pb);
LONG aes_prg(AESPB *pb, const AES_PRG_LAUNCH *prg);

#endif
