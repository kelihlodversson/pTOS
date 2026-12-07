/*
 * Shared fixed-point GEM curve geometry.
 * Copyright 1982 by Digital Research Inc. All rights reserved.
 * Copyright 1999 by Caldera, Inc. and Authors.
 * Copyright 2002-2025 The EmuTOS development team.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef PTOS_VDI_CURVES_H
#define PTOS_VDI_CURVES_H
#include <stdint.h>

/*
 * the maximum value (in tenths of a degree) that can be looked up
 * in sin_tbl[] below
 */
#define MAX_TABLE_ANGLE 896
#define SINE_TABLE_SIZE ((MAX_TABLE_ANGLE/8)+1)

/*
 * Sines of angles 0-90 degrees in 0.8 degree steps, normalized to 0-65536
 *
 * NOTE: because of the construction of this table, there is no entry for
 * exactly 90 degrees (the final entry is for 89.6 degrees).  We take
 * advantage of this to scale to a maximum value which we cannot actually
 * return.  We special-case the maximum value in clc_pts() which is the
 * only place where we use this table.
 */
static const uint16_t sin_tbl[SINE_TABLE_SIZE] = {
     0,   915,  1830,  2744,  3658,  4572,  5484,  6395,
  7305,  8214,  9121, 10026, 10929, 11831, 12729, 13626,
 14519, 15410, 16298, 17183, 18064, 18942, 19816, 20686,
 21553, 22415, 23272, 24125, 24974, 25817, 26656, 27489,
 28317, 29140, 29956, 30767, 31572, 32371, 33163, 33949,
 34729, 35501, 36267, 37026, 37777, 38521, 39258, 39986,
 40708, 41421, 42126, 42823, 43511, 44191, 44862, 45525,
 46179, 46824, 47459, 48086, 48703, 49310, 49908, 50496,
 51075, 51643, 52201, 52750, 53287, 53815, 54332, 54838,
 55334, 55819, 56293, 56756, 57208, 57649, 58078, 58497,
 58903, 59299, 59683, 60055, 60415, 60764, 61101, 61426,
 61739, 62040, 62328, 62605, 62870, 63122, 63362, 63589,
 63804, 64007, 64197, 64375, 64540, 64693, 64833, 64960,
 65075, 65177, 65266, 65343, 65407, 65458, 65496, 65522,
 65534
};

static inline unsigned int vdi_curve_sine(unsigned int angle)
{
    unsigned int index = angle / 8;
    unsigned int fraction = angle % 8;
    unsigned int sample = sin_tbl[index];
    if (fraction) sample += (sin_tbl[index + 1] - sample) * fraction / 8;
    return sample;
}

/* Return the signed screen offset at angle in tenths of a degree. */
static inline void vdi_curve_offset(int angle, unsigned int rx, unsigned int ry,
                                    int *x, int *y)
{
    int quadrant;
    angle %= 3600;
    if (angle < 0) angle += 3600;
    quadrant = angle / 900;
    if (quadrant & 1)
        angle = 900 - angle % 900;
    else
        angle %= 900;

    if (angle > MAX_TABLE_ANGLE) {
        *x = 0;
        *y = ry;
    } else if (angle < 900 - MAX_TABLE_ANGLE) {
        *x = rx;
        *y = 0;
    } else {
        *x = (vdi_curve_sine(900 - angle) * (uint32_t)rx + 32768U) >> 16;
        *y = (vdi_curve_sine(angle) * (uint32_t)ry + 32768U) >> 16;
    }
    if (quadrant == 1 || quadrant == 2) *x = -*x;
    if (quadrant == 0 || quadrant == 1) *y = -*y;
}

#define VDI_ROUND_CORNER_POINTS 5
#define VDI_ROUND_BOX_EDGES (4 * VDI_ROUND_CORNER_POINTS)

/* Preserve the five TOS samples per corner and the nominal radius of
 * 1/64 of the device width. The final point closes an outline. */
static inline void vdi_rounded_box(const short corners[4], int xmax,
                                   int pixel_width, int pixel_height,
                                   short points[2 * (VDI_ROUND_BOX_EDGES + 1)])
{
    static const int offsets[] = {0, 12539, 23170, 30273, 32767};
    int left = corners[0], top = corners[1], right = corners[2], bottom = corners[3];
    int xradius, yradius, swap, corner, i;
    if (left > right) { swap = left; left = right; right = swap; }
    if (top > bottom) { swap = top; top = bottom; bottom = swap; }
    xradius = xmax >> 6;
    if (xradius > ((int32_t)right - left) / 2) xradius = ((int32_t)right - left) / 2;
    yradius = xradius * (int32_t)pixel_width / pixel_height;
    if (yradius > ((int32_t)bottom - top) / 2) yradius = ((int32_t)bottom - top) / 2;
    for (corner = 0; corner < 4; corner++) {
        int cx = corner < 2 ? right - xradius : left + xradius;
        int cy = corner == 0 || corner == 3 ? top + yradius : bottom - yradius;
        for (i = 0; i < VDI_ROUND_CORNER_POINTS; i++) {
            int sample = corner & 1 ? VDI_ROUND_CORNER_POINTS - 1 - i : i;
            int dx = offsets[sample] * (int32_t)xradius / 32767;
            int dy = offsets[VDI_ROUND_CORNER_POINTS - 1 - sample] * (int32_t)yradius / 32767;
            int index = 2 * (corner * VDI_ROUND_CORNER_POINTS + i);
            points[index] = corner < 2 ? cx + dx : cx - dx;
            points[index + 1] = corner == 0 || corner == 3 ? cy - dy : cy + dy;
        }
    }
    points[2 * VDI_ROUND_BOX_EDGES] = points[0];
    points[2 * VDI_ROUND_BOX_EDGES + 1] = points[1];
}

#endif
