/* Shared native GEM resource scaling and form centering.
 * Copyright 1999, Caldera Thin Clients, Inc.
 * Copyright 2002-2026 The EmuTOS development team. GPL version 2 or later. */
#include "emutos.h"
#include "obdefs.h"
#include "gemobjop.h"
#include "optimopt.h"
#include "gemlayout.h"

void rs_obfix_metrics(OBJECT *tree, WORD curob, WORD wchar, WORD hchar, WORD screen_width)
{
    WORD offset;
    WORD *p;

    /* set X,Y,W,H */
    p = &tree[curob].ob_x;

    for (offset=0; offset<4; offset++)
        p[offset] = gem_obfix_coordinate(p[offset], offset, wchar, hchar, screen_width);
}


void ob_center_metrics(OBJECT *tree, GRECT *pt, WORD screen_width, WORD screen_height, WORD hbox)
{
    WORD x, y, thickness = 0;
    OBSPEC spec;
    WORD dummy;
    GRECT scratch;

    gem_center_position(tree->ob_width, tree->ob_height, screen_width,
                        screen_height, hbox, &x, &y);
    tree->ob_x = x;
    tree->ob_y = y;
    if (tree->ob_state & SHADOWED)
        ob_sst(tree, ROOT, &spec, &dummy, &dummy, &dummy, &scratch, &thickness);
    gem_center_bounds(pt, x, y, tree->ob_width, tree->ob_height, tree->ob_state, thickness);
}
