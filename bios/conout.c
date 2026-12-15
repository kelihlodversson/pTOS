/*
 * conout.c - lowlevel color model dependent screen handling routines
 *
 *
 * Copyright (C) 2004 by Authors (see below)
 * Copyright (C) 2016-2025 The EmuTOS development team
 *
 * Authors:
 *  MAD     Martin Doering
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

/*
 * NOTE: the code currently assumes that the font width is 8 bits.
 * If we ever add a 16x32 font, the code will need changing!
 */

#include "emutos.h"
#include "console_state.h"
#include "cdis_console.h"
#include "tosvars.h"            /* for v_bas_ad */
#include "sound.h"              /* for bell() */
#include "string.h"
#include "conout.h"
#include "raspi_screen.h"
#include "endian.h"
#include "intmath.h"

CONSOLE_STATE bios_console;

#define PLANE_OFFSET    2       /* interleaved planes */

#if CONF_WITH_VIDEL
static const UWORD falcon_default_palette[16] = {
    0xffdf, 0xf800, 0x07c0, 0xffc0, 0x001f, 0xf81f, 0x07df, 0xbdd7,
    0x8c51, 0xa800, 0x0540, 0xad40, 0x0015, 0xa815, 0x0555, 0x0000
};
#endif

/*
 * internal prototypes
 */
static void neg_cell(UBYTE *cell);
static UBYTE *cell_addr(UWORD x, UWORD y);
static void cell_xfer(const UBYTE *src, UBYTE *dst, int rows, int stride);
static BOOL next_cell(void);

/* VT52 colours are four-bit ST hardware palette indices. The console
 * must work before the first VDI workstation opens and after it closes. */
#define TRUECOLOR32_MODE (bios_console.mode.bits_per_pixel == 32)
#define TRUECOLOR16_MODE (bios_console.mode.bits_per_pixel == 16)

#if CONF_WITH_VIRTIO_GPU || defined(MACHINE_PC_X86_64)
static ULONG console_pixel(WORD color)
{
    static const ULONG palette[16] = {
        0xffffff, 0xff0000, 0x00ff00, 0xffff00,
        0x0000ff, 0xff00ff, 0x00ffff, 0xbbbbbb,
        0x888888, 0xaa0000, 0x00aa00, 0xaaaa00,
        0x0000aa, 0xaa00aa, 0x00aaaa, 0x000000
    };

    return cpu2le32(0xff000000UL | palette[color & 15]);
}

static void blank_out32(int topx, int topy, int botx, int boty)
{
    ULONG *addr;
    ULONG bgcol;
    WORD i, j;
    WORD offs, rows, width;

    width = (botx - topx + 1) * 8;
    offs = bios_console.mode.pitch / sizeof(ULONG) - width;
    rows = (boty - topy + 1) * bios_console.cell_height;
    bgcol = console_pixel(bios_console.background);
    addr = (ULONG *)cell_addr(topx, topy);
    for (i = 0; i < rows; i++) {
        for (j = 0; j < width; j++)
            *addr++ = bgcol;
        addr += offs;
    }
}

static void cell_xfer32(const UBYTE *src, UBYTE *dst, int rows, int stride)
{
    ULONG fg, bg;
    WORD i, mask;
    ULONG line_wr;

    if (bios_console.status & M_REVID) {
        fg = console_pixel(bios_console.background);
        bg = console_pixel(bios_console.foreground);
    } else {
        fg = console_pixel(bios_console.foreground);
        bg = console_pixel(bios_console.background);
    }

    line_wr = bios_console.mode.pitch;
    for (i = rows; i--; ) {
        ULONG *p;

        for (mask = 0x80, p = (ULONG *)dst; mask; mask >>= 1)
            *p++ = (*src & mask) ? fg : bg;
        dst += line_wr;
        src += stride;
    }
}
#endif

/*
 * char_addr - retrieve the address of the source cell
 *
 *
 * Given an offset value.
 *
 * in:
 *   ch - source cell code
 *
 * out:
 *   pointer to first byte of source cell if code was valid
 */

static UBYTE *char_addr(WORD ch)
{
    UWORD offs;

    /* test against limits */
    if ( ch >= bios_console.font_first ) {
        if ( ch <= bios_console.font_last ) {
            /* getch offset from offset table */
            offs = bios_console.font_offsets[ch];
            offs >>= 3;                 /* convert from pixels to bytes. */

            /* return valid address */
            return CONST_CAST(UBYTE*, bios_console.font_bits) + offs;
        }
    }

    /* invalid code. no address returned */
    return NULL;
}



