/*
 * vdi_text.c - uses text_blt to move data from a font table to screen
 *
 * Copyright 1982 by Digital Research Inc.  All rights reserved.
 * Copyright 1999 by Caldera, Inc. and Authors:
 * Copyright 2002-2025 The EmuTOS development team
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

#include "emutos.h"
#include "vdi_font_scale.h"
#include "vdi_text_geometry.h"
#include "asm.h"
#include "endian.h"
#include "intmath.h"
#include "string.h"
#include "aesext.h"
#include "vdi_defs.h"
#include "vdi_backend.h"
#include "vdistub.h"
#include "lineavars.h"
#include "biosext.h"
#include "has.h"
#include "vdi_textblit.h"


extern WORD deftxbuf[];         /* Default text scratch buffer */
extern const WORD scrtsiz;      /* Default offset to large text buffer */


/* Prototypes for this module */
static void make_header(Vwk * vwk);
static UWORD clc_dda(Vwk * vwk, UWORD act, UWORD req);
static UWORD act_siz(Vwk * vwk, UWORD top);

/*
 * calculates height of text string
 */
static WORD calc_height(Vwk *vwk)
{
    const Fonthead *fnt_ptr = vwk->cur_font;
    WORD height;

    height = fnt_ptr->top + fnt_ptr->bottom + 1;    /* handles scaled fonts */

    if (vwk->style & F_OUTLINE)
        height += OUTLINE_THICKNESS * 2;    /* outlining adds 1 pixel all around */

    return height;
}

/*
 * whether a font's bold characters stay in their cells (are no wider than
 * plain ones): those of a monospaced font, and of every size and page of a
 * fixed-pitch scalable face
 */
static BOOL bold_in_cell(const Fonthead *fnt_ptr)
{
    return (fnt_ptr->flags & F_MONOSPACE) != 0;
}

/*
 * calculates width of text string, in a font of the workstation's: what
 * its characters add up to, unscaled
 */
static WORD raw_width(const Fonthead *fnt_ptr, WORD cnt, const WORD *str)
{
    WORD table_start = fnt_ptr->first_ade;
    WORD i, chr, width;

    if (fnt_ptr->flags & F_MONOSPACE)
    {
        width = cnt * (fnt_ptr->off_table[1]-fnt_ptr->off_table[0]);
    }
    else
    {
        for (i = 0, width = 0; i < cnt; i++) {
            chr = *str++ - table_start;
            width += fnt_ptr->off_table[chr + 1] - fnt_ptr->off_table[chr];
        }
    }

    return width;
}

/* the width of 'cnt' characters 'width' wide in the font, as scaled and styled */
static WORD styled_width(Vwk *vwk, const Fonthead *fnt_ptr, WORD cnt, WORD width)
{
    if (vwk->scaled) {
        if (vwk->dda_inc == 0xFFFF)
            width *= 2;
        else
            width = act_siz(vwk, width);
    }

    if ((vwk->style & F_THICKEN) && !bold_in_cell(fnt_ptr))
        width += cnt * fnt_ptr->thicken;

    if (vwk->style & F_SKEW)
        width += fnt_ptr->left_offset + fnt_ptr->right_offset;

    if (vwk->style & F_OUTLINE)
        width += cnt * OUTLINE_THICKNESS * 2;   /* outlining adds 1 pixel all around */

    return width;
}

static WORD calc_width(Vwk *vwk, const Fonthead *fnt_ptr, WORD cnt, const WORD *str)
{
    return styled_width(vwk, fnt_ptr, cnt, raw_width(fnt_ptr, cnt, str));
}

#if CONF_WITH_VDI_TEXT_SPEEDUP
/*
 * returns TRUE if we can use a direct screen blit
 *
 * the following must all be true:
 *  there are no effects
 *  there is no rotation
 *  the output is left-aligned
 *  the output is not justified
 *  the characters are byte-aligned
 *  the font is monospace with a cell width of 8
 *  the font contains glyphs for all 256 characters
 *  the entire text string will not be clipped
 */
static BOOL ok_for_direct_blit(Vwk *vwk, const Fonthead *fnt_ptr, WORD width, JUSTINFO *justified)
{
    WORD xmin, xmax, ymin, ymax;

#if CONF_WITH_VDI_BACKEND_TRUECOLOR
    /* The direct path below writes planar screen bytes, not packed pixels. */
    if (vdi_truecolor_screen())
        return FALSE;
#endif

    if (vwk->style | vwk->chup | vwk->h_align)
        return FALSE;

    if (justified)
        return FALSE;

#if CONF_WITH_VDI_16BIT
    if (TRUECOLOR_MODE)     /* always byte-aligned */
    {
    }
    else
#endif
    {
        if (linea_vars.DESTX & 0x0007)
            return FALSE;
    }

    /* every character 8 pixels wide (MONO alone says only how bold is) */
    if (!(fnt_ptr->flags & F_MONOSPACE) || (fnt_ptr->max_cell_width != 8))
        return FALSE;

    if ((fnt_ptr->first_ade != 0) || (fnt_ptr->last_ade != 255))
        return FALSE;

    if (vwk->clip)
    {
        xmin = vwk->xmn_clip;
        ymin = vwk->ymn_clip;
        xmax = vwk->xmx_clip;
        ymax = vwk->ymx_clip;
    }
    else
    {
        xmin = 0;       /* must not exceed screen limits */
        ymin = 0;
        xmax = xres;
        ymax = yres;
    }

    /* check that string falls entirely within clip area */
    if ((linea_vars.DESTX < xmin) || (linea_vars.DESTX+width > xmax))
        return FALSE;
    if ((linea_vars.DESTY < ymin) || (linea_vars.DESTY+linea_vars.DELY > ymax))
        return FALSE;

    return TRUE;
}
#endif

#if CONF_WITH_BLITTER
/*
 * check if the blitter can output the characters of the string the quick
 * way, see blitter_text_string(): plain text, or bold text with
 * CONF_WITH_VDI_TEXT_EFFECTS_SPEEDUP (light and underline are all right,
 * and so is justification), on a bitplane screen
 */
