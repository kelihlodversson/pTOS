/* GPL-2.0-or-later. */
#ifndef VFS_ENCODING_H
#define VFS_ENCODING_H
#include "vfs_utf8.h"
LONG vfs_atari_to_utf8(const char *,char *,ULONG);
LONG vfs_utf8_to_atari(const char *,char *,ULONG);
#endif
