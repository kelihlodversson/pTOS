/* Desktop string helpers. Copyright (C) The EmuTOS development team.
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "emutos.h"
#include "optimopt.h"

/*
 * char *scasb(char *str, char c)
 * returns the pointer to the first occurrence of char c in string str,
 * or the pointer to the ending '\0' of this string.
 * (see also strchr, which returns NULL instead when the char is not found)
 *
 */
char *scasb(char *s, char c)
{
    while (*s && *s != c)
        s++;
    return s;
}

/*
 *  WORD expand_string(WORD *dest,const UBYTE *src)
 *
 *  expand an unsigned byte string to an array of words, returning the
 *  length of the source string.
 */
WORD expand_string(WORD *dest, BYTE *in_src)
{
    const BYTE* src = in_src;
    short c;
    do {
        c = (*src++) & 0xFF;
        *dest++ = c;
    } while(c);

    return src-in_src-1;
}