static BOOL ok_for_blitter_string(Vwk *vwk)
{
    if (!blitter_is_enabled)
        return FALSE;

    if (vdi_screen_is_truecolor() || TRUECOLOR_MODE)
        return FALSE;

#if CONF_WITH_VDI_TEXT_EFFECTS_SPEEDUP
    if (vwk->style & (F_SKEW | F_OUTLINE))
#else
    if (vwk->style & (F_THICKEN | F_SKEW | F_OUTLINE))
#endif
        return FALSE;

    if (vwk->chup || vwk->scaled)
        return FALSE;

    if (vwk->cur_font->flags & F_HORZ_OFF)
        return FALSE;

    return TRUE;
}
#endif

/*
 * set up text_blt() to output a character: where its image is in the font
 * form, and how big; returns its index in the font (which is not that of
 * the character if it is out of range for the font, a '?' being output)
 */
static inline WORD load_char(const Fonthead *fnt_ptr, WORD ch)
{
    WORD temp = ch;

    /* If the character is out of range for this font make it a ? */
    if ((temp < fnt_ptr->first_ade) || (temp > fnt_ptr->last_ade))
        temp = '?';
    temp -= fnt_ptr->first_ade;

    linea_vars.SOURCEX = fnt_ptr->off_table[temp];
    linea_vars.DELX = fnt_ptr->off_table[temp + 1] - linea_vars.SOURCEX;

    linea_vars.SOURCEY = 0;
    linea_vars.DELY = fnt_ptr->form_height;

    return temp;
}

/*
 * the furthest to the right the destination can get with a string of 'count'
 * characters, whatever they are: a character is at most max_cell_width wide
 * and gets adv_extra from its style, and each one that follows is moved on by
 * the spacing of the justification
 */
static LONG run_reach(const Fonthead *fnt_ptr, WORD count, WORD adv_extra,
                      const JUSTINFO *justified)
{
    LONG step = (LONG)fnt_ptr->max_cell_width + adv_extra;

    if (justified)
        step += (LONG)justified->charx + justified->rmcharx
              + justified->wordx + justified->rmwordx;
    if (step > 0x7fffL)
        return 0x7fffffffL;
    return (LONG)linea_vars.DESTX + (LONG)count * (WORD)step;
}

/*
 * move the destination for the justification after a character: the spacing
 * between characters, and between words (after a blank)
 */
static inline void justify_step(JUSTINFO *justified, WORD ch)
{
    linea_vars.DESTX += justified->charx;
    linea_vars.DESTY += justified->chary;
    if (justified->rmchar) {
        linea_vars.DESTX += justified->rmcharx;
        linea_vars.DESTY += justified->rmchary;
        justified->rmchar--;
    }
    if (ch == ' ') {
        linea_vars.DESTX += justified->wordx;
        linea_vars.DESTY += justified->wordy;
        if (justified->rmword) {
            linea_vars.DESTX += justified->rmwordx;
            linea_vars.DESTY += justified->rmwordy;
            justified->rmword--;
        }
    }
}


/*
 * output specified text string, in one of the workstation's fonts
 *
 * 'width' is the pre-calculated width of the text on the screen;
 * if negative, it has not yet been calculated.  'align' is the width
 * the alignment is made for, unless ALIGN_UNSET: the whole string's (which
 * a negative track offset can make negative), of
 * which this is the first run of characters in one font.  With 'cont',
 * this run follows one already output, where that one left off: it is
 * not aligned.  With 'more', another run follows this one, from where
 * it leaves off.  The underline of runs is drawn once, by the last, from
 * where the first started (kept in 'ul_start').
 */
#define ALIGN_UNSET ((WORD)0x8000)     /* output_run(): align for the run's own width */

