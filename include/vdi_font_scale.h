/*
 * GEM bitmap font scaling from vdi/vdi_text.c.
 * Copyright 1982 by Digital Research Inc. All rights reserved.
 * Copyright 1999 by Caldera, Inc. and Authors.
 * Copyright 2002-2025 The EmuTOS development team.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef PTOS_VDI_FONT_SCALE_H
#define PTOS_VDI_FONT_SCALE_H

#include <stdint.h>

static inline uint16_t vdi_font_increment(uint16_t actual, uint16_t requested, short *up)
{
    *up = requested >= actual;
    if (*up) {
        requested -= actual;
        if (requested >= actual) return 0xffff;
    } else if (!requested) {
        requested = 1;
    }
    return ((uint32_t)requested << 16) / actual;
}

/* The original DDA starts at 0x7fff. Return the number of output
 * pixels after advancing n source pixels. */
static inline unsigned int vdi_font_advance(unsigned int n, uint16_t increment, short up)
{
    if (increment == 0xffff) return n * 2;
    return (n >> 16) * increment + (((n & 0xffffU) * (uint32_t)increment + 0x7fffU) >> 16)
           + (up ? n : 0);
}

static inline unsigned int vdi_font_scaled_size(unsigned int n, uint16_t increment,
                                                short up)
{
    unsigned int scaled = vdi_font_advance(n, increment, up);
    return n && !scaled ? 1 : scaled;
}
#endif
