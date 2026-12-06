/* Standard GEM VDI pen -> device palette-index ordering. */
#ifndef VDI_COLMAP_H
#define VDI_COLMAP_H
#include "portab.h"
static const WORD vdi_pen_order[16] =
    { 0, 15, 1, 2, 4, 6, 3, 5, 7, 8, 9, 10, 12, 14, 11, 13 };

/* Preserve the GEM black and white positions in a 256-entry palette. */
static __inline__ unsigned int vdi_palette_index(unsigned int pen)
{
    if (pen == 1) return 255;
    if (pen == 255) return 15;
    return pen < 16 ? (unsigned int)vdi_pen_order[pen] : pen;
}
#endif