static void output_run(Vwk *vwk, const Fonthead *fnt_ptr, WORD count, WORD *str,
                       WORD width, WORD align, JUSTINFO *justified, BOOL cont, BOOL more,
                       Point *ul_start)
{
    WORD i, j;
    WORD startx, starty;
    WORD xfact, yfact;
    WORD tx1, tx2, ty1, ty2;
    WORD delh, delv;
    WORD d1, d2;
    WORD outline, underline;

    WORD temp;
    BOOL done, skip_clipped, line_out, run_mode;
    WORD adv_extra, clip_extra, xmn, xmx, xlim;
    Point * point;
#if CONF_WITH_BLITTER
    WORD (*blitter_string)(const Fonthead *, WORD, const WORD *, JUSTINFO *);
#endif

    if (count <= 0)     /* quick out for unlikely occurrence */
        return;

    if (width < 0)      /* called from vdi_v_gtext() */
        width = calc_width(vwk, fnt_ptr, count, str);
    if (align == ALIGN_UNSET)
        align = width;

    /* some data copying for the assembler part */
    linea_vars.DDAINC = vwk->dda_inc;
    linea_vars.SCALDIR = vwk->t_sclsts;
    linea_vars.SCALE = vwk->scaled;
    linea_vars.MONO = bold_in_cell(fnt_ptr);   /* bold stays in the cell */
    linea_vars.WRT_MODE = vwk->wrt_mode;

    linea_vars.CLIP = vwk->clip;
    linea_vars.XMINCL = vwk->xmn_clip;
    linea_vars.YMINCL = vwk->ymn_clip;
    linea_vars.XMAXCL = vwk->xmx_clip;
    linea_vars.YMAXCL = vwk->ymx_clip;
    linea_vars.STYLE = vwk->style;
    linea_vars.CHUP = vwk->chup;
    linea_vars.SCRPT2 = vwk->scrpt2;
    linea_vars.SCRTCHP = vwk->scrtchp;

    if (vwk->style & F_THICKEN)
        linea_vars.WEIGHT = fnt_ptr->thicken;

    if (vwk->style & F_LIGHT)
        linea_vars.LITEMASK = fnt_ptr->lighten;

    if (vwk->style & F_SKEW) {
        d1 = fnt_ptr->left_offset;  /* used in vertical alignment calcs */
        d2 = fnt_ptr->right_offset;
        linea_vars.SKEWMASK = fnt_ptr->skew;
    } else {
        d1 = 0;
        d2 = 0;
    }
    linea_vars.LOFF = d1;
    linea_vars.ROFF = d2;

    linea_vars.FBASE = fnt_ptr->dat_table;
    linea_vars.FWIDTH = fnt_ptr->form_width;

    /*
     * in Atari TOS, outlined text starts 1 pixel earlier than
     * non-outlined, so we set 'outline' to handle that.
     * this also affects horizontal alignment calculations.
     */
    outline = (vwk->style & F_OUTLINE) ? OUTLINE_THICKNESS : 0;

    switch(vwk->h_align) {
    default:                /* normally case 0: left justified */
        delh = 0;
        break;
    case 1:
        delh = align / 2 - outline;
        break;
    case 2:
        delh = align - (outline * 2);
        break;
    }

    switch(vwk->v_align) {
    default:                /* normally case 0: baseline */
        delv = fnt_ptr->top;
        delh += d1;
        break;
    case 1:
        delv = fnt_ptr->top - fnt_ptr->half;
        delh += divs(muls(fnt_ptr->half, d2), fnt_ptr->top);
        break;
    case 2:
        delv = fnt_ptr->top - fnt_ptr->ascent;
        delh += divs(muls(fnt_ptr->ascent, d2), fnt_ptr->top);
        break;
    case 3:
        delv = fnt_ptr->top + fnt_ptr->bottom;
        break;
    case 4:
        delv = fnt_ptr->top + fnt_ptr->descent;
        delh += divs(muls(fnt_ptr->descent, d1), fnt_ptr->bottom);
        break;
    case 5:
        delv = 0;
        delh += d1 + d2;
        break;
    }

    /*
     * like Atari TOS, we try to ensure that any underline will fall within
     * the character cell.  if we have sufficient room (e.g. in an 8x16 font),
     * we drop the underline to the bottom line; otherwise it sits on the
     * descent line.  in the latter case, if the font has been doubled, the
     * underline will be thick, and we need to raise it.
     */
    if (fnt_ptr->bottom > fnt_ptr->ul_size)             /* normal for 8x16 font */
        underline = 1;
    else if (vwk->scaled && (vwk->dda_inc == 0xffff))   /* doubling size exactly? */
        underline = -1;
    else
        underline = 0;
    underline += fnt_ptr->ul_size;

    point = (Point*)PTSIN;
    switch(vwk->chup) {
    default:                /* normally case 0: no rotation */
        if (!cont) {
            linea_vars.DESTX = point->x - delh - outline;
            linea_vars.DESTY = point->y - delv - outline;
        }
        startx = linea_vars.DESTX;
        starty = linea_vars.DESTY + fnt_ptr->top + underline;
        xfact = 0;
        yfact = 1;
        break;
    case 900:
        if (!cont) {
            linea_vars.DESTX = point->x - delv - outline;
            linea_vars.DESTY = point->y + delh + outline + 1;
        }
        startx = linea_vars.DESTX + fnt_ptr->top + underline;
        starty = linea_vars.DESTY;
        xfact = 1;
        yfact = 0;
        break;
    case 1800:
        if (!cont) {
            linea_vars.DESTX = point->x + delh + outline + 1;
            linea_vars.DESTY = point->y - ((fnt_ptr->top + fnt_ptr->bottom) - delv) - outline;
        }
        startx = linea_vars.DESTX;
        starty = linea_vars.DESTY + fnt_ptr->bottom - underline;
        xfact = 0;
        yfact = -1;
        break;
    case 2700:
        if (!cont) {
            linea_vars.DESTX = point->x - ((fnt_ptr->top + fnt_ptr->bottom) - delv) - outline;
            linea_vars.DESTY = point->y - delh - outline;
        }
        startx = linea_vars.DESTX + fnt_ptr->bottom - underline;
        starty = linea_vars.DESTY;
        xfact = -1;
        yfact = 0;
        break;
    }

    linea_vars.TEXTFG = vwk->text_color;
    linea_vars.DELY = fnt_ptr->form_height;

#if CONF_WITH_VDI_TEXT_SPEEDUP
    /*
     * call special direct screen blit routine if applicable
     */
    if (ok_for_direct_blit(vwk, fnt_ptr, width, justified))
    {
        direct_screen_blit(count, str);
        linea_vars.DESTX += width;      /* where a run that follows starts */
        return;
    }
#endif

    if (!cont)
        linea_vars.XDDA = 32767;   /* init the horizontal dda (a run goes on with it) */

#if CONF_WITH_BLITTER
    /* the blitter's way of outputting several characters at once, if any */
    blitter_string = NULL;
    if (ok_for_blitter_string(vwk))
#if CONF_WITH_VDI_TEXT_EFFECTS_SPEEDUP
        blitter_string = (vwk->style & F_THICKEN) ? blitter_bold_string : blitter_text_string;
#else
        blitter_string = blitter_text_string;
#endif
#endif

    /*
     * Characters that are wholly outside the clip window are not handed to
     * text_blt() (nor to the blitter's string path, whose set-up would be
     * made for nothing): that costs a good deal to find out there, and of
     * the characters of a line of text, those that stick out of a window or
     * are on a line that is not in it can be most of them.
     *
     * This is only done for text that is neither rotated nor scaled, whose
     * lines are not moved up or down by justification, with the test
     * check_clip() makes in vdi_textblit.c on the width and height that
     * text_blt() gives it, and the move of the destination it makes when it
     * finds there is nothing to draw.  Not asking is always all right, as
     * text_blt() then makes the same test itself: so no character is
     * skipped that is not outside, but some outside ones may go to it.
     *
     * clip_extra and adv_extra are what the style adds to the width of a
     * character for the test and for the move; the left edge is tested
     * against xlim, which has clip_extra taken off it.
     */
    adv_extra = clip_extra = xmn = xmx = xlim = 0;
    line_out = run_mode = FALSE;
    skip_clipped = vwk->clip && !vwk->chup && !vwk->scaled;
    if (skip_clipped && justified
     && (justified->chary || justified->rmchary
      || justified->wordy || justified->rmwordy))
        skip_clipped = FALSE;
    if (skip_clipped)
    {
        WORD y = linea_vars.DESTY;
        WORD clip_dely = fnt_ptr->form_height;

        adv_extra = 0;
        if ((vwk->style & F_THICKEN) && !bold_in_cell(fnt_ptr))
            adv_extra += fnt_ptr->thicken;
        clip_extra = adv_extra;
        if (vwk->style & F_SKEW)
            clip_extra += linea_vars.LOFF + linea_vars.ROFF;
        if (vwk->style & F_OUTLINE)
        {
            adv_extra += OUTLINE_THICKNESS * 2;
            clip_extra += OUTLINE_THICKNESS * 2;
            clip_dely += OUTLINE_THICKNESS * 2;
        }
        xmn = vwk->xmn_clip;
        xmx = vwk->xmx_clip;
        xlim = xmn - clip_extra;

        /* the line is the same for all the characters: in or out? */
        line_out = (y < vwk->ymn_clip && y + clip_dely <= vwk->ymn_clip)
                || y > vwk->ymx_clip;

        /*
         * a string that lies inside the window needs no test at all (width
         * is what the characters add up to, if the font has no offsets
         * that move them)
         */
        if (!line_out && !justified && !(fnt_ptr->flags & F_HORZ_OFF)
         && linea_vars.DESTX >= xmn
         && linea_vars.DESTX + width + clip_extra <= xmx
         && y >= vwk->ymn_clip)
            skip_clipped = FALSE;
        else if (!(fnt_ptr->flags & F_HORZ_OFF)
              && (!justified
               || (justified->charx >= 0 && justified->rmcharx >= 0
                && justified->wordx >= 0 && justified->rmwordx >= 0))
              && run_reach(fnt_ptr, count, adv_extra, justified) < 32767L)
        {
            /*
             * if the characters go from left to right, one after the other (no
             * justification that can move them back, no offsets of their own,
             * and so far to the right that the position of a character
             * cannot wrap round: DESTX is a signed 16 bit number),
             * those that are wholly left of the window are a run at the start
             * and those wholly right of it are a run at the end: the first
             * character that is right of the window ends the string, as the
             * underline is cut by the window all the same wherever it ends, and
             * a line that is not in the window needs no loop at all (nor, then,
             * the underline, if its rows are not in it either)
             */
            run_mode = TRUE;
            if (line_out)
            {
                WORD ul_top = starty;

                if (!(vwk->style & F_UNDER)
                 || ul_top + fnt_ptr->ul_size <= vwk->ymn_clip
                 || ul_top > vwk->ymx_clip)
                    return;
            }
        }
    }

    j = 0;
    if (run_mode)
    {
        /* the characters wholly left of the window (or all, if the line is out) */
        while (j < count)
        {
            WORD x = linea_vars.DESTX;

            load_char(fnt_ptr, str[j]);
            if (!line_out && !(x < xmn && x + linea_vars.DELX <= xlim))
                break;
            linea_vars.DESTX = x + linea_vars.DELX + adv_extra;
            if (justified)
                justify_step(justified, str[j]);
            j++;
        }
    }

    for (; j < count; j++) {

        temp = load_char(fnt_ptr, str[j]);

        done = FALSE;
        if (skip_clipped)
        {
            if (run_mode)
            {
                if (linea_vars.DESTX > xmx)
                {
                    /*
                     * the rest is right of the window: not drawn, but if
                     * another run follows (which kerning or a track
                     * offset can bring back left), the destination moved
                     * over it all the same, as that one starts there
                     */
                    for (; more && j < count; j++)
                    {
                        load_char(fnt_ptr, str[j]);
                        linea_vars.DESTX += linea_vars.DELX + adv_extra;
                        if (justified)
                            justify_step(justified, str[j]);
                    }
                    break;
                }
            }
            else
            {
                WORD x = linea_vars.DESTX;

                done = line_out || x > xmx
                    || (x < xmn && x + linea_vars.DELX <= xlim);
                if (done)
                    linea_vars.DESTX += linea_vars.DELX + adv_extra;
            }
        }

        if (!done)
        {
#if CONF_WITH_BLITTER
            /* the characters that are plain or bold and not clipped, all at once */
            if (blitter_string)
            {
                WORD n = blitter_string(fnt_ptr, count - j, str + j, justified);

                if (n > 0)
                {
                    j += n;
                    if (j >= count)
                        break;
                    temp = load_char(fnt_ptr, str[j]);
                }
            }
#endif
            text_blt();
        }

        if (justified)
            justify_step(justified, str[j]);
        /* end if justified */
        if (fnt_ptr->flags & F_HORZ_OFF)
            linea_vars.DESTX += fnt_ptr->hor_table[temp];

    }                   /* for j */

    if (ul_start)
    {
        if (!cont)
        {
            ul_start->x = startx;
            ul_start->y = starty;
        }
        else
        {
            startx = ul_start->x;
            starty = ul_start->y;
        }
    }

    if ((vwk->style & F_UNDER) && !more) {
        Line * line = (Line*)PTSIN;
        line->x1 = startx;
        line->y1 = starty;

        if (vwk->chup % 1800 == 0) {
            line->x2 = linea_vars.DESTX;
            line->y2 = line->y1;
        } else {
            line->x2 = line->x1;
            line->y2 = linea_vars.DESTY;
        }

        if (vwk->style & F_LIGHT)
            linea_vars.LN_MASK = fnt_ptr->lighten;
        else
            linea_vars.LN_MASK = 0xffff;

        count = fnt_ptr->ul_size;
        for (i = 0; i < count; i++) {
            if (vwk->clip) {
                tx1 = line->x1;
                tx2 = line->x2;
                ty1 = line->y1;
                ty2 = line->y2;

                if (clip_line(vwk, line))
                    abline(line, vwk->wrt_mode, vwk->text_color);

                line->x1 = tx1;
                line->x2 = tx2;
                line->y1 = ty1;
                line->y2 = ty2;
            } else
                abline(line, vwk->wrt_mode, vwk->text_color);

            line->x1 += xfact;
            line->x2 += xfact;
            line->y1 += yfact;
            line->y2 += yfact;

            rorw1(linea_vars.LN_MASK);
        }
    }
}


