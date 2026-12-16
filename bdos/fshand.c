/*
 * fshand.c - file handle routines for the file system
 *
 * Copyright (C) 2001 Lineo, Inc.
 *               2014-2019 The EmuTOS development team
 *
 * Authors:
 *  SCC   Steve C. Cavender
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

/* #define ENABLE_KDEBUG */

#include "emutos.h"
#include "fs.h"
#include "gemerror.h"
#include "xfs.h"
#include "kproc.h"
#include "bdosstub.h"
#include "process_files.h"

/*
 * xforce - 0x46, force a std handle to a non-std handle
 *
 * Arguments:
 *
 *  std - must be a standard handle
 *  h   - must NOT be a standard handle
 *
 * Error returns:
 *     EIHNDL
 */
long xforce(WORD std, WORD h)
{
    return ixforce(std,h,run);
}

LONG xforce_fd(PROCESS_FD destination, PROCESS_FD source)
{
    LONG result;
    FS_HANDLE file;

    if (destination == PROCESS_CONSOLE_FD && process_files_managed(run)) {
        if (source < PROCESS_CONSOLE_FD)
            return source < BIOS_HANDLE_MIN ? EIHNDL : process_files_force_bios(run, destination, source);
        return process_files_force_console(run, source);
    }
    if (destination < 0)
        return EIHNDL;
    if (!process_files_managed(run)) {
        if (destination >= NUMSTD || source < INT16_MIN || source > INT16_MAX)
            return EIHNDL;
        return xforce(destination, source);
    }
    if (source < PROCESS_CONSOLE_FD) {
        if (destination >= NUMSTD || source < BIOS_HANDLE_MIN)
            return EIHNDL;
        return process_files_force_bios(run, destination, source);
    }
    if (source == destination)
        return fs_handle_lookup(source, &file);
    result = process_files_duplicate(run, source, run, destination, INT32_MAX);
    return result < 0 ? result : E_OK;
}


/*
 * ixforce - force a std handle to a non-std handle
 *
 * Arguments:
 *
 *  std - must be a standard handle
 *  h   - must NOT be a standard handle
 */
long ixforce(int std, int h, PD *p)
{
    FTAB *file;
    FS_HANDLE handle;

    if (std == PROCESS_CONSOLE_FD && process_files_managed(p)) {
        if (h < PROCESS_CONSOLE_FD)
            return process_files_force_bios(p, std, h);
        return process_files_force_console(p, h);
    }
    if ((std < 0) || (std >= NUMSTD))   /* validate standard handle */
        return EIHNDL;
    if (!kproc_file_references_allowed(p)) return EACCDN;
    if (process_files_managed(p)) {
        LONG result;
        if (h < PROCESS_CONSOLE_FD) {
            return process_files_force_bios(p,(WORD)std,(WORD)h);
        }
        if (h >= 0 && h < NUMSTD) return EIHNDL;
        result=process_files_duplicate(run,h,p,std,INT16_MAX);
        return result<0?result:E_OK;
    }

    if (PD_UFT(p)[std]>=NUMSTD && fs_sft_busy(PD_UFT(p)[std]-NUMSTD))
        return EACCDN;
    if (h < 0)                  /* if the non-std handle is a BIOS handle, */
        PD_UFT(p)[std] = h;      /* just store it as-is in the PD table */
    else
    {
        if (h < NUMSTD)         /* validate the non-std handle */
            return EIHNDL;

        if (fs_handle_lookup(h, &handle) != E_OK)
            return EIHNDL;
        file = handle.slot;

        /*
         * if the non-std handle is currently mapped to a BIOS handle,
         * store the BIOS handle in the PD table; otherwise store the
         * non-std handle & update the use count
         */
        if (handle.bios)
            PD_UFT(p)[std] = handle.bios;
        else
        {
            PD_UFT(p)[std] = h;
            file->f_use++;
#if !CONF_WITH_FAT_FILE_LIFETIMES
            /* Inheritance does not change the slot owner. Retain a
             * conservative marker until all opens of this identity close:
             * f_use alone cannot distinguish a parent's closed explicit
             * handle from the child's remaining inherited reference. */
            if (file->f_ofd && p != file->f_own)
                file->f_ofd->o_dfd->o_flag |= O_INHERITED;
#endif
        }
    }

    return E_OK;
}


/*
 * xdup - 0x45, duplicate a file handle
 *
 * Arguments:
 *
 *  h  - a PROCESS-local descriptor, or a standard handle on legacy TOS
 *
 * Error returns:
 *     EIHNDL
 *     ENHNDL
 *
 */
long xdup(WORD h)
{
    int i;
    FS_HANDLE source;

    if (process_files_managed(run)) return process_files_duplicate(run,h,run,-1,INT16_MAX);
    if ((h < 0) || (h >= NUMSTD))
        return EIHNDL;          /* legacy TOS only duplicates standard handles */
    if (!kproc_file_references_allowed(run)) return EACCDN;

    if (fs_handle_lookup(h, &source) != E_OK)
        return EIHNDL;

    for (i = 0; i < OPNFILES; i++)      /* find the first free handle */
        if (!sft[i].f_own)
            break;

    if (i == OPNFILES)
        return ENHNDL;          /* no free handles */

    if (!fs_sft_claim(i)) return ENHNDL;
    if (source.slot && source.slot->f_xfs && !xfs_hold_file(source.slot->f_xfs))
        return ENHNDL;
    sft[i].f_xfs = source.slot ? source.slot->f_xfs : NULL;
    sft[i].f_open_mode = source.slot ? source.slot->f_open_mode : 0;
    sft[i].f_own = run;

    sft[i].f_bios = source.bios;
    sft[i].f_ofd = source.slot ? source.slot->f_ofd : NULL;

    sft[i].f_use = 1;

    return i+NUMSTD;            /* return the new handle */
}
