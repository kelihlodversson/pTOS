/*      GEMSCLIB.C      07/10/84 - 02/02/85     Lee Lorenzen            */
/*      for 2.0         10/8/85  - 10/15/85     MDF                     */
/*      merge High C vers. w. 2.2               8/24/87         mdf     */

/*
*       Copyright 1999, Caldera Thin Clients, Inc.
*                 2002-2019 The EmuTOS development team
*
*       This software is licenced under the GNU Public License.
*       Please see LICENSE.TXT for further information.
*
*                  Historical Copyright
*       -------------------------------------------------------------
*       GEM Application Environment Services              Version 2.3
*       Serial No.  XXXX-0000-654321              All Rights Reserved
*       Copyright (C) 1987                      Digital Research Inc.
*       -------------------------------------------------------------
*/

#include "emutos.h"
#include "struct.h"
#include "obdefs.h"
#include "gemlib.h"

#include "gemdos.h"
#include "geminit.h"
#include "gemsclib.h"

#include "string.h"

/************************************************************************/
/*                                                                      */
/* sc_read() -- get the current scrap directory                         */
/*                                                                      */
/*  for compatibility with Atari TOS, no longer checks if a non-empty   */
/*  path already exists, always returns TRUE.                           */
/*                                                                      */
/************************************************************************/

WORD sc_read(char *pscrap)
{
    strcpy(pscrap, D.g_scrap);

    return TRUE;
}


/************************************************************************/
/*                                                                      */
/* sc_write() -- sets the current scrap directory                       */
/*                                                                      */
/*  for compatibility with Atari TOS, no longer validates the           */
/*  supplied directory path, always returns TRUE.                       */
/*                                                                      */
/************************************************************************/

WORD sc_write(const char *pscrap)
{
    strcpy(D.g_scrap, pscrap);

    return TRUE;
}

#if CONF_WITH_PCGEM
/************************************************************************/
/*                                                                      */
/* sc_clear() -- delete scrap files from current scrap directory        */
/*                                                                      */
/*      Assumes D.g_scrap holds a valid directory path.                 */
/*      Returns TRUE on success.                                        */
/*                                                                      */
/************************************************************************/

/* Keep the path buffer on the SCRP_CLEAR call frame. Inlining this into the
 * AES dispatcher makes every opcode reserve space for it, including WIND_OPEN. */
WORD __attribute__((noinline)) sc_clear(void)
{
    char path[sizeof(D.g_scrap) + LEN_ZFNAME + 1], *name;
    LONG handle, attr;

    if (!D.g_scrap[0])
        return FALSE;

    handle = Dopendir(D.g_scrap, 1);
    if (handle < 0)
        return TRUE;
    name = path + strlencpy(path, D.g_scrap);
    if (name[-1] != '\\' && name[-1] != '/' && name[-1] != ':')
        *name++ = '\\';
    while ((attr = dos_read_alias(handle, name)) >= 0) {
        if (!(attr & (FA_SUBDIR | FA_VOL)) &&
            (!attr || (attr & (FA_RO | FA_ARCHIVE))) &&
            !strncasecmp(name, "SCRAP", 5) && (name[5] == '\0' || name[5] == '.'))
            dos_delete(path);
    }
    Dclosedir(handle);

    return TRUE;
}
#endif