/* the width of a string in the current font, in the character map */
WORD vdi_text_width(Vwk *vwk, WORD count, const WORD *str)
{

    return calc_width(vwk, vwk->cur_font, count, str);
}


/*
 * output a text string, in the workstation's character map
 *
 * 'width' is as for output_run(): the width it is aligned for, if not
 * negative
 */
static void output_text_pass(Vwk *vwk, WORD count, WORD *str, WORD width, JUSTINFO *justified)
{

    output_run(vwk, vwk->cur_font, count, str, width, ALIGN_UNSET, justified, FALSE, FALSE, NULL);
}

/*
 * output a text string, in the workstation's character map: the characters,
 * and in a scalable font, once they are all there, the ink of them that
 * leaves their cells, drawn from the same point and with the same spacing
 * (see draw_overhang())
 */
static void output_text(Vwk *vwk, WORD count, WORD *str, WORD width, JUSTINFO *justified)
{
    output_text_pass(vwk, count, str, width, justified);
}

void vdi_v_gtext(Vwk * vwk)
{
    output_text(vwk, CONTRL->nintin, INTIN, -1, NULL);
}


#if CONF_WITH_GDOS
/*
 * trnsfont - converts a font to standard form
 *
 * The routine just does byte swapping.
 *
 * input:
 *     FWIDTH = width of font data in bytes.
 *     DELY   = number of scan lines in font.
 *     FBASE  = starting address of the font data.
 */
