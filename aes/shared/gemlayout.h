/* Caller-local GEM layout using explicit workstation metrics. */
#ifndef GEMLAYOUT_H
#define GEMLAYOUT_H
#include "portab.h"
#include "obdefs.h"
/* Resource coordinates encode a cell count followed by a pixel offset. */
static inline WORD gem_obfix_coordinate(WORD encoded, WORD field, WORD wchar,
                                        WORD hchar, WORD width)
{
    UWORD cells = (UWORD)encoded & 0xff;
    WORD pixels = (UWORD)encoded >> 8;
    LONG position = field == 2 && cells == 80 ? width :
                    (LONG)cells * ((field & 1) ? hchar : wchar);
    return (WORD)(position + (pixels > 128 ? pixels - 256 : pixels));
}

static inline void gem_center_position(WORD width, WORD height, WORD screen_width,
                                       WORD screen_height, WORD hbox, WORD *x, WORD *y)
{
    *x = (screen_width - width) / 2;
    *y = hbox + ((screen_height - hbox - height) / 2);
}

static inline void gem_center_bounds(GRECT *rect, WORD x, WORD y, WORD width,
                                     WORD height, UWORD state, WORD thickness)
{
    if (state & OUTLINED) {
        x = x < 3 ? 0 : x - 3;
        y = y < 3 ? 0 : y - 3;
        width += 6;
        height += 6;
    }
    if (state & SHADOWED) {
        LONG shadow = thickness < 0 ? -2L * thickness : 2L * thickness;
        width += shadow;
        height += shadow;
    }
    r_set(rect, x, y, width, height);
}
void rs_obfix_metrics(OBJECT *tree, WORD object, WORD wchar, WORD hchar, WORD screen_width);
void ob_center_metrics(OBJECT *tree, GRECT *rect, WORD screen_width, WORD screen_height, WORD hbox);
#endif
