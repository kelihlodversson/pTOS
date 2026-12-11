/* Wide-intermediate counterpart of native ob_actxywh's 3D adjustment. */
#ifndef GEMOBJBOUNDS_H
#define GEMOBJBOUNDS_H
#include "portab.h"
#include "obdefs.h"
/* WORD geometry scratch margin used by the shared 3D renderer. */
static inline LONG ob_3d_padding(WORD border)
{
    return 8+3L*(border < 0 ? -(LONG)border : border);
}
/* Hit tests keep the logical rectangle of shadowed objects. */
static inline WORD ob_3d_adjust(UWORD flags, UWORD state, BOOL hit)
{
    if (!(flags & FL3DOBJ) || (hit && (state & SHADOWED))) return 0;
    return ADJ3DSTD + ((state & OUTLINED) ? ADJ3DOUT : 0);
}
static inline WORD ob_box_thickness(UWORD type, UWORD flags, WORD spec_thickness)
{
    WORD thickness = spec_thickness;
    if (type == G_TITLE) thickness = 1;
    if (type == G_BUTTON) thickness = -1 - !!(flags & EXIT) - !!(flags & DEFAULT);
    return thickness > 128 ? thickness - 256 : thickness;
}
void ob_3d_bounds(const OBJECT *object, WORD border, BOOL hit,
                  LONG *x, LONG *y, LONG *width, LONG *height);
#endif
