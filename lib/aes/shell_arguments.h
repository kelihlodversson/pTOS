/* Translate the standard GEM shell inputs to vectors. */
#ifndef LIBAES_SHELL_ARGUMENTS_H
#define LIBAES_SHELL_ARGUMENTS_H
#include "libaes.h"
typedef struct {
    const char *const *argv, *const *envp;
    void *storage;
    const UBYTE *va_startve;
    size_t va_startve_size;
    char classic_tail[128];
} SHELL_ARGUMENTS;
BOOL aes_shell_arguments(const char *path, const char *tail, BOOL parse, BOOL terminal,
                         const char *environment, SHELL_ARGUMENTS *out, AESGLOBAL *global);
BOOL aes_shell_vector_message(const char *path, const char *const *argv,
                              SHELL_ARGUMENTS *out, AESGLOBAL *global);
const char *const *aes_shell_environ(void);
#endif
