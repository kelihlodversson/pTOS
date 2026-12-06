/*
 * Shared GEM marker shapes from vdi/vdi_marker.c.
 * Copyright 1982 by Digital Research Inc. All rights reserved.
 * Copyright 1999 by Caldera, Inc. and Authors.
 * Copyright 2002-2025 The EmuTOS development team.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef PTOS_VDI_MARKERS_H
#define PTOS_VDI_MARKERS_H
#include "portab.h"

/* Marker definitions */
static const WORD m_dot[] = { 1, 2, 0, 0, 0, 0 };
static const WORD m_plus[] = { 2, 2, 0, -3, 0, 3, 2, -4, 0, 4, 0 };
static const WORD m_star[] = { 3, 2, 0, -3, 0, 3, 2, 3, 2, -3, -2, 2, 3, -2, -3, 2};
static const WORD m_square[] = { 1, 5, -4, -3, 4, -3, 4, 3, -4, 3, -4, -3 };
static const WORD m_cross[] = { 2, 2, -4, -3, 4, 3, 2, -4, 3, 4, -3 };
static const WORD m_dmnd[] = { 1, 5, -4, 0, 0, -3, 4, 0, 0, 3, -4, 0 };

static const WORD *const vdi_marker_shape[] = {
    m_dot, m_plus, m_star, m_square, m_cross, m_dmnd
};
#endif
