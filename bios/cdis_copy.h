/* Packed scanout row copies. SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef PTOS_CDIS_COPY_H
#define PTOS_CDIS_COPY_H
#include "portab.h"
#include "string.h"

/* Both pointers already address the first pixel of the rectangle. */
static inline void cdis_copy_rows(UBYTE *destination, const UBYTE *source, ULONG pitch,
                                  ULONG row_bytes, ULONG rows)
{
    ULONG row;

    if (row_bytes == pitch) {
        memcpy(destination, source, rows * pitch);
        return;
    }
    for (row = 0; row < rows; row++)
        memcpy(destination + row * pitch, source + row * pitch, row_bytes);
}
#endif
