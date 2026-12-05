/* Standard shared desktop shell context, with classic and AES4 size semantics.
 * Copyright (C) 2026 The pTOS development team. GPL version 2 or later. */
#include "libaes.h"
#include "application.h"
#include "runtime_state.h"
#include "resource_context.h"
#include "gemerror.h"
#include "string.h"
#define SHELL_INITIAL_BYTES 4192

short mt_shel_get(char *buffer, short length, AESGLOBAL *global)
{
    LONG size, bytes, copied;
    char *staged = NULL;
    if (aes_application_session(global) < 0 || length < SHEL_BUFSIZE || (length > 0 && !buffer)) return 0;
    if (!length) return 1;
    if (length > 0) {
        staged = aes_temporary_alloc(length,global);
        if (!staged) return 0;
    }
    size = aes_state_read(AES_SHELL_FILE,staged,length > 0 ? length : 0);
    if (size >= 0 && length > 0) {
        copied = length < size ? length : size;
        bytes = size > SHELL_INITIAL_BYTES ? size : SHELL_INITIAL_BYTES;
        if (bytes > length) bytes = length;
        if (copied < bytes) memset(staged + copied,0,bytes - copied);
        memcpy(buffer,staged,bytes);
    }
    if (staged) (void)aes_resource_discard(staged);
    if (size < 0) return 0;
    if (length != SHEL_BUFSIZE) return 1;
    return size < SHELL_INITIAL_BYTES ? SHELL_INITIAL_BYTES : size;
}

short mt_shel_put(const char *buffer, short length, AESGLOBAL *global)
{
    if (aes_application_session(global) < 0 || length < 0 || (length && !buffer)) return 0;
    if (!length) return 1;
    return aes_state_write(AES_SHELL_FILE,buffer,length) == E_OK;
}
