/*
 * Filename:     bitmap.h
 * Project:      ext2 file system driver for MiNT
 *
 * Note:         Please send suggestions, patches or bug reports to
 *               the MiNT mailing list <freemint-discuss@lists.sourceforge.net>
 *
 * Copying:      Copyright 1999 Frank Naumann (fnaumann@freemint.de)
 *
 * Portions copyright 1992, 1993, 1994, 1995 Remy Card (card@masi.ibp.fr)
 * and 1991, 1992 Linus Torvalds (torvalds@klaava.helsinki.fi)
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2, or (at your option)
 * any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 */

# ifndef _bitmap_h
# define _bitmap_h

#include "ext2_internal.h"


/* Bitmap functions for the ext2 filesystem. */



INLINE long
ext2_set_bit (long nr, void *addr)
{
    long mask, retval;
    uchar *ADDR = (uchar *) addr;

    ADDR += nr >> 3;
    mask = 1UL << (nr & 0x07);
    retval = (mask & *ADDR) != 0;
    *ADDR |= mask;

    return retval;
}

INLINE long
ext2_clear_bit (long nr, void *addr)
{
    long mask, retval;
    uchar *ADDR = (uchar *) addr;

    ADDR += nr >> 3;
    mask = 1UL << (nr & 0x07);
    retval = (mask & *ADDR) != 0;
    *ADDR &= ~mask;

    return retval;
}

INLINE long
ext2_test_bit (long nr, const void *addr)
{
    long mask;
    const uchar *ADDR = (const uchar *) addr;

    ADDR += nr >> 3;
    mask = 1UL << (nr & 0x07);

    return ((mask & *ADDR) != 0);
}

#endif
