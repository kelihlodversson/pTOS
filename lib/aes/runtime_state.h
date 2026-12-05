/* Boot-scoped AES records in ordinary FreeMiNT RAM files. GPL-2.0-or-later. */
#ifndef LIBAES_RUNTIME_STATE_H
#define LIBAES_RUNTIME_STATE_H

#include "directory.h"
#include "gemerror.h"
#include "transport.h"
#include "volumefs.h"

#define AES_RAM_DIR VOLUMEFS_RAM_PATH
#define AES_SHELL_FILE AES_RAM_DIR "\\AESBUF.DAT"
#define AES_DEFAULT_FILE AES_RAM_DIR "\\AESDEF.DAT"
#define AES_SCRAP_FILE AES_RAM_DIR "\\AESSCRP.DAT"
#define AES_COLOUR_FILE AES_RAM_DIR "\\AESCLR.DAT"
#define AES_STATE_LIMIT 32767
#define AES_STATE_TRIES 32

static inline LONG aes_state_open(const char *path, BOOL write)
{
    GEMDOS_FS_INFORMATION info;
    LONG fd;
    WORD tries;
    WORD mode = 0x2080 | (write ? 0x0212 : 0x20); /* CLOFORK/NOINHERIT and MiNT deny-share. */

    fd = (LONG)aes_gemdos_call(GEMDOS_DCNTL,GEMDOS_FS_INFO,(uintptr_t)AES_RAM_DIR,(uintptr_t)&info);
    if (fd < 0) return fd;
    if (info.type != GEMDOS_FS_RAMFS) return EINVFN;
    for (tries = 0; tries < AES_STATE_TRIES; tries++) {
        fd = (LONG)aes_gemdos_call(0x3d,(uintptr_t)path,mode,0);
        if (fd != EACCDN || aes_process_call(0xff) != E_OK) break;
    }
    return fd;
}

static inline LONG aes_state_close(LONG fd, LONG result)
{
    LONG closed = (LONG)aes_gemdos_call(0x3e,fd,0,0);
    return result < 0 || !closed ? result : closed;
}

/* The opened description excludes writers for the size and data reads. */
static inline LONG aes_state_read_file(LONG fd, void *data, LONG limit)
{
    LONG size = (LONG)aes_gemdos_call(0x42,0,fd,2);
    LONG actual, result;

    if (size <= 0) return size;
    if (size > AES_STATE_LIMIT) return ERANGE;
    if (!limit) return size;
    actual = size < limit ? size : limit;
    result = (LONG)aes_gemdos_call(0x42,0,fd,0);
    if (result != E_OK) return result;
    result = (LONG)aes_gemdos_call(0x3f,fd,actual,(uintptr_t)data);
    return result < 0 ? result : result == actual ? size : EREADF;
}

static inline LONG aes_state_read(const char *path, void *data, LONG limit)
{
    LONG fd = aes_state_open(path,FALSE);
    if (fd == EFILNF) return 0;
    return fd < 0 ? fd : aes_state_close(fd,aes_state_read_file(fd,data,limit));
}

static inline LONG aes_state_write_file(LONG fd, const void *data, LONG length)
{
    LONG result = (LONG)aes_gemdos_call(0x42,0,fd,0);
    if (result != E_OK) return result;
    result = (LONG)aes_gemdos_call(0x40,fd,length,(uintptr_t)data);
    return result < 0 ? result : result == length ? E_OK : EWRITF;
}

static inline LONG aes_state_write(const char *path, const void *data, LONG length)
{
    LONG fd = aes_state_open(path,TRUE);
    return fd < 0 ? fd : aes_state_close(fd,aes_state_write_file(fd,data,length));
}

#endif
