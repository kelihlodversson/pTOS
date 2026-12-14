/* Process snapshots for the read-only proc filesystem. GPL-2.0-or-later. */
#ifndef PTOS_PROCFS_H
#define PTOS_PROCFS_H

#include "portab.h"

typedef struct {
    ULONG pid, tid;
    UQUAD process, thread;
} PROCFS_ID;

/* A zero PID or TID selects the caller for exact lookup. For enumeration
 * the identity number is an exclusive cursor. Results contain no borrows. */
LONG kproc_procfs_process(PROCFS_ID *, BOOL next, char name[33]);
LONG kproc_procfs_thread(PROCFS_ID *, BOOL next, const char **state);
void procfs_init(void);

#endif
