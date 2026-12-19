/*
 * shells.c - the shell a kernel without one of its own looks for
 *
 * Copyright (C) 2026 The pTOS development team
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

#include "emutos.h"
#include "gemerror.h"
#include "string.h"
#include "shells.h"

const char *const shell_names_desk[] =
{
    "EMUDESK.PRG", "DESKTOP.PRG", NULL
};

const char *const shell_names_cli[] =
{
    "EMUCON.TOS", "EMUCON2.TOS", "COMMAND.TOS", "SHELL.TOS", NULL
};

static BOOL is_missing(LONG rc)
{
    return rc == EFILNF || rc == EPTHNF || rc == EDRIVE;
}

LONG shell_start(const char *const *names, LONG (*start)(const char *path, void *arg),
                 void *arg, char *path)
{
    LONG rc;

    strcpy(path,"U:\\");
    for (; *names; names++) {
        strcpy(path + 3,*names);
        rc = start(path,arg);
        if (!is_missing(rc))
            return rc;
    }
    return EFILNF;
}
