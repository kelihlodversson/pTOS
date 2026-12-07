/* Saved launch metadata owned by one userspace AES context. */
#ifndef LIBAES_SHELL_STATE_H
#define LIBAES_SHELL_STATE_H
#include "portab.h"
#include "bdosdefs.h"
#define AES_SHELL_PATH 260
#define AES_SHELL_ENV 32768UL
typedef struct {
    char command[AES_SHELL_PATH], tail[128], directory[AES_SHELL_PATH];
    const struct dl_launch_vectors *vectors;
    char *environment;
    ULONG environment_bytes;
    BOOL startup_ready, capture_pending, classic_prg;
    char empty_environment[2];
} AES_SHELL_STATE;
#endif
