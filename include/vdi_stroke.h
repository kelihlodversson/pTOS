/* Scan-converted wide line geometry shared by the GEM renderers.
 * Copyright 1982 by Digital Research Inc. All rights reserved.
 * Copyright 1999 by Caldera, Inc. and Authors.
 * Copyright 2002-2025 The EmuTOS development team.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef PTOS_VDI_STROKE_H
#define PTOS_VDI_STROKE_H
#include <stdint.h>

#define VDI_MAX_LINE_WIDTH 40
#define VDI_SQUARE_END 0
#define VDI_ARROW_END 1
#define VDI_ROUND_END 2
#define VDI_CIRCLE_ROWS (VDI_MAX_LINE_WIDTH + 1)

static inline int vdi_line_width(int width, int maximum)
{
    if (width < 1) return 1;
    if (width > maximum) width = maximum;
    return width & 1 ? width : width - 1;
}

/* Bresenham's circle sampled as horizontal spans above its centre.
 * Resample those spans for the classic pixel aspect ratios. */
static inline int vdi_stroke_circle(short spans[VDI_CIRCLE_ROWS], int width,
                                    int pixel_width, int pixel_height)
{
    int radius = (width + 1) / 2;
    int x = 0, y = radius, error = 3 - 2 * y;
    int rows = (int32_t)width * pixel_width / pixel_height / 2 + 1;
    int i, j, next, sum;
    if (rows > VDI_CIRCLE_ROWS) rows = VDI_CIRCLE_ROWS;
    while (x <= y) {
        spans[y] = x;
        spans[x] = y;
        if (error < 0) error += 4 * x + 6;
        else {
            error += 4 * (x - y) + 10;
            y--;
        }
        x++;
    }
    if (pixel_width < pixel_height) {
        x = 0;
        for (i = 0; i < rows; i++) {
            y = (2 * i + 1) * (int32_t)pixel_height / pixel_width / 2;
            sum = 0;
            for (j = x; j <= y && j <= radius; j++) sum += spans[j];
            spans[i] = sum / (y - x + 1);
            x = y + 1;
        }
    } else if (pixel_width > pixel_height) {
        for (i = rows - 1, next = 0; i > 0; i--) {
            int half = spans[i / 2];
            spans[i] = (half + next) / 2;
            next = half;
        }
    }
    return rows;
}

static inline int32_t vdi_stroke_abs(int32_t value)
{
    return value < 0 ? -value : value;
}

/* Compute the GEM arrowhead in square-pixel space, then scale the vertical
 * offsets back to the device. head[0..1] is the shaft's new endpoint offset,
 * head[2..3] is the perpendicular half-width. */
static inline int32_t vdi_stroke_round(int64_t value, int32_t divisor)
{
    return value < 0 ? -((-value + divisor / 2) / divisor) :
                        (value + divisor / 2) / divisor;
}

static inline int vdi_stroke_arrow(int32_t dx, int32_t dy, int width,
                                    int pixel_width, int pixel_height, int32_t head[4])
{
    int length = width < 4 ? 8 : 3 * width - 1;
    int half = length / 2;
    uint64_t distance, root, closer;
    int32_t ux, uy;

    dy = vdi_stroke_round((int64_t)dy * pixel_height, pixel_width);
    distance = (int64_t)dx * dx + (int64_t)dy * dy;
    if (distance < (unsigned int)(length * length)) return 0;
    /* Rounded integer square root of the squared vector length. */
    root = distance;
    closer = (root + 1) / 2;
    while (closer < root) {
        root = closer;
        closer = (root + distance / root) / 2;
    }
    if (distance - root * root > root) root++;
    ux = vdi_stroke_round((int64_t)dx * 1000, (int32_t)root);
    uy = vdi_stroke_round((int64_t)dy * 1000, (int32_t)root);
    head[0] = vdi_stroke_round(length * ux, 1000);
    head[1] = vdi_stroke_round(vdi_stroke_round(length * uy, 1000) * pixel_width, pixel_height);
    head[2] = vdi_stroke_round(-half * uy, 1000);
    head[3] = vdi_stroke_round(vdi_stroke_round(half * ux, 1000) * pixel_width, pixel_height);
    return 1;
}

/* Walk the octant until the offset nearest the perpendicular starts to
 * diverge. In a tie prefer the point nearest the 45-degree diagonal. */
static inline void vdi_stroke_perpendicular(const short *spans, int rows,
                                            int32_t vx, int32_t vy, short offset[2])
{
    int32_t x = vdi_stroke_abs(vx), y = vdi_stroke_abs(vy);
    int32_t best = INT32_MAX;
    int u = spans[0], v = 0, best_u = 0, best_v = 0;
    for (;;) {
        int32_t distance = vdi_stroke_abs(u * y - v * x);
        if (distance > best || (distance == best &&
            vdi_stroke_abs(best_u - best_v) <= vdi_stroke_abs(u - v))) break;
        best = distance;
        best_u = u;
        best_v = v;
        if (v == rows - 1) {
            if (u <= 1) break;
        } else if (spans[v + 1] >= u - 1) {
            u = spans[++v];
            continue;
        }
        u--;
    }
    offset[0] = vx < 0 ? -best_u : best_u;
    offset[1] = vy < 0 ? -best_v : best_v;
}
#endif
