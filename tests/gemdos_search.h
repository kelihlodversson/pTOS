#ifndef TEST_GEMDOS_SEARCH_H
#define TEST_GEMDOS_SEARCH_H

#include <mint/osbind.h>

/* Exercise the kernel-owned DTA search. The native pt/libc compatibility
 * functions keep their own per-process directory handles. */
static inline long gemdos_fsfirst(const char *path, short attr)
{
    return (long)trap_1_wlw((short)0x4e, (long)path, attr);
}

static inline long gemdos_fsnext(void)
{
    return (long)trap_1_w((short)0x4f);
}

#endif