/*
 * ascii_out - prints an ascii character on the screen
 *
 * in:
 *
 * ch.w      ascii code for character
 */

void
ascii_out (int ch)
{
    UBYTE * src, * dst;
    ULONG cell_wr = bios_console.cell_stride;
    BOOL visible;                       /* was the cursor visible? */

    src = char_addr(ch);                /* a0 -> get character source */
    if (src == NULL)
        return;                         /* no valid character */

    dst = bios_console.cursor;          /* a1 -> get destination */

    visible = bios_console.status & M_CVIS;        /* test visibility bit */
    if ( visible ) {
        neg_cell(bios_console.cursor);  /* delete cursor. */
        bios_console.status &= ~M_CVIS;                    /* start of critical section */
    }

    /* put the cell out (this covers the cursor) */
    cell_xfer(src, dst, bios_console.cell_height, bios_console.font_stride);
    cdis_console_written();

    /* advance the cursor and update cursor address and coordinates */
    if (next_cell()) {
        UBYTE * cell;

        int y = bios_console.row;

        /* perform cell carriage return. */
        cell = cdis_console_target() + cell_wr * y;
        bios_console.column = 0;        /* set X to first cell in line */

        /* perform cell line feed. */
        if ( y < bios_console.last_row ) {
            cell += cell_wr;            /* move down one cell */
            bios_console.row = y + 1;/* update cursor's y coordinate */
        }
        else {
            scroll_up(0);               /* scroll from top of screen */
        }
        bios_console.cursor = cell;     /* update cursor address */
    }

    /* if visible */
    if ( visible ) {
        neg_cell(bios_console.cursor);  /* display cursor. */
        bios_console.status |= M_CSTATE;           /* set state flag (cursor on). */
        bios_console.status |= M_CVIS;             /* end of critical section. */

        /* do not flash the cursor when it moves */
        if (bios_console.status & M_CFLASH) {
            bios_console.blink_timer = bios_console.blink_period;       /* reset the timer. */
        }
    }
}




/*
 * blank_out - Fills region with the background color.
 *
 * Fills a cell-word aligned region with the background color.
 *
 * The rectangular region is specified by a top/left cell x,y and a
 * bottom/right cell x,y, inclusive.  Routine assumes top/left x is
 * even and bottom/right x is odd for cell-word alignment. This is,
 * because this routine is heavily optimized for speed, by always
 * blanking as much space as possible in one go.
 *
 * in:
 *   topx - top/left cell x position (must be even)
 *   topy - top/left cell y position
 *   botx - bottom/right cell x position (must be odd)
 *   boty - bottom/right cell y position
 */

#if CONF_WITH_VIDEL
/*
 * blank_out16 - blank_out() for Falcon 16-bit graphics
 *
 * see the header comments in blank_out() for more details
 */
static void blank_out16(int topx, int topy, int botx, int boty)
{
    UWORD *addr;
    UWORD bgcol;
    WORD i, j;
    WORD offs, rows, width;

    width = (botx - topx + 1) * 8;          /* in words */

    /* calculate the offset from the end of row to next row start */
    offs = bios_console.mode.pitch/sizeof(WORD) - width;   /* in words */

    rows = (boty - topy + 1) * bios_console.cell_height;    /* in pixels */

    /* set standard background colour */
    bgcol = falcon_default_palette[bios_console.background & 0xf];


    addr = (UWORD *)cell_addr(topx, topy);  /* running pointer to screen */
    for (i = 0; i < rows; i++) {
        for (j = 0; j < width; j++) {
            *addr++ = bgcol;
        }
        addr += offs;
    }
}
#endif


