/* Native pTOS ELF dynamic loading. SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef PTOS_DLFCN_H
#define PTOS_DLFCN_H

#ifdef __cplusplus
extern "C" {
#endif
#ifdef __m68k__
#define PTOS_DL_CALL __attribute__((__cdecl__))
#else
#define PTOS_DL_CALL
#endif
#define RTLD_LOCAL 0
#define RTLD_NOW   2

void *PTOS_DL_CALL dlopen(const char *file, int mode);
void *PTOS_DL_CALL dlsym(void *handle, const char *name);
int PTOS_DL_CALL dlclose(void *handle);

/* Check the root image of a retained handle. With a name, also check
 * the ELF definition, its type and (for objects) declared storage size.
 * An unnamed function may be a private callback in an exported table. */
#define PTOS_DL_OBJECT 1
#define PTOS_DL_FUNCTION 2
int PTOS_DL_CALL ptos_dlvalidate(void *handle, const char *name,
                                 const void *address, unsigned long bytes, int type);
#ifdef __cplusplus
}
#endif
#endif
