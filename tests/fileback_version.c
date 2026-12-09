/* A provider can change during I/O even when its size stays constant. */
#include "emutos.h"
#include "fs.h"
#undef DISK_CALL
#define DISK_CALL(call) (call) /* This fixture reports I/O errors by return value. */
#include "../bdos/fileback.c"

static UQUAD version;
static unsigned reads;
static BOOL missing_key, change_on_read, short_read;

void xfs_backing_key(const XFS_FILE *file, const void **identity, UQUAD *generation)
{
    *identity = missing_key ? NULL : file;
    *generation = version;
}

LONG xfs_read_at(const XFS_FILE *file, ULONG offset, void *buffer, LONG size)
{
    (void)file;
    (void)offset;
    reads++;
    memset(buffer, 7, size);
    if (change_on_read)
        version++;
    return short_read ? size - 1 : size;
}

long ixlseek(OFD *file, long offset)
{
    (void)file;
    (void)offset;
    return EREADF;
}

long ixread(OFD *file, long count, void *buffer)
{
    (void)file;
    (void)count;
    (void)buffer;
    return EREADF;
}

#if CONF_WITH_MMAP
BOOL xfs_shared_supported(const XFS_FILE *file) { (void)file; return FALSE; }
LONG xfs_backing_size(const XFS_FILE *file, ULONG *size)
{
    (void)file;
    (void)size;
    return EREADF;
}
#endif

int main(void)
{
    XFS_FILE file = {0};
    FILE_BACKING backing = {0};
    UBYTE buffer[16];

    backing.description = &file;
    backing.identity = &file;
    backing.size = sizeof(buffer);
    backing.versioned = TRUE;
    if (fileback_read_image(&backing, 0, buffer, sizeof(buffer)) != E_OK || reads != 1)
        return 1;
    short_read = TRUE;
    if (fileback_read_image(&backing, 0, buffer, sizeof(buffer)) != EREADF || reads != 2)
        return 2;
    short_read = FALSE;
    change_on_read = TRUE;
    if (fileback_read(&backing, 0, buffer, sizeof(buffer)) != EREADF || reads != 3)
        return 3;
    if (fileback_read(&backing, 0, buffer, sizeof(buffer)) != EREADF || reads != 3)
        return 4;
    version = 0;
    missing_key = TRUE;
    if (fileback_read_image(&backing, 0, buffer, sizeof(buffer)) != EREADF || reads != 3)
        return 5;
    return 0;
}
