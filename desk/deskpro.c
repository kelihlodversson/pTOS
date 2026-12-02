/*      DESKPRO.C       4/18/84 - 03/19/85      Lee Lorenzen            */
/*      for 3.0         3/11/86 - 01/28/87      MDF                     */
/*      merge source    5/27/87 - 5/28/87       mdf                     */

/*
*       Copyright 1999, Caldera Thin Clients, Inc.
*                 2002-2021 The EmuTOS development team
*
*       This software is licenced under the GNU Public License.
*       Please see LICENSE.TXT for further information.
*
*                  Historical Copyright
*       -------------------------------------------------------------
*       GEM Desktop                                       Version 2.3
*       Serial No.  XXXX-0000-654321              All Rights Reserved
*       Copyright (C) 1985 - 1987                       Digital Research Inc.
*       -------------------------------------------------------------
*/

/* #define ENABLE_KDEBUG */

#include "emutos.h"
#include "string.h"

#include "aesdefs.h"
#include "obdefs.h"

#include "deskbind.h"
#include "deskglob.h"
#include "aesbind.h"
#include "desksupp.h"
#include "deskpro.h"
#include "gemdos.h"
#include "gem_shelw.h"
#if CONF_WITH_X32_DESKTOP_TEST
void desk_test_record(const char *message);
#endif


static WORD pro_exec(WORD isgraf, char *pcmd, char *ptail)
{
    WORD ret;
    char directory[MAXPATHLEN];
    WORD drive;
    SHELW request = { 0 };

    desk_busy_on();

    /* do_aopen() has selected the drive and directory according to the
     * application preferences; pass it explicitly to the child. */
    drive = dos_gdrv();
    ret = 0;
    if (drive >= 0 && drive < 26) {
        directory[0] = 'A' + drive;
        directory[1] = ':';
        if (dos_gdir(0, directory+2) == 0) {
            if (!directory[2]) {
                directory[2] = '\\';
                directory[3] = '\0';
            }
            request.newcmd = pcmd;
            request.defdir = directory;
            ret = shel_write(SHW_EXEC|SW_DEFDIR, !!isgraf, SHW_IMMED,
                             (char *)&request, ptail);
        }
    }
    desk_busy_off();
#if CONF_WITH_X32_DESKTOP_TEST
    {
        char message[160];
        sprintf(message,"x32 desktop LAUNCH %d %s\r\n",ret,pcmd);
        desk_test_record(message);
    }
#endif
    return ret;
}


/* Launch the child and keep the resident desktop running. */
WORD pro_run(WORD isgraf, char *cmd, char *tail)
{
    WORD len;

    tail[0] = len = strlen(tail+1);
    tail[len+2] = 0x0D;     /* follows the nul byte, just like Atari TOS */
    pro_exec(isgraf, cmd, tail);
    return FALSE;
}
