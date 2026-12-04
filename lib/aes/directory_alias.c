/* SDK directory bindings keep the removed MiNT traps out of libaes. */
#include <mint/mintbind.h>
#include "directory_alias.h"

long aes_open_alias(const char *path)
{
    return Dopendir(path, 1);
}

long aes_close_alias(long handle)
{
    return Dclosedir(handle);
}

long aes_read_alias(long handle, char *name)
{
    XATTR attr;
    long rc, status;
    do {
        rc = Dxreaddir(13, handle, name, &attr, &status);
    } while (!rc && status < 0);
    return rc ? rc : attr.st_attr;
}
