/* SDK entry role and libc interfaces used by native ELF boot fixtures. */
#ifndef PTOS_TEST_ELF_CLIENT_H
#define PTOS_TEST_ELF_CLIENT_H
#include <stddef.h>
#include <stdint.h>
#include "../lib/entry_role.h"
#include "../lib/pt-libc/include/sys/auxv.h"

struct _dta;
struct _dta *Fgetdta(void);
void Fsetdta(void *);
long Fsfirst(const char *, short);
long Fsnext(void);
extern char **environ;
extern struct basep *_base;
int atexit(void (*function)(void));
void exit(int status) __attribute__((noreturn));
void _Exit(int status) __attribute__((noreturn));
#endif
