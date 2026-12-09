/* Retained regular files used for positioned reads and private mappings. */
#ifndef FILEBACK_H
#define FILEBACK_H
#include "portab.h"
#if CONF_WITH_MMAP
struct xfs_file;
#include <aspace_types.h>
#endif
typedef struct file_backing FILE_BACKING;
LONG fileback_get(LONG handle, FILE_BACKING **out);
#if CONF_WITH_MMAP
/* A backing for an open XFS description without a GEMDOS handle, so a
 * program loader can retain the file identity past its own read handle. */
LONG fileback_get_description(struct xfs_file *description, FILE_BACKING **out);
#endif
void fileback_hold(FILE_BACKING *backing);
BOOL fileback_try_hold(FILE_BACKING *backing);
void fileback_put(FILE_BACKING *backing);
void fileback_put_page(FILE_BACKING *backing);
ULONG fileback_size(const FILE_BACKING *backing);
LONG fileback_read_at(FILE_BACKING *, ULONG offset, void *buffer, LONG size);
LONG fileback_read(FILE_BACKING *backing, ULONG offset, void *buffer, ULONG size);
/* Whether the file still has the identity and version the backing was
 * acquired with; image mappings must not mix bytes across mutations. */
BOOL fileback_current(const FILE_BACKING *backing);
void fileback_changed(void *dfd);
void fileback_reap(void);
#if CONF_WITH_MMAP
LONG fileback_get_shared(LONG handle, BOOL write, FILE_BACKING **out);
BOOL fileback_is_shared(const FILE_BACKING *backing);
BOOL fileback_shared_writable(const FILE_BACKING *backing);
LONG fileback_shared_page(FILE_BACKING *, ULONG offset, BOOL write, PADDR *);
BOOL fileback_hole(FILE_BACKING *, ULONG offset, ULONG length);
const void *fileback_identity(const FILE_BACKING *);
BOOL fileback_matches(const FILE_BACKING *, const void *identity);
BOOL fileback_in_live_range(const FILE_BACKING *, ULONG offset);
#endif
LONG fileback_barrier(void);
#if CONF_WITH_X86_64_MEMTEST
void fileback_test_fail_reads(FILE_BACKING *backing);
#endif
#if CONF_WITH_PRIVATE_CLONE_TEST
ULONG fileback_test_count(BOOL references); /* read-only, no reap/retain */
ULONG fileback_test_orphan_ofd_refs(void);
#endif
#endif