static void trnsfont(void)
{
    WORD cnt, i;
    UWORD *addr;

    cnt = (linea_vars.FWIDTH * linea_vars.DELY) / sizeof(*addr);
    for (i = 0, addr = (UWORD *)linea_vars.FBASE; i < cnt; i++, addr++)
        *addr = bswap16(*addr);
}
#endif

void text_init2(Vwk * vwk)
{
    vwk->cur_font = linea_vars.def_font;
    vwk->loaded_fonts = NULL;
    vwk->scrpt2 = scrtsiz;
    vwk->scrtchp = deftxbuf;
    vwk->num_fonts = linea_vars.font_count;

    vwk->style = 0;        /* reset special effects */
    vwk->scaled = FALSE;
    vwk->h_align = 0;
    vwk->v_align = 0;
    vwk->chup = 0;
    vwk->pts_mode = FALSE;

    linea_vars.font_ring[2] = vwk->loaded_fonts;
    linea_vars.DEV_TAB[10] = vwk->num_fonts;
}

void text_init(void)
{
    WORD i, j;
    WORD id_save, cell_height;
    const Fonthead *fnt_ptr, **chain_ptr;

    linea_vars.SIZ_TAB[0] = 32767;         /* minimal char width */
    linea_vars.SIZ_TAB[1] = 32767;         /* minimal char height */
    linea_vars.SIZ_TAB[2] = 0;             /* maximal char width */
    linea_vars.SIZ_TAB[3] = 0;             /* maximal char height */

    /* Initialize the font ring. */
    linea_vars.font_ring[0] = &fon6x6;
    linea_vars.font_ring[1] = &fon8x8;
    linea_vars.font_ring[2] = NULL;
    linea_vars.font_ring[3] = NULL;

    id_save = fon6x6.font_id;

    linea_vars.def_font = NULL;
    cell_height = (linea_vars.V_REZ_VT >= 400) ? 16 : 8;   /* to select among default fonts */

    chain_ptr = linea_vars.font_ring;
    i = 0;
    j = 0;
    while ((fnt_ptr = *chain_ptr++)) {
        do {
            if (fnt_ptr->flags & F_DEFAULT) {   /* If default, save font pointer */
                if (!linea_vars.def_font)                  /* ... for sure if we don't have one yet */
                    linea_vars.def_font = fnt_ptr;
                else if (linea_vars.def_font->form_height != cell_height)
                    linea_vars.def_font = fnt_ptr;         /* ... also if previously-saved has wrong height */
            }

            if (fnt_ptr->font_id != id_save) {  /* If new font count */
                j++;
                id_save = fnt_ptr->font_id;
            }

            if (fnt_ptr->font_id == 1) {        /* Update SIZ_TAB if system font */
                if (linea_vars.SIZ_TAB[0] > fnt_ptr->max_char_width)
                    linea_vars.SIZ_TAB[0] = fnt_ptr->max_char_width;

                if (linea_vars.SIZ_TAB[1] > fnt_ptr->top)
                    linea_vars.SIZ_TAB[1] = fnt_ptr->top;

                if (linea_vars.SIZ_TAB[2] < fnt_ptr->max_char_width)
                    linea_vars.SIZ_TAB[2] = fnt_ptr->max_char_width;

                if (linea_vars.SIZ_TAB[3] < fnt_ptr->top)
                    linea_vars.SIZ_TAB[3] = fnt_ptr->top;
                i++;            /* Increment count of heights */
            }
            /* end if system font */

#if CONF_WITH_GDOS
            /*
             * all builtin fonts have standard format, so this test is
             * only useful when we are supporting loaded fonts
             */
            if (!(fnt_ptr->flags & F_STDFORM)) {
                linea_vars.FBASE = fnt_ptr->dat_table;
                linea_vars.FWIDTH = fnt_ptr->form_width;
                linea_vars.DELY = fnt_ptr->form_height;
                trnsfont();
            }
#endif
        } while ((fnt_ptr = fnt_ptr->next_font));
    }
    linea_vars.DEV_TAB[5] = i;                     /* number of sizes */
    linea_vars.font_count = linea_vars.DEV_TAB[10] = ++j;     /* number of faces */
}

/*
 * set up width/height values returned by vst_height()/vst_point()
 */
static void setup_width_height(const Fonthead *font)
{
    WORD *p;
    UWORD top;

    p = PTSOUT;
    *p++ = font->max_char_width;
    *p++ = top = font->top;
    *p++ = font->max_cell_width;
    *p = top + font->bottom + 1;
    flip_y = 1;
}

