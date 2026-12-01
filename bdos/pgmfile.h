/* Internal reader for an executable and its interpreter. */
#ifndef PGMFILE_H
#define PGMFILE_H
#include "fs.h"

#if CONF_WITH_XFS
typedef struct xfs_file *PGM_FILE;
#elif CONF_WITH_MMAP
#include "fileback.h"
typedef FILE_BACKING *PGM_FILE;
#else
typedef FH PGM_FILE;
#endif

LONG pgm_file_open(char *path, PGM_FILE *out);
LONG pgm_file_read(PGM_FILE file, ULONG offset, void *buffer, LONG len);
LONG pgm_file_size(PGM_FILE file);
LONG pgm_file_close(PGM_FILE file, DISK_ERROR *error);
#endif
