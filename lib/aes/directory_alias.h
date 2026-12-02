/* Short-name enumeration with attributes for AES directory consumers. */
#ifndef LIBAES_DIRECTORY_ALIAS_H
#define LIBAES_DIRECTORY_ALIAS_H
#include "directory.h"
#include "transport.h"

static inline LONG aes_read_alias(LONG handle, char *name)
{
    GEMDOS_XATTR attr;
    LONG rc, status;
    do {
        rc = (LONG)aes_gemdos_call5(GEMDOS_DXREADDIR, LEN_ZFNAME, handle,
                     (uintptr_t)name, (uintptr_t)&attr, (uintptr_t)&status);
    } while (!rc && status < 0);
    return rc ? rc : attr.attr;
}
#endif