/* the height of the current font: vst_height(), and vst_font() keeping it */
static void text_height(Vwk * vwk)
{
    const Fonthead **chain_ptr;
    const Fonthead *test_font, *single_font;
    WORD font_id;
    UWORD test_height;
    BOOL found;

    font_id = vwk->cur_font->font_id;
    vwk->pts_mode = FALSE;


    /* Find the smallest font in the requested face */
    chain_ptr = linea_vars.font_ring;

    found = FALSE;
    while (!found && (test_font = *chain_ptr++)) {
        do {
            if (test_font->font_id == font_id)
                found = TRUE;
        } while (!found && (test_font = test_font->next_font));
    }

    single_font = test_font;
    test_height = PTSIN[1];

    /* Traverse the chains and find the font closest to the size requested. */
    do {
        while ((test_font->top <= test_height)
               && (test_font->font_id == font_id)) {
            single_font = test_font;
            if (!(test_font = test_font->next_font))
                break;
        }
    } while ((test_font = *chain_ptr++));

    /* Set up environment for this font in the non-scaled case */
    vwk->cur_font = single_font;
    vwk->scaled = FALSE;

    if (single_font->top != test_height) {
        vwk->dda_inc = clc_dda(vwk, single_font->top, test_height);
        make_header(vwk);
        single_font = vwk->cur_font;
    }

    setup_width_height(single_font);    /* set up return values */
}


/*
 * act_siz - Actual sizer routine
 *
 * entry:
 *   top     - size to scale (DELY etc)
 *
 * used variables:
 *   vwk->dda_inc (UWORD) - DDA increment passed externally
 *   vwk->t_sclsts (WORD) - 0 if scale down, 1 if enlarge
 *
 * exit:
 *   actual size
 */
static UWORD act_siz(Vwk * vwk, UWORD top)
{
    return vdi_font_scaled_size(top, vwk->dda_inc, vwk->t_sclsts);
}


static void make_header(Vwk * vwk)
{
    const Fonthead *source_font;
    Fonthead *dest_font;

    source_font = vwk->cur_font;
    dest_font = &vwk->scratch_head;

    dest_font->font_id = source_font->font_id;
    dest_font->point = source_font->point * 2;

    memcpy(dest_font->name, source_font->name, FONT_NAME_LEN);

    dest_font->first_ade = source_font->first_ade;
    dest_font->last_ade = source_font->last_ade;

    if (vwk->dda_inc == 0xFFFF) {
        dest_font->top = source_font->top * 2 + 1;
        dest_font->ascent = source_font->ascent * 2 + 1;
        dest_font->half = source_font->half * 2 + 1;
    } else {
        dest_font->top = act_siz(vwk, source_font->top);
        dest_font->ascent = act_siz(vwk, source_font->ascent);
        dest_font->half = act_siz(vwk, source_font->half);
    }
    dest_font->descent = act_siz(vwk, source_font->descent);
    dest_font->bottom = act_siz(vwk, source_font->bottom);
    dest_font->max_char_width = act_siz(vwk, source_font->max_char_width);
    dest_font->max_cell_width = act_siz(vwk, source_font->max_cell_width);
    dest_font->left_offset = act_siz(vwk, source_font->left_offset);
    dest_font->right_offset = act_siz(vwk, source_font->right_offset);
    dest_font->thicken = act_siz(vwk, source_font->thicken);
    dest_font->ul_size = act_siz(vwk, source_font->ul_size);

    dest_font->lighten = source_font->lighten;
    dest_font->skew = source_font->skew;
    dest_font->flags = source_font->flags;

    dest_font->hor_table = source_font->hor_table;
    dest_font->off_table = source_font->off_table;
    dest_font->dat_table = source_font->dat_table;

    dest_font->form_width = source_font->form_width;
    dest_font->form_height = source_font->form_height;

    vwk->scaled = TRUE;
    vwk->cur_font = dest_font;
}


/* the size of the current font: vst_point(), and vst_font() keeping it */
static void text_point(Vwk * vwk)
{
    WORD font_id;
    const Fonthead **chain_ptr, *double_font;
    const Fonthead *test_font, *single_font;
    WORD test_height, h;
    BOOL found;

    font_id = vwk->cur_font->font_id;
    vwk->pts_mode = TRUE;


    /* Find the smallest font in the requested face */
    chain_ptr = linea_vars.font_ring;
    found = FALSE;
    while (!found && (test_font = *chain_ptr++)) {
        do {
            if (test_font->font_id == font_id)
                found = TRUE;
        } while (!found && (test_font = test_font->next_font));
    }

    double_font = single_font = test_font;
    test_height = INTIN[0];

    /* Traverse the chains and find the font closest to the size requested */
    /* and closest to half the size requested.                 */
    do {
        while (((h = test_font->point) <= test_height)
               && (test_font->font_id == font_id)) {
            single_font = test_font;
            if (h * 2 <= test_height)
                double_font = test_font;

            if (!(test_font = test_font->next_font))
                break;
        }
    } while ((test_font = *chain_ptr++));

    /* Set up environment for this font in the non-scaled case */
    vwk->cur_font = single_font;
    vwk->scaled = FALSE;

    if (single_font->point != test_height) {
        h = double_font->point * 2;

        if ((h > single_font->point) && (h <= test_height)) {
            vwk->dda_inc = 0xFFFF;
            vwk->t_sclsts = 1;
            vwk->cur_font = double_font;
            make_header(vwk);
            single_font = vwk->cur_font;
        }
    }

    setup_width_height(single_font);    /* set up return values */

    /* also return point size actually set */
    INTOUT[0] = single_font->point;
}


/*
 * vst_height() and vst_point(): a scalable font's width follows its height
 * again (vst_setsize() and vst_width() set it apart)
 */
void vdi_vst_height(Vwk * vwk)
{
    text_height(vwk);
}

void vdi_vst_point(Vwk * vwk)
{
    text_point(vwk);
}


void vdi_vst_effects(Vwk * vwk)
{
    INTOUT[0] = vwk->style = INTIN[0] & linea_vars.INQ_TAB[2];
}


void vdi_vst_alignment(Vwk * vwk)
{
    WORD a, *int_out, *int_in;

    int_in = INTIN;
    int_out = INTOUT;
    a = *int_in++;
    if (a < 0 || a > 2)
        a = 0;
    vwk->h_align = *int_out++ = a;

    a = *int_in;
    if (a < 0 || a > 5)
        a = 0;
    vwk->v_align = *int_out = a;
}