static void clear_cells(int topx, int topy, int botx, int boty)
{
#if CONF_WITH_VIRTIO_GPU || defined(MACHINE_PC_X86_64)
    if (TRUECOLOR32_MODE) {
        blank_out32(topx, topy, botx, boty);
        return;
    }
#endif
#if CONF_WITH_VIDEL
    if (TRUECOLOR16_MODE) {
        blank_out16(topx, topy, botx, boty);
        return;
    }
#endif
#if defined(MACHINE_RPI)
    raspi_blank_out(topx, topy, botx, boty);
#else
    UWORD color = bios_console.background;             /* bg color value */
    int pair, pairs, row, rows, offs;
    UBYTE * addr = cell_addr(topx, topy);   /* running pointer to screen */

    /* # of cell-pairs per row in region -1 */
    pairs = (botx - topx) / 2 + 1;      /* pairs of characters */

    /* calculate the BYTE offset from the end of one row to next start */
    offs = bios_console.mode.pitch - muls(pairs * 2, bios_console.mode.bits_per_pixel);

    /* # of lines in region - 1 */
    rows = (boty - topy + 1) * bios_console.cell_height;

    if (bios_console.mode.bits_per_pixel > 1) {
        /* Color modes are optimized for handling 2 planes at once */
        ULONG pair_planes[4];        /* bits on screen for 8 planes max */
        UWORD i;

        /* Precalculate the pairs of plane data */
        for (i = 0; i < bios_console.mode.bits_per_pixel / 2; i++) {
            /* set the high WORD of our LONG for the current plane */
            if ( color & 0x1 )
                pair_planes[i] = 0xffff0000;
            else
                pair_planes[i] = 0x00000000;
            color = color >> 1;         /* get next bit */

            /* set the low WORD of our LONG for the current plane */
            if ( color & 0x1 )
                pair_planes[i] |= 0x0000ffff;
            color = color >> 1;         /* get next bit */
        }

        /* do all rows in region */
        for (row = rows; row--;) {
            /* loop through all cell pairs */
            for (pair = pairs; pair--;) {
                for (i = 0; i < bios_console.mode.bits_per_pixel / 2; i++) {
                    *(ULONG*)addr = pair_planes[i];
                    addr += sizeof(ULONG);
                }
            }
            addr += offs;       /* skip non-region area with stride advance */
        }
    }
    else {
        /* Monochrome mode */
        UWORD pl;               /* bits on screen for current plane */

        /* set the WORD for plane 0 */
        if ( color & 0x0001 )
            pl = 0xffff;
        else
            pl = 0x0000;

        /* do all rows in region */
        for (row = rows; row--;) {
            /* loop through all cell pairs */
            for (pair = pairs; pair--;) {
                *(UWORD*)addr = pl;
                addr += sizeof(UWORD);
            }
            addr += offs;       /* skip non-region area with stride advance */
        }
    }
#endif
}



/*
 * cell_addr - convert cell X,Y to a screen address.
 *
 * convert cell X,Y to a screen address. also clip cartesian coordinates
 * to the limits of the current screen.
 *
 * input:
 *  x       cell X
 *  y       cell Y
 *
 * returns pointer to first byte of cell
 */

void blank_out(int topx, int topy, int botx, int boty)
{
    clear_cells(topx, topy, botx, boty);
    cdis_console_written();
}

static UBYTE *cell_addr(UWORD x, UWORD y)
{
#ifdef MACHINE_RPI
    return raspi_cell_addr(x,y);
#else
    ULONG disx, disy;

    /* check bounds against screen limits */
    if (x > bios_console.last_column)
        x = bios_console.last_column;           /* clipped x */

    if (y > bios_console.last_row)
        y = bios_console.last_row;           /* clipped y */

#if CONF_WITH_VIRTIO_GPU || defined(MACHINE_PC_X86_64)
    if (TRUECOLOR32_MODE)
        disx = 8UL * (bios_console.mode.bits_per_pixel / 8) * x;
    else
#endif
#if CONF_WITH_VIDEL
    if (TRUECOLOR16_MODE) {       /* chunky pixels */
        disx = bios_console.mode.bits_per_pixel * x;
    }
    else
#endif
    {
        /*
         * v_planes cannot be more than 8, so as long as there are no more
         * than 4000 characters per line, the result will fit in a word ...
         *
         * X displacement = even(X) * v_planes + Xmod2
         */
        disx = muls(bios_console.mode.bits_per_pixel, x & ~1);
        if (IS_ODD(x)) {        /* Xmod2 = 0 ? */
            disx++;             /* Xmod2 = 1 */
        }
    }

    /* Y displacement = Y // cell conversion factor */
    disy = bios_console.cell_stride * y;

    /*
     * cell address = screen base address + Y displacement
     * + X displacement + offset from screen-begin (fix)
     */
    return cdis_console_target() + disy + disx;
#endif
}



#if CONF_WITH_VIDEL
/*
 * cell_xfer16 - cell_xfer() for Falcon 16-bit graphics
 *
 * see the comments in cell_xfer() for more details
 */
