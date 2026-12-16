/*
 * gemfslib.c - the file selector
 *
 * Copyright 1999, Caldera Thin Clients, Inc.
 *           2002-2022 The EmuTOS development team
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */
#include "aescontext.h"
#include "emutos.h"
#include "obdefs.h"
#include "aesdefs.h"
#include "gem_rsc.h"
#include "optimize.h"
#include "rectfunc.h"
#include "gemerror.h"
#include "string.h"
#include "intmath.h"
#include "miscutil.h"
#include "asm.h"
#include AES_FSEL_BINDINGS

#define NM_NAMES (F9NAME-F1NAME+1)
#define NAME_OFFSET F1NAME
#define NM_DRIVES (FSLSTDRV-FS1STDRV+1)
#define DRIVE_OFFSET FS1STDRV
#define DRIVE_ROWS   9              /* (3 columns of buttons for the standard 26 drives) */

/*
 *  initialise the file selector
 */
void fs_start(AES_FSEL_PARAM0)
{
#if FSEL_3D
    OBJECT *obj, *tree = rs_trees[FSELECTR];
    TEDINFO *ted;
    WORD i, row;

    /*
     * adjust the positions and/or dimensions of all the objects within
     * FILEAREA (the IBOX that contains the closer, title, scroll bar,
     * and filenames), plus FILEAREA itself
     *
     * at the same time, we set any 3D object bits required
     */
    tree[FCLSBOX].ob_flags |= FL3DACT;
    tree[FCLSBOX].ob_x += ADJ3DSTD;
    tree[FCLSBOX].ob_y += ADJ3DSTD;

    tree[FTITLE].ob_flags |= FL3DBAK;
    tree[FTITLE].ob_x += 2*ADJ3DSTD-1;
    tree[FTITLE].ob_height += 2*ADJ3DSTD;
    /* use pattern 4, just like TOS4 */
    ted = tree[FTITLE].ob_spec.tedinfo;
    ted->te_color = (ted->te_color & 0xff8f) | (IP_4PATT<<4);

    tree[FILEBOX].ob_y += 3*ADJ3DSTD-1;
    tree[FILEBOX].ob_width += ADJ3DSTD;

    tree[SCRLBAR].ob_x += 2*ADJ3DSTD-1;
    tree[SCRLBAR].ob_y += 3*ADJ3DSTD-1;

    tree[FUPAROW].ob_flags |= FL3DACT;
    tree[FUPAROW].ob_x += ADJ3DSTD;
    tree[FUPAROW].ob_y += ADJ3DSTD;
    tree[FUPAROW].ob_width -= 2*ADJ3DSTD;

    tree[FSVSLID].ob_y += 3*ADJ3DSTD;
    tree[FSVSLID].ob_height -= 6*ADJ3DSTD;

    /* use pattern 4, just like TOS4 */
    tree[FSVSLID].ob_spec.index = (tree[FSVSLID].ob_spec.index & 0xffffff8fL) | (IP_4PATT<<4);

    /* we only adjust x/w of FSVELEV here, because y/h are set dynamically */
    tree[FSVELEV].ob_flags |= FL3DACT;
    tree[FSVELEV].ob_x += ADJ3DSTD;
    tree[FSVELEV].ob_width -= 2*ADJ3DSTD;

    tree[FDNAROW].ob_flags |= FL3DACT;
    tree[FDNAROW].ob_x += ADJ3DSTD;
    tree[FDNAROW].ob_y -= ADJ3DSTD;
    tree[FDNAROW].ob_width -= 2*ADJ3DSTD;

    tree[FILEAREA].ob_y -= 6;       /* squeeze things together vertically */
    tree[FILEAREA].ob_width += 2*ADJ3DSTD - 1;
    tree[FILEAREA].ob_height += 3*ADJ3DSTD - 1;

    /*
     * adjust the position of all the drive-letter boxes, plus FSDRIVES
     * (the IBOX that includes them)
     *
     * at the same time we mark them as 3D indicators
     */
    for (i = 0, obj = tree+DRIVE_OFFSET, row = 0; i < NM_DRIVES; i++, obj++, row++)
    {
        if (row >= DRIVE_ROWS)
            row = 0;
        obj->ob_flags |= FL3DIND;
        obj->ob_x += 2*ADJ3DSTD;
        obj->ob_y += 2*ADJ3DSTD + row*(3*ADJ3DSTD-1);
    }

    tree[FSDRIVES].ob_height += 2*ADJ3DSTD + DRIVE_ROWS*(3*ADJ3DSTD-1);
    tree[FSDRIVES].ob_width += 4*ADJ3DSTD;

    /*
     * finally, handle the remaining objects that have ROOT as a parent, plus ROOT
     *
     * FSOK/FSCANCEL must move left to avoid interfering with FSDRIVES in lower resolutions
     */
    tree[FSDIRECT].ob_flags |= FL3DBAK;
    tree[FSSELECT].ob_flags |= FL3DBAK;
    tree[FSDRVTXT].ob_flags |= FL3DBAK;

    tree[FSOK].ob_flags |= FL3DACT;
    tree[FSOK].ob_x = tree[FILEAREA].ob_x;
    tree[FSOK].ob_y += ADJ3DSTD;

    tree[FSCANCEL].ob_flags |= FL3DACT;
    tree[FSCANCEL].ob_x = tree[FILEAREA].ob_x + tree[FILEAREA].ob_width - tree[FSCANCEL].ob_width;
    tree[FSCANCEL].ob_y = tree[FSOK].ob_y;

    tree[ROOT].ob_flags |= FL3DBAK;
    tree[ROOT].ob_height += 2*ADJ3DSTD;

    ob_center(tree, &gl_rfs);
#else
    OBJECT *tree = rs_trees[FSELECTR];
    WORD diff;

    ob_center(tree, &gl_rfs);

    /*
     * for cosmetic reasons, we make the vertical slider width equal to
     * the standard box width in the current resolution.  since the FTITLE
     * object overhangs the vertical slider, we must adjust its width too.
     */
    diff = tree[SCRLBAR].ob_width - gl_wbox;
    tree[FTITLE].ob_width -= diff;
    tree[SCRLBAR].ob_width = gl_wbox;
    tree[FUPAROW].ob_width = gl_wbox;
    tree[FDNAROW].ob_width = gl_wbox;
    tree[FSVSLID].ob_width = gl_wbox;
    tree[FSVELEV].ob_width = gl_wbox;
#endif
}