/*
 * the following implementation mimics TOS3/TOS4 behaviour
 *
 * the rotation angle in tenths of a degree may be supplied as any
 * positive or negative WORD value, but it is first normalised to
 * a value between 0 & 3599 by adding or subtracting multiples of
 * 3600, and then rounded to the nearest multiple of 900 between
 * 0 and 3600 inclusive before storing.
 *
 * trivia: a value of 3600 is handled by other VDI code in the same
 * way as a value of 0, but if you really want to store a value of
 * 3600 rather than 0, you can pass a value between 3150 and 3599
 * inclusive ...
 *
 * TOS1 difference: TOS1 does not normalise before rounding, so
 * stored values range from -32400 to +32400; values outside the
 * range of 0 to 3600 inclusive cause vqt_extent() to not return
 * values ...
 */
void vdi_vst_rotation(Vwk * vwk)
{
    INTOUT[0] = vwk->chup = vdi_text_angle(INTIN[0]);
}


void vdi_vst_font(Vwk * vwk)
{
    WORD *old_intin, point, *old_ptsout, dummy[4], *old_ptsin;
    WORD face;
    const Fonthead *test_font, **chain_ptr;
    BOOL found;

    test_font = vwk->cur_font;
    point = test_font->point;
    dummy[1] = test_font->top;
    face = INTIN[0];

    chain_ptr = linea_vars.font_ring;

    found = FALSE;
    while (!found && (test_font = *chain_ptr++)) {
        do {
            if (test_font->font_id == face)
                found = TRUE;
        } while (!found && (test_font = test_font->next_font));
    }


    /* If we fell through the loop, we could not find the face. */
    /* Default to the system font.                  */
    if (!found)
        test_font = &fon6x6;

    /* Call down to the set text height routine to get the proper size */
    vwk->cur_font = test_font;


    old_intin = INTIN;
    old_ptsin = PTSIN;
    old_ptsout = PTSOUT;
    INTIN = &point;
    PTSIN = PTSOUT = dummy;

    if (vwk->pts_mode)
        text_point(vwk);
    else
        text_height(vwk);

    INTIN = old_intin;
    PTSIN = old_ptsin;
    PTSOUT = old_ptsout;


    INTOUT[0] = vwk->cur_font->font_id;
}


void vdi_vst_color(Vwk * vwk)
{
    WORD r;

    r = validate_color_index(INTIN[0]);

    INTOUT[0] = r;
    vwk->text_color = MAP_COL[r];
}


void vdi_vqt_attributes(Vwk * vwk)
{
    WORD *pointer;
    const Fonthead *fnt_ptr;

    pointer = INTOUT;
    fnt_ptr = vwk->cur_font;

    *pointer++ = fnt_ptr->font_id;      /* INTOUT[0] */
    *pointer++ = REV_MAP_COL[vwk->text_color];     /* INTOUT[1] */
    *pointer++ = vwk->chup;        /* INTOUT[2] */
    *pointer++ = vwk->h_align;     /* INTOUT[3] */
    *pointer++ = vwk->v_align;     /* INTOUT[4] */
    *pointer = vwk->wrt_mode + 1;  /* INTOUT[5] */

    pointer = PTSOUT;
    *pointer++ = fnt_ptr->max_char_width;
    *pointer++ = fnt_ptr->top;
    *pointer++ = fnt_ptr->max_cell_width;
    *pointer = fnt_ptr->top + fnt_ptr->bottom + 1;  /* handles scaled fonts */

    flip_y = 1;
}


/* the box of vqt_extent(), for text that wide, as it is rotated */
static void extent_box(Vwk *vwk, WORD width)
{
    vdi_text_extent(vwk->chup, width, calc_height(vwk), PTSOUT);
    flip_y = 1;
}

void vdi_vqt_extent(Vwk * vwk)
{
    extent_box(vwk, vdi_text_width(vwk, CONTRL->nintin, INTIN));
}


void vdi_vqt_width(Vwk * vwk)
{
    WORD k;
    WORD *pointer;
    const Fonthead *fnt_ptr;

    fnt_ptr = vwk->cur_font;
    pointer = PTSOUT;

    /* Set that there is no horizontal offset */
    *(pointer + 2) = 0;
    *(pointer + 4) = 0;

    k = INTIN[0];
    if ((k < fnt_ptr->first_ade) || (k > fnt_ptr->last_ade))
        INTOUT[0] = -1;
    else {
        INTOUT[0] = INTIN[0];
        k -= fnt_ptr->first_ade;
        *(pointer) = fnt_ptr->off_table[k + 1] - fnt_ptr->off_table[k];
        if (vwk->scaled) {
            if (vwk->dda_inc == 0xFFFF)
                *pointer *= 2;
            else
                *pointer = act_siz(vwk, *pointer);
        }

        if (fnt_ptr->flags & F_HORZ_OFF) {
            *(pointer + 2) = fnt_ptr->hor_table[k * 2];
            *(pointer + 4) = fnt_ptr->hor_table[(k * 2) + 1];
        }
    }

    flip_y = 1;
}




void vdi_vqt_name(Vwk * vwk)
{
    WORD i, element, current_font_id;
    const char *name;
    WORD *int_out;
    const Fonthead *tmp_font, **chain_ptr;
    BOOL found;

    element = INTIN[0];


    chain_ptr = linea_vars.font_ring;
    i = 0;
    current_font_id = -1;

    found = FALSE;
    while (!found && (tmp_font = *chain_ptr++)) {
        do {
            if (tmp_font->font_id != current_font_id) {
                current_font_id = tmp_font->font_id;    /* remember current id */
                if ((++i) == element)
                    found = TRUE;
            }
        } while (!found && (tmp_font = tmp_font->next_font));
    }

    /* The element is out of bounds - default to the system font */
    if (!found)
        tmp_font = &fon6x6;

    int_out = INTOUT;
    *int_out++ = tmp_font->font_id;
    for (i = 0, name = tmp_font->name; (*int_out++ = *name++); i++)
        ;
    while (i++ < FONT_NAME_LEN)
        *int_out++ = 0;
}