static void cell_xfer16(const UBYTE *src, UBYTE *dst, int rows, int stride)
{
    UWORD *p;
    UWORD fg, fgcol;
    UWORD bg, bgcol;
    WORD i, mask;
    ULONG line_wr;

    line_wr = bios_console.mode.pitch;

    if (bios_console.status & M_REVID) {   /* handle reversed foreground and background colours */
        fg = bios_console.background;
        bg = bios_console.foreground;
    } else {
        fg = bios_console.foreground;
        bg = bios_console.background;
    }

    fgcol = falcon_default_palette[fg & 0xf];
    bgcol = falcon_default_palette[bg & 0xf];

    for (i = rows; i--; ) {
        for (mask = 0x80, p = (UWORD *)dst; mask; mask >>= 1) {
            *p++ = (*src & mask) ? fgcol : bgcol;
        }
        dst += line_wr;
        src += stride;
    }
}
#endif



/*
 * cell_xfer - Performs a byte aligned block transfer.
 *
 *
 * This routine performs a byte aligned block transfer for the purpose of
 * manipulating monospaced byte-wide text. the routine maps a single-plane,
 * arbitrarily-long byte-wide image to a multi-plane bit map.
 * all transfers are byte aligned.
 *
 * in:
 * a0.l      points to contiguous source block (1 byte wide)
 * a1.l      points to destination (1st plane, top of block)
 *
 * out:
 * a4      points to byte below this cell's bottom
 */

static void cell_xfer(const UBYTE *src, UBYTE *dst, int rows, int stride)
{
#ifdef MACHINE_RPI
    raspi_cell_xfer(src, dst, rows, stride);
#else
    const UBYTE *src_sav;
    UBYTE *dst_sav;
    UWORD fg;
    UWORD bg;
    int line_wr;
    int plane;

#if CONF_WITH_VIRTIO_GPU || defined(MACHINE_PC_X86_64)
    if (TRUECOLOR32_MODE) {
        cell_xfer32(src, dst, rows, stride);
        return;
    }
#endif

#if CONF_WITH_VIDEL
    if (TRUECOLOR16_MODE) {
        cell_xfer16(src, dst, rows, stride);
        return;
    }
#endif

    line_wr = bios_console.mode.pitch;

    /* check for reversed foreground and background colors */
    if ( bios_console.status & M_REVID ) {
        fg = bios_console.background;
        bg = bios_console.foreground;

    }
    else {
        fg = bios_console.foreground;
        bg = bios_console.background;
    }

    src_sav = src;
    dst_sav = dst;

    for (plane = bios_console.mode.bits_per_pixel; plane--; ) {
        int i;

        src = src_sav;                  /* reload src */
        dst = dst_sav;                  /* reload dst */

        if (bg & 0x0001) {
            if (fg & 0x0001) {
                /* back:1  fore:1  =>  all ones */
                for (i = rows; i--; ) {
                    *dst = 0xff;                /* inject a block */
                    dst += line_wr;
                }
            }
            else {
                /* back:1  fore:0  =>  invert block */
                for (i = rows; i--; ) {
                    /* inject the inverted source block */
                    *dst = ~*src;
                    dst += line_wr;
                    src += stride;
                }
            }
        }
        else {
            if (fg & 0x0001) {
                /* back:0  fore:1  =>  direct substitution */
                for (i = rows; i--; ) {
                    *dst = *src;
                    dst += line_wr;
                    src += stride;
                }
            }
            else {
                /* back:0  fore:0  =>  all zeros */
                for (i = rows; i--; ) {
                    *dst = 0x00;                /* inject a block */
                    dst += line_wr;
                }
            }
        }

        bg >>= 1;                       /* next background color bit */
        fg >>= 1;                       /* next foreground color bit */
        dst_sav += PLANE_OFFSET;        /* top of block in next plane */
    }
#endif
}



#if FULL_INITINFO
/* Centre an MSB-first bitmap in a block of console rows above the cursor. */
void console_draw_bitmap(const UBYTE *bits, UWORD width_bytes, UWORD height,
                         UWORD top_row, UWORD cell_rows)
{
    const SCREEN_MODE_DESC *mode = &bios_console.mode;
    UWORD columns = mode->width / 8;
    ULONG block_height = (ULONG)cell_rows * bios_console.cell_height;
    ULONG y = (ULONG)top_row * bios_console.cell_height;
    ULONG offset;
    UWORD left, x;

    if (!cdis_console_target() || !mode->pitch || width_bytes > columns ||
        height > block_height || y + block_height > mode->height)
        return;

    left = (columns - width_bytes) / 2;
    offset = ((block_height - height) / 2) * mode->pitch;
    for (x = 0; x < width_bytes; x++)
        cell_xfer(bits + x, cell_addr(left + x, top_row) + offset,
                  height, width_bytes);
    cdis_console_written();
}
#endif


