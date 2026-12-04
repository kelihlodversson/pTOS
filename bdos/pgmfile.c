/* An executable reader spans format detection, sizing and loading. */
#include "emutos.h"
#include "pgmfile.h"
#include "bdosstub.h"
#include "gemerror.h"
#include "xfs.h"
#if CONF_WITH_PROCESS_FILES
#include "process_files.h"
#endif

LONG pgm_file_open(char *path, PGM_FILE *out)
{
    return xfs_open_description(path, RO_MODE, 0, FALSE, out);
}

LONG pgm_file_read(PGM_FILE file, ULONG offset, void *buffer, LONG len)
{
    if (offset > INT32_MAX || len < 0)
        return EPLFMT;
    return xfs_read_at(file, offset, buffer, len);
}

#if CONF_WITH_ELF_SHARED
LONG pgm_file_size(PGM_FILE file)
{
    ULONG size;
    LONG rc = xfs_backing_size(file, &size);
    if (rc < 0) return rc;
    return size > INT32_MAX ? ERANGE : (LONG)size;
}
#endif

LONG pgm_file_close(PGM_FILE file, DISK_ERROR *error)
{
    (void)error;
    return xfs_close_file(file);
}
