/*
 * fcbname.c - format a GEMDOS search pattern in two fixed-width fields
 *
 * Copyright (C) 2001 Lineo, Inc.
 *               2002-2017 The EmuTOS development team
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

#include "config.h"
#include "portab.h"
#include "fs.h"
#include "../include/string.h"
#include "vfs_path.h"

#define isnotdelim(x)   ((x) && (x!='*') && !vfs_separator(x) && (x!='.') && (x!=' '))

/*
 *  builds - build a directory style file spec from a portion of a path name
 *
 *      the string at 's1' is expected to be a path spec in the form of
 *      (xxx/yyy/zzz).  *builds* will take the string and crack it
 *      into the form 'ffffffffeee' where 'ffffffff' is a non-terminated
 *      string of characters, padded on the right, specifying the filename
 *      portion of the file spec.  (The file spec terminates with the first
 *      occurrence of a SLASH or NULL, the filename portion of the file spec
 *      terminates with SLASH, NULL, PERIOD or WILDCARD-CHAR).  'eee' is the
 *      file extension portion of the file spec, and is terminated with
 *      any of the above.  The file extension portion is left justified into
 *      the last three characters of the destination (11 char) buffer, but is
 *      padded on the right.  The padding character depends on whether or not
 *      the filename or file extension was terminated with a separator
 *      (NULL, SLASH, PERIOD) or a WILDCARD-CHAR.
 *
 */

/* s1 source
 * s2 dest
 */
static const char *build_field(const char *src, char *dest, int width)
{
    char pad;
    while (width && isnotdelim(*src)) {
        *dest++ = toupper((UBYTE)*src++);
        width--;
    }
    pad = (*src == '*') ? '?' : ' ';
    while (width--)
        *dest++ = pad;
    return src;
}

void builds(const char *src, char *dest)
{
    const char *next = build_field(src, dest, LEN_ZNODE);
    if (next - src == LEN_ZNODE)
        while (*next && *next != '.' && !vfs_separator(*next))
            next++;
    if (*next == '*')
        next++;
    if (*next == '.')
        next++;
    build_field(next, dest + LEN_ZNODE, LEN_ZEXT);
}