void vdi_vqt_fontinfo(Vwk * vwk)
{
    WORD *pointer;
    const Fonthead *fnt_ptr;

    fnt_ptr = vwk->cur_font;

    pointer = INTOUT;
    *pointer++ = fnt_ptr->first_ade;
    *pointer = fnt_ptr->last_ade;

    pointer = PTSOUT;
    *pointer++ = fnt_ptr->max_cell_width;
    *pointer++ = fnt_ptr->bottom;

    if (vwk->style & F_THICKEN)
        *pointer++ = fnt_ptr->thicken;
    else
        *pointer++ = 0;

    *pointer++ = fnt_ptr->descent;

    if (vwk->style & F_SKEW) {
        *pointer++ = fnt_ptr->left_offset;
        *pointer++ = fnt_ptr->half;
        *pointer++ = fnt_ptr->right_offset;
    } else {
        *pointer++ = 0;
        *pointer++ = fnt_ptr->half;
        *pointer++ = 0;
    }

    *pointer++ = fnt_ptr->ascent;
    *pointer++ = 0;
    *pointer = fnt_ptr->top;

    flip_y = 1;
}


void gdp_justified(Vwk * vwk)
{
    WORD spaces = 0;
    WORD interword, interchar;
    WORD cnt, cnt_chars, width, max_x;
    WORD i, direction, delword, delchar;
    WORD *pointer, *str;
    JUSTINFO just;
    struct vdi_text_spacing spacing;

    cnt = CONTRL->nintin - 2;

    pointer = INTIN;
    interword = *pointer++;
    interchar = *pointer++;
    str = pointer;

    /*
     * if interword adjustment required, count spaces
     */
    if (interword) {
        for (i = 0; i < cnt; i++)
            if (*(pointer++) == ' ')
                spaces++;
    }

    width = vdi_text_width(vwk, cnt, str);
        cnt_chars = cnt;

    max_x = PTSIN[2];

    bzero(&just, sizeof(JUSTINFO));     /* set zero default values */

    /*
     * calculate values for interword spacing
     */
    if (interword && spaces) {
        spacing = vdi_text_spacing((WORD)(max_x - width), spaces);
        if (interchar) {
            vdi_text_limit_spacing(&spacing, vwk->cur_font->max_cell_width / 2);
            width += spacing.step * spaces + spacing.remainder;
        }
        delword = spacing.step;
        direction = spacing.remainder < 0 ? -1 : 1;
        just.rmword = spacing.remainder * direction;

        switch (vwk->chup) {
        default:                /* normally case 0: no rotation */
            just.wordx = delword;
            just.rmwordx = direction;
            break;
        case 900:
            just.wordy = 0 - delword;
            just.rmwordy = 0 - direction;
            break;
        case 1800:
            just.wordx = 0 - delword;
            just.rmwordx = 0 - direction;
            break;
        case 2700:
            just.wordy = delword;
            just.rmwordy = direction;
            break;
        }
    }

    /*
     * calculate values for intercharacter spacing
     */
    if (interchar && cnt_chars > 1) {
        spacing = vdi_text_spacing((WORD)(max_x - width), cnt_chars - 1);
        delchar = spacing.step;
        direction = spacing.remainder < 0 ? -1 : 1;
        just.rmchar = spacing.remainder * direction;

        switch (vwk->chup) {
        default:                /* normally case 0: no rotation */
            just.charx = delchar;
            just.rmcharx = direction;
            break;
        case 900:
            just.chary = 0 - delchar;
            just.rmchary = 0 - direction;
            break;
        case 1800:
            just.charx = 0 - delchar;
            just.rmcharx = 0 - direction;
            break;
        case 2700:
            just.chary = delchar;
            just.rmchary = direction;
            break;
        }
    }

    output_text(vwk, cnt, str, max_x, &just);
}


void vdi_vst_load_fonts(Vwk * vwk)
{
#if CONF_WITH_GDOS
    WORD id, count, *control;

    Fonthead *first_font;


    /* Init some common variables */
    control = (WORD *) CONTRL;

    /* You only get one chance to load fonts.  If fonts are linked in, exit  */
    if (vwk->loaded_fonts) {
        INTOUT[0] = 0;
        return;
    }

    /* The inputs to this routine are :         */
    /* CONTRL[7-8]   = Pointer to scratch buffer    */
    /* CONTRL[9]     = Offset to buffer 2       */
    /* CONTRL[10-11] = Pointer to first font    */

    /* Init the global structures           */
    vwk->scrpt2 = control[9];
    vwk->scrtchp = (WORD *)(uintptr_t)ULONG_AT(&control[7]);

    first_font = (Fonthead *)(uintptr_t)ULONG_AT(&control[10]);
    vwk->loaded_fonts = first_font;

    /* Find out how many distinct font id numbers have just been linked in. */
    id = -1;
    count = 0;

    do {
        /* Update the count of font id numbers, if necessary. */
        if (first_font->font_id != id) {
            id = first_font->font_id;
            count++;
        }

        /* Make sure the font is in device specific format. */
        if (!(first_font->flags & F_STDFORM)) {
            linea_vars.FBASE = first_font->dat_table;
            linea_vars.FWIDTH = first_font->form_width;
            linea_vars.DELY = first_font->form_height;
            trnsfont();
            first_font->flags |= F_STDFORM;
        }
        first_font = first_font->next_font;
    } while (first_font);

    linea_vars.font_ring[2] = vwk->loaded_fonts;

    /* Update the device table count of faces. */
    vwk->num_fonts += count;
    INTOUT[0] = count;
#else
    INTOUT[0] = 0;      /* we loaded no new fonts */
#endif
}


void vdi_vst_unload_fonts(Vwk * vwk)
{
#if CONF_WITH_GDOS
    /* Since we always unload all fonts, this is easy. */
    vwk->loaded_fonts = NULL;           /* No fonts installed */
    linea_vars.font_ring[2] = NULL;
    vwk->scrpt2 = SCRATCHBUF_OFFSET;    /* Reset pointers to default buffers */
    vwk->scrtchp = vdishare.deftxbuf;
    vwk->num_fonts = linea_vars.font_count;        /* Reset font count to default */
#endif
}


/*
 * input:
 *   req - d0, get requested size
 *   act - d1, get actual size
 *
 * output:
 *   vwk->t_sclsts is the text scaling flag (means: scale up or down)
 */
static UWORD clc_dda(Vwk * vwk, UWORD act, UWORD req)
{
    return vdi_font_increment(act, req, &vwk->t_sclsts);
}
