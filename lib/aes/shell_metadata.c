/* Standard GEM desktop-default and clipboard metadata, shared across clients.
 * Copyright (C) 2026 The pTOS development team. GPL version 2 or later. */
#include "libaes.h"
#include "application.h"
#include "runtime_state.h"
#include "gemerror.h"
#include "string.h"

/* Classic AES bounds include the terminating NUL. Keep the default
 * command and directory in one record. */
#define DEFAULT_COMMAND_BYTES 13
#define DEFAULT_DIRECTORY_BYTES 114
#define SCRAP_PATH_BYTES 128
typedef struct {
    char command[DEFAULT_COMMAND_BYTES];
    char directory[DEFAULT_DIRECTORY_BYTES];
} DEFAULT_DESKTOP;

static ULONG string_bytes(const char *text, ULONG capacity)
{
    ULONG i;
    if (text)
        for (i = 0; i < capacity; i++)
            if (!text[i]) return i+1;
    return 0;
}

static BOOL copy_string(char *dest, const char *source, ULONG capacity)
{
    ULONG bytes = string_bytes(source,capacity);
    if (!bytes) return FALSE;
    memcpy(dest,source,bytes);
    return TRUE;
}

static BOOL read_record(AESGLOBAL *global, const char *path, void *data, LONG bytes)
{
    LONG size;
    if (aes_application_session(global) < 0) return FALSE;
    size = aes_state_read(path,data,bytes);
    return size == 0 || size >= bytes;
}

void mt_shel_rdef(char *command, char *directory, AESGLOBAL *global)
{
    DEFAULT_DESKTOP staged = { { 0 }, { 0 } };
    if (!command || !directory ||
        !read_record(global,AES_DEFAULT_FILE,&staged,sizeof(staged)) ||
        !string_bytes(staged.command,sizeof(staged.command)) ||
        !string_bytes(staged.directory,sizeof(staged.directory))) return;
    strcpy(command,staged.command);
    strcpy(directory,staged.directory);
}


void mt_shel_wdef(const char *command, const char *directory, AESGLOBAL *global)
{
    DEFAULT_DESKTOP staged = { { 0 }, { 0 } };
    LONG session = aes_application_session(global);
    if (session < 0 || !copy_string(staged.command,command,sizeof(staged.command)) ||
        !copy_string(staged.directory,directory,sizeof(staged.directory))) return;
    (void)aes_state_write(AES_DEFAULT_FILE,&staged,sizeof(staged));
}


short mt_scrp_read(char *path, AESGLOBAL *global)
{
    char staged[SCRAP_PATH_BYTES] = { 0 };
    if (!path || !read_record(global,AES_SCRAP_FILE,staged,sizeof(staged)) ||
        !string_bytes(staged,sizeof(staged))) return 0;
    strcpy(path,staged);
    /* Atari TOS succeeds even for an empty path and never probes the disk. */
    return 1;
}


short mt_scrp_write(const char *path, AESGLOBAL *global)
{
    char staged[SCRAP_PATH_BYTES] = { 0 };
    LONG session = aes_application_session(global);
    if (session < 0 || !copy_string(staged,path,sizeof(staged))) return 0;
    return aes_state_write(AES_SCRAP_FILE,staged,sizeof(staged)) == E_OK;
}
