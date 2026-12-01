/* Shared GEMDOS path syntax. GPL version 2 or later. */
#ifndef VFS_PATH_H
#define VFS_PATH_H

#include "portab.h"
#include "gemerror.h"

#define VFS_PATH_MAX 1024   /* bytes including the NUL */
#define VFS_NAME_MAX (255 * 3 + 1) /* UTF-8 bytes for 255 UTF-16 code units, plus NUL */

static inline BOOL vfs_separator(char c)
{
    return c == '\\' || c == '/';
}

static inline const char *vfs_skip_separators(const char *path)
{
    while (vfs_separator(*path))
        path++;
    return path;
}

static inline const char *vfs_component_end(const char *path)
{
    while (*path && !vfs_separator(*path))
        path++;
    return path;
}

static inline BOOL vfs_has_drive(const char *path)
{
    return *path && path[1] == ':';
}

static inline WORD vfs_path_drive(WORD active, const char **path)
{
    if (vfs_has_drive(*path)) {
        int c = (UBYTE)**path;

        if (c >= 'a' && c <= 'z')
            c -= 'a' - 'A';
        active = c - 'A';
        *path += 2;
    }
    return active >= 0 && active < BLKDEVNUM ? active : EDRIVE;
}

static inline LONG vfs_path_check(const char *path)
{
    unsigned n;

    for (n = 0; n < VFS_PATH_MAX; n++)
        if (!path[n])
            return E_OK;
    return ERANGE;
}

#endif
