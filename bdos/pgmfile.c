/* An executable reader spans format detection, sizing and loading. */
#include "emutos.h"
#include "pgmfile.h"
#include "bdosstub.h"
#include "gemerror.h"
#if CONF_WITH_XFS
#include "xfs.h"
#endif
#if CONF_WITH_PROCESS_FILES
#include "process_files.h"
#endif

LONG pgm_file_open(char *path, PGM_FILE *out)
{
#if CONF_WITH_XFS
    return xfs_open_description(path, RO_MODE, 0, FALSE, out);
#else
    LONG h = xopen(path, RO_MODE);

    if (h < 0)
        return h;
#if CONF_WITH_MMAP
    {
        FS_CLOSE_REPORT report;
        LONG rc = fileback_get(h, out);
        LONG closed;
#if CONF_WITH_PROCESS_FILES
        if (process_files_managed(run))
            closed = process_files_close(run, (WORD)h, TRUE, &report);
        else
#endif
            closed = fs_close_bounded((WORD)h, TRUE, &report);
        if (!rc && closed < 0) {
            fileback_put(*out);
            *out = NULL;
            rc = closed;
        }
        if (report.first_disk_error) {
            errcode = report.error;
            rwerr = report.first_rw;
            errdrv = report.first_drive;
            longjmp(errbuf, 1);
        }
        return rc;
    }
#else
    *out = (FH)h;
    return E_OK;
#endif
#endif
}

LONG pgm_file_read(PGM_FILE file, ULONG offset, void *buffer, LONG len)
{
    if (offset > INT32_MAX || len < 0)
        return EPLFMT;
#if CONF_WITH_XFS
    return xfs_read_at(file, offset, buffer, len);
#elif CONF_WITH_MMAP
    return fileback_read_at(file, offset, buffer, len);
#else
    {
        LONG rc = xlseek((LONG)offset, file, 0);
        return rc < 0 ? rc : xread(file, len, buffer);
    }
#endif
}

#if CONF_WITH_ELF_SHARED
LONG pgm_file_size(PGM_FILE file)
{
#if CONF_WITH_XFS
    ULONG size;
    LONG rc = xfs_backing_size(file, &size);
    if (rc < 0) return rc;
    return size > INT32_MAX ? ERANGE : (LONG)size;
#elif CONF_WITH_MMAP
    return (LONG)fileback_size(file);
#else
    return xlseek(0, file, 2);
#endif
}
#endif

LONG pgm_file_close(PGM_FILE file, DISK_ERROR *error)
{
#if CONF_WITH_XFS
    (void)error;
    return xfs_close_file(file);
#elif CONF_WITH_MMAP
    (void)error;
    fileback_put(file);
    return E_OK;
#elif CONF_WITH_BINFMT || CONF_WITH_ELF_SHARED
    return kdos_fclose_error(file, error);
#else
    (void)error;
    return xclose(file);
#endif
}
