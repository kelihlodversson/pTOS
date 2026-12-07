/*
 * Shared scanline geometry from the GEM polygon renderer.
 * Copyright 1982 by Digital Research Inc. All rights reserved.
 * Copyright 1999 by Caldera, Inc. and Authors.
 * Copyright 2002-2025 The EmuTOS development team.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef PTOS_VDI_GEOMETRY_H
#define PTOS_VDI_GEOMETRY_H

#include <stdint.h>

/* ST-compatible pixel-width heuristic used by GEM's device geometry. */
static inline short vdi_st_pixel_width(uint32_t width, uint32_t height)
{
    if (5 * width >= 12 * height) return 169;
    return width < 480 ? 338 : 372;
}

/* GEM's fill pairs intersections. Count the upper endpoint of each edge
 * and omit the lower endpoint, so shared vertices have the right parity. */
static inline int vdi_scanline_crossing(int x1, int y1, int x2, int y2, int y, short *x)
{
    uint32_t dy, distance, product;
    if ((y < y1) == (y < y2)) return 0;
    if (x1 > x2) {
        int swap = x1;
        x1 = x2; x2 = swap;
        swap = y1;
        y1 = y2; y2 = swap;
    }
    dy = y1 < y2 ? y2 - y1 : y1 - y2;
    distance = y < y1 ? y1 - y : y - y1;
    product = distance * (uint32_t)(x2 - x1);
    /* Both differences fit in an unsigned WORD. Round only after dividing
     * so increasing a product near UINT32_MAX cannot overflow. */
    *x = x1 + (int)(product / dy) + (product % dy >= (dy + 1) / 2);
    return 1;
}

static inline void vdi_sort_crossings(short *x, int count)
{
    int i, j;
    for (i = 1; i < count; i++) {
        short next = x[i];
        for (j = i; j > 0 && x[j-1] > next; j--) x[j] = x[j-1];
        x[j] = next;
    }
}
#endif
