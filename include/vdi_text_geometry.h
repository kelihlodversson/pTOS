/* Bitmap text geometry shared with the legacy GEM text dispatcher.
 * Copyright 1982 by Digital Research Inc. All rights reserved.
 * Copyright 1999 by Caldera, Inc. and Authors.
 * Copyright 2002-2025 The EmuTOS development team.
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef PTOS_VDI_TEXT_GEOMETRY_H
#define PTOS_VDI_TEXT_GEOMETRY_H

/* Preserve the Atari distinction between 0 and a rounded full turn. */
static inline short vdi_text_angle(short angle)
{
    int normalized = angle % 3600;
    if (normalized < 0) normalized += 3600;
    return ((normalized + 450) / 900) * 900;
}

static inline void vdi_text_extent(short angle, short width, short height, short box[8])
{
    int i;
    for (i = 0; i < 8; i++) box[i] = 0;
    switch (angle) {
    case 900:
        box[0] = box[2] = height;
        box[3] = box[5] = width;
        break;
    case 1800:
        box[0] = box[6] = width;
        box[1] = box[3] = height;
        break;
    case 2700:
        box[4] = box[6] = height;
        box[1] = box[7] = width;
        break;
    default:
        box[2] = box[4] = width;
        box[5] = box[7] = height;
        break;
    }
}
#endif
