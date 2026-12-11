/* Shared caller-local 3D geometry, retaining native GEM expansion rules.
 * Copyright (C) 2026 The pTOS development team. GPL version 2 or later. */
#include "gemobjbounds.h"

void ob_3d_bounds(const OBJECT *object, WORD border, BOOL hit,
                  LONG *x, LONG *y, LONG *width, LONG *height)
{
    WORD adjust;
    *width = object->ob_width; *height = object->ob_height;
    adjust = ob_3d_adjust(object->ob_flags, object->ob_state, hit);
    if (!adjust) return;
    *x -= adjust; *y -= adjust; *width += 2*adjust; *height += 2*adjust;
    if ((object->ob_state & SHADOWED) && border < 0) {
        *width -= (LONG)border*ADJ3DSHA;
        *height -= (LONG)border*ADJ3DSHA;
    }
}
