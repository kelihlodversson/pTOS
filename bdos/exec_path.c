/* Copyright (C) 2026 The pTOS development team.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "emutos.h"
#include "exec_path.h"
#include "bdosstub.h"
#include "gemerror.h"
#include "string.h"
#include "vfs_path.h"

LONG exec_qualify_path(const char *path, char *out, ULONG capacity, DISK_ERROR *error)
{
    char directory[MAXPATHLEN];
    const char *cwd = directory;
    WORD drive;
    ULONG used = 3, n, i;
    LONG rc;

    if (capacity < 4) return ERANGE;
    rc = vfs_path_check(path);
    if (rc < 0) return rc;
    drive = vfs_path_drive(PD_CURDRV(run), &path);
    if (drive < 0) return drive;
    out[0] = 'A' + drive; out[1] = ':'; out[2] = '\\';
    if (vfs_separator(*path)) path = vfs_skip_separators(path);
    else {
        rc = DISK_CALL_ERROR(xgetdir(directory, drive + 1), error);
        if (rc < 0) return rc;
        cwd = vfs_skip_separators(cwd);
        n = strlen(cwd);
        if (n && n >= capacity - used - 1) return ERANGE;
        memcpy(out + used, cwd, n); used += n;
        if (n && !vfs_separator(out[used - 1])) out[used++] = '\\';
    }
    n = strlen(path);
    if (n >= capacity - used) return ERANGE;
    memcpy(out + used, path, n + 1);
    for (i = 2; i < used + n; i++) if (vfs_separator(out[i])) out[i] = '\\';
    return E_OK;
}