/*
 * neg_cell - negates
 *
 * This routine negates the contents of an arbitrarily-tall byte-wide cell
 * composed of 1 to 8 Atari-style bit-planes, or of Falcon-style 16-bit
 * graphics.
 * Cursor display can be accomplished via this procedure.  Since a second
 * negation restores the original cell condition, there is no need to save
 * the contents beneath the cursor block.
 *
 * input:
 *  cell    points to destination (1st plane, top of block)
 */

static void neg_cell(UBYTE *cell)
{
#ifdef MACHINE_RPI
    raspi_neg_cell(cell);
#else
    int plane, len;
    int cell_len = bios_console.cell_height;
    int lin_wr = bios_console.mode.pitch;

    bios_console.status |= M_CRIT;                 /* start of critical section. */

#if CONF_WITH_VIRTIO_GPU || defined(MACHINE_PC_X86_64)
    if (TRUECOLOR32_MODE) {
        for (len = cell_len; len--; ) {
            WORD i;
            ULONG *addr;

            for (i = 8, addr = (ULONG *)cell; i--; addr++)
                *addr = ~*addr;
            cell += lin_wr;
        }
    }
    else
#endif
#if CONF_WITH_VIDEL
    if (TRUECOLOR16_MODE) {               /* chunky pixels */
        for (len = cell_len; len--; ) {
            WORD i;
            UWORD *addr;
            for (i = 8, addr = (UWORD *)cell; i--; addr++)
                *addr = ~*addr;
            cell += lin_wr;
        }
    }
    else
#endif
    {
        for (plane = bios_console.mode.bits_per_pixel; plane--; ) {
            UBYTE * addr = cell;        /* top of current dest plane */

            /* reset cell length counter */
            for (len = cell_len; len--; ) {
                *addr = ~*addr;
                addr += lin_wr;
            }
            cell += PLANE_OFFSET;       /* a1 -> top of block in next plane */
        }
    }

    bios_console.status &= ~M_CRIT;                /* end of critical section. */
#endif
    cdis_console_written();
}



/*
 * next_cell - Return the next cell address.
 *
 * sets next cell address given the current position and screen constraints
 *
 * returns:
 *     false - no wrap condition exists
 *     true  - CR LF required (position has not been updated)
 */

static BOOL next_cell(void)
{
    /* check bounds against screen limits */
    if ( bios_console.column == bios_console.last_column ) {               /* increment cell ptr */
        if ( !( bios_console.status & M_CEOL ) ) {
            /* overwrite in effect */
            return 0;                   /* no wrap condition exists */
                                        /* don't change cell parameters */
        }

        /* call carriage return routine */
        /* call line feed routine */
        return 1;                       /* indicate that CR LF is required */
    }

    bios_console.column += 1;           /* next cell to right */

#ifdef MACHINE_RPI
    bios_console.cursor = raspi_cell_addr(bios_console.column, bios_console.row);
#else
#if CONF_WITH_VIRTIO_GPU || defined(MACHINE_PC_X86_64)
    if (TRUECOLOR32_MODE) {
        bios_console.cursor += 8 * (bios_console.mode.bits_per_pixel / 8);
        return 0;
    }
#endif
#if CONF_WITH_VIDEL
    if (TRUECOLOR16_MODE) {               /* chunky pixels */
        bios_console.cursor += 16;
        return 0;
    }
#endif
    /* if X is even, move to next word in the plane */
    if ( IS_ODD(bios_console.column) ) {
        /* x is odd */
        bios_console.cursor += 1;       /* a1 -> new cell */
        return 0;                       /* indicate no wrap needed */
    }

    /* new cell (1st plane), added offset to next word in plane */
    bios_console.cursor += (bios_console.mode.bits_per_pixel << 1) - 1;
#endif
    return 0;                           /* indicate no wrap needed */
}



