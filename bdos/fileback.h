/* Retained regular files used for positioned reads and private mappings. */
#ifndef FILEBACK_H
#define FILEBACK_H
#include "portab.h"
typedef struct file_backing FILE_BACKING;
LONG fileback_get(LONG handle, FILE_BACKING **out);
void fileback_hold(FILE_BACKING *backing);
BOOL fileback_try_hold(FILE_BACKING *backing);
void fileback_put(FILE_BACKING *backing);
ULONG fileback_size(const FILE_BACKING *backing);
LONG fileback_read_at(FILE_BACKING *, ULONG offset, void *buffer, LONG size);
LONG fileback_read(FILE_BACKING *backing, ULONG offset, void *buffer, ULONG size);
void fileback_changed(void *dfd);
void fileback_reap(void);
LONG fileback_barrier(void);
#if CONF_WITH_X86_64_MEMTEST
void fileback_test_fail_reads(FILE_BACKING *backing);
#endif
#if CONF_WITH_PRIVATE_CLONE_TEST
ULONG fileback_test_count(BOOL references); /* read-only, no reap/retain */
ULONG fileback_test_orphan_ofd_refs(void);
#endif
#endif
