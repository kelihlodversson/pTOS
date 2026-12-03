/* Pathname launches by native ELF regression fixtures. */
#ifndef TEST_LAUNCH_H
#define TEST_LAUNCH_H

#include <mint/osbind.h>

static inline long test_launch_env(short mode, const char *path, const char *arg,
                                   char *const envp[])
{
    char *args[] = { (char *)path, (char *)arg, 0 };
    return Pexecve(mode, path, args, envp);
}

static inline long test_launch(short mode, const char *path, const char *arg)
{
    extern char **environ;
    return test_launch_env(mode, path, arg, environ);
}

#endif
