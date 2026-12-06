/*
 * vdi_gdp.c - implement GDP functions
 *
 * Copyright 1982 by Digital Research Inc.  All rights reserved.
 * Copyright 1999 by Caldera, Inc. and Authors:
 * Copyright 2002-2022 by The EmuTOS development team
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

#include "emutos.h"
#include "intmath.h"
#include "aesext.h"
#include "vdi_defs.h"
#include "lineavars.h"


#include "vdi_curves.h"

/* Definitions for sine and cosine */
#define    HALFPI    900
#define    PI        1800
#define    TWOPI     3600

/*
 * local GDP variables
 *
 * these are used to pass values to clc_arc(), clc_nsteps(), and clc_pts()
 */
static WORD beg_ang, del_ang, end_ang;
static WORD xc, xrad, yc, yrad;


static void clc_pts(Point *point, WORD angle)
{
    int x, y;
    vdi_curve_offset(angle, xrad, yrad, &x, &y);
    point->x = xc + x;
    point->y = yc + y;
}

/*
 * clc_arc - calculates the positions of all the points necessary to draw
 *           a circular/elliptical arc (or a circle/ellipse), and draws it
 */
static void clc_arc(Vwk * vwk, int steps)
{
    WORD i, start, angle;
    Point * point;

    point = (Point *)PTSIN;
    start = beg_ang;
    clc_pts(point++, start);
    for (i = 1; i < steps; i++) {
        angle = mul_div(del_ang, i, steps) + start;
        clc_pts(point, angle);
        if (*(LONG *)point != *(LONG *)(point-1))   /* ignore duplicates */
            point++;
    }
    clc_pts(point++, end_ang);
    steps = point - (Point *)PTSIN; /* number of points, not number of steps */

    /*
     * If pie wedge, draw to center
     * (when 'polygon' runs, it always connects the first point to the last)
     */
    if ((CONTRL->subcode == 3) || (CONTRL->subcode == 7)) { /* v_pieslice()/v_ellpie() */
        point->x = xc;
        point->y = yc;
        steps++;
    }

    point = (Point *)PTSIN;
    /*
     * If arc or ellarc, we draw a line;
     * otherwise (pieslice, circle, ellipse, ellpie), we draw a polygon
     */
    if ((CONTRL->subcode == 2) || (CONTRL->subcode == 6)) { /* v_arc() or v_ellarc() */
        if (vwk->line_width == 1) {
            set_LN_MASK(vwk);
            polyline(vwk, point, steps, vwk->line_color);
            /* If the ends are arrowed, output them. */
            if ((vwk->line_beg | vwk->line_end) & ARROWED)
                arrow(vwk, point, steps);
        } else
            wideline(vwk, point, steps);
    }
    else
        polygon(vwk, point, steps);
}



/*
 * gdp_rbox - implements v_rbox(), v_rfbox()
 */
static void gdp_rbox(Vwk *vwk)
{
    WORD points[2 * (VDI_ROUND_BOX_EDGES + 1)];
    Point *box = (Point *)points;

    vdi_rounded_box(PTSIN, xres, xsize, ysize, points);
    if (CONTRL->subcode == 8) {
        set_LN_MASK(vwk);
        if (vwk->line_width == 1)
            polyline(vwk, box, VDI_ROUND_BOX_EDGES + 1, vwk->line_color);
        else
            wideline(vwk, box, VDI_ROUND_BOX_EDGES + 1);
    } else {
        polygon(vwk, box, VDI_ROUND_BOX_EDGES);
    }
}



/*
 * clc_nsteps - calculates the number of line segments ('steps') to draw
 *              for a circle/ellipse, based on the larger of xrad/yrad,
 *              and clamped to a range of MIN_ARC_CT -> MAX_ARC_CT
 */
static int clc_nsteps(void)
{
    int steps;

    if (xrad > yrad)
        steps = xrad;
    else
        steps = yrad;
    steps >>= 2;

    if (steps < MIN_ARC_CT)
        steps = MIN_ARC_CT;
    else if (steps > MAX_ARC_CT)
        steps = MAX_ARC_CT;

    return steps;
}



/*
 * gdp_curve: handles all circle/ellipse GDP functions:
 *  v_arc(), v_pieslice(), v_circle(), v_ellipse(), v_ellarc(), v_ellpie()
 */
static void gdp_curve(Vwk *vwk)
{
    WORD steps;

    xc = PTSIN[0];
    yc = PTSIN[1];

    if (CONTRL->subcode <= 4) {   /* v_arc(), v_pieslice(), v_circle() */
        xrad = (CONTRL->subcode == 4) ? PTSIN[4] : PTSIN[6];
        yrad = mul_div(xrad, xsize, ysize);
    } else {                /* v_ellipse(), v_ellarc(), v_ellpie() */
        xrad = PTSIN[2];
        yrad = PTSIN[3];
    }

    /*
     * Atari TOS handles negative radii more-or-less the same as
     * positive ones; we explicitly treat them the same.
     */
    if (xrad < 0)
        xrad = -xrad;
    if (yrad < 0)
        yrad = -yrad;

    /*
     * we can quit now if clipping excludes the entire curve
     */
    if (vwk->clip) {
        if (((xc + xrad) < vwk->xmn_clip) || ((xc - xrad) > vwk->xmx_clip) ||
            ((yc + yrad) < vwk->ymn_clip) || ((yc - yrad) > vwk->ymx_clip))
            return;
    }

    if ((CONTRL->subcode == 4) || (CONTRL->subcode == 5)) { /* v_circle(), v_ellipse() */
        beg_ang = 0;
        end_ang = TWOPI;
    } else {
        beg_ang = INTIN[0];
        end_ang = INTIN[1];
    }

    del_ang = end_ang - beg_ang;
    if (del_ang < 0)
        del_ang += TWOPI;

    steps = clc_nsteps();

    clc_arc(vwk, steps);
}



/*
 * vdi_v_gdp - Major opcode for graphics device primitives
 */
void vdi_v_gdp(Vwk * vwk)
{
    WORD save_beg, save_end;
    WORD *xy;

    xy = PTSIN;

    switch(CONTRL->subcode) {
    case 1:         /* GDP BAR - converted to alpha 2 RJG 12-1-84 */
        vdi_vr_recfl(vwk);
        if (vwk->fill_per == TRUE) {
            linea_vars.LN_MASK = 0xffff;

            xy[5] = xy[7] = xy[3];
            xy[3] = xy[9] = xy[1];
            xy[4] = xy[2];
            xy[6] = xy[8] = xy[0];

            polyline(vwk, (Point*)PTSIN, 5, vwk->fill_color);
        }
        break;

    case 2:         /* GDP Arc */
    case 3:         /* GDP Pieslice */
    case 4:         /* GDP Circle */
    case 5:         /* GDP Ellipse */
    case 6:         /* GDP Elliptical Arc */
    case 7:         /* GDP Elliptical Pieslice */
        gdp_curve(vwk);
        break;

    case 8:         /* GDP Rounded Box */
        save_beg = vwk->line_beg;
        save_end = vwk->line_end;
        vwk->line_beg = SQUARED;
        vwk->line_end = SQUARED;
        gdp_rbox(vwk);
        vwk->line_beg = save_beg;
        vwk->line_end = save_end;
        break;

    case 9:         /* GDP Rounded Filled Box */
        gdp_rbox(vwk);
        break;

    case 10:         /* GDP Justified Text */
        gdp_justified(vwk);
        break;
#if HAVE_BEZIER
    case 13:         /* GDP Bezier */
        v_bez_control(vwk);     /* check, if we can do bezier curves */
        break;
#endif
    }
}