/*
 * invert_cell - negates the cells bits
 *
 * This routine negates the contents of an arbitrarily-tall byte-wide cell
 * composed of an arbitrary number of (Atari-style) bit-planes.
 *
 * Wrapper for neg_cell().
 *
 * in:
 * x - cell X coordinate
 * y - cell Y coordinate
 */

void invert_cell(int x, int y)
{
    /* fetch x and y coords and invert cursor. */
    neg_cell(cell_addr(x, y));
}



/*
 * move_cursor - move the cursor.
 *
 * move the cursor and update global parameters
 * erase the old cursor (if necessary) and draw new cursor (if necessary)
 *
 * in:
 * d0.w    new cell X coordinate
 * d1.w    new cell Y coordinate
 */

void move_cursor(int x, int y)
{
    /* update cell position */

    /* clamp x,y to valid ranges */
    if (x < 0)
        x = 0;
    else if (x > bios_console.last_column)
        x = bios_console.last_column;

    if (y < 0)
        y = 0;
    else if (y > bios_console.last_row)
        y = bios_console.last_row;

    bios_console.column = x;
    bios_console.row = y;

    /* is cursor visible? */
    if ( !(bios_console.status & M_CVIS) ) {
        /* not visible */
        bios_console.cursor = cell_addr(x, y);             /* just set new coordinates */
        return;                                 /* and quit */
    }

    /* is cursor flashing? */
    if ( bios_console.status & M_CFLASH ) {
        bios_console.status &= ~M_CVIS;                    /* yes, make invisible...semaphore. */

        /* is cursor presently displayed ? */
        if ( !(bios_console.status & M_CSTATE )) {
            /* not displayed */
            bios_console.cursor = cell_addr(x, y);         /* just set new coordinates */

            /* show the cursor when it moves */
            neg_cell(bios_console.cursor);                 /* complement cursor. */
            bios_console.status |= M_CSTATE;
            bios_console.blink_timer = bios_console.blink_period;    /* reset the timer. */

            bios_console.status |= M_CVIS;                 /* end of critical section. */
            return;
        }
    }

    /* move the cursor after all special checks failed */
    neg_cell(bios_console.cursor);              /* erase present cursor */

    bios_console.cursor = cell_addr(x, y);      /* fetch x and y coords. */
    neg_cell(bios_console.cursor);              /* complement cursor. */

    /* do not flash the cursor when it moves */
    bios_console.blink_timer = bios_console.blink_period;                       /* reset the timer. */

    bios_console.status |= M_CVIS;                         /* end of critical section. */
}



/*
 * scroll_up - Scroll upwards
 *
 *
 * Scroll copies a source region as wide as the screen to an overlapping
 * destination region on a one cell-height offset basis.  Two entry points
 * are provided:  Partial-lower scroll-up, partial-lower scroll-down.
 * Partial-lower screen operations require the cell y # indicating the
 * top line where scrolling will take place.
 *
 * After the copy is performed, any non-overlapping area of the previous
 * source region is "erased" by calling blank_out which fills the area
 * with the background color.
 *
 * in:
 *   top_line - cell y of cell line to be used as top line in scroll
 */

void scroll_up(UWORD top_line)
{
    ULONG count;
    ULONG cell_wr = bios_console.cell_stride;
    UBYTE * src, * dst;

    /* screen base addr + cell y nbr * cell wrap */
    dst = cdis_console_target() + top_line * cell_wr;

    /* form source address from cell wrap + base address */
    src = dst + cell_wr;

    /* form # of bytes to move */
    count = cell_wr * (UWORD)(bios_console.last_row - top_line);

    /* move BYTEs of memory*/
    memmove(dst, src, count);

    /* exit thru blank out, bottom line cell address y to top/left cell */
    blank_out(0, bios_console.last_row , bios_console.last_column, bios_console.last_row );
}



/*
 * scroll_down - Scroll (partially) downwards
 */

void scroll_down(UWORD start_line)
{
    ULONG count;
    ULONG cell_wr = bios_console.cell_stride;
    UBYTE * src, * dst;

    /* screen base addr + offset of start line */
    src = cdis_console_target() + start_line * cell_wr;

    /* form destination from source + cell wrap */
    dst = src + cell_wr;

    /* form # of bytes to move */
    count = cell_wr * (UWORD)(bios_console.last_row - start_line);

    /* move BYTEs of memory*/
    memmove(dst, src, count);

    /* exit thru blank out */
    blank_out(0, start_line , bios_console.last_column, start_line );
}
