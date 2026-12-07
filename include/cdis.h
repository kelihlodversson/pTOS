/* Native Core Display Interface Services. SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef PTOS_CDIS_H
#define PTOS_CDIS_H

#define CDIS_M68K_SELECTOR 0x43444953     /* "CDIS" in D0 */
#define CDIS_ARM_SVC       22
#define CDIS_X32_CLASS     0x104
#define CDIS_DISPLAY_INFO   0
#define CDIS_SURFACE_CREATE 1
#define CDIS_SURFACE_INFO   2
#define CDIS_XRGB8888_LE    1            /* bytes B, G, R, ignored */
#define CDIS_MASKED_RGB8888_LE 2         /* bytes B, G, R, coverage (0 or opaque) */
#define CDIS_INVERT_MASK_LE   3          /* four bytes, last byte selects inversion */

#ifndef __ASSEMBLER__
#include <stdint.h>

typedef struct {
    uint32_t width;
    uint32_t height;
} CDIS_DISPLAY;

typedef struct {
    uint32_t format;
    uint32_t width;
    uint32_t height;
    uint32_t stride;                    /* bytes, top-to-bottom rows */
} CDIS_LAYOUT;

typedef struct {
    CDIS_LAYOUT layout;
    uint32_t bytes;
    uint32_t generation;
    uint32_t content_revision;          /* wraps modulo 2^32, compare for inequality */
} CDIS_SURFACE;
#endif
#endif
