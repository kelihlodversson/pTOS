/* Boot-configured filesystem defaults. GPL-2.0-or-later. */
#ifndef PTOS_FS_DEFAULTS_H
#define PTOS_FS_DEFAULTS_H

#include "portab.h"

#define FS_DEFAULT_UID        0x01
#define FS_DEFAULT_GID        0x02
#define FS_DEFAULT_FILE_MODE  0x04
#define FS_DEFAULT_DIR_MODE   0x08
#define FS_DEFAULT_ROOT_MODE  0x10

typedef struct {
    UWORD present;
    UWORD uid, gid;
    UWORD file_mode, dir_mode, root_mode;
} PTOS_FS_DEFAULTS;

#endif
