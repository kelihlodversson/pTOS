#ifndef PROCESS_FD_H
#define PROCESS_FD_H

#include "fs_close.h"
#include "process_observer.h"

#if CONF_WITH_FPOLL_TIME64
/* The SFT reference pins the exact empty description across loader callbacks. */
typedef struct {
    FS_FILE_REFERENCE file;
    UQUAD generation;
    WORD descriptor;
} PROCESS_FD_BINDING;

LONG xpfdopen(void);
LONG process_fd_bind_begin(WORD descriptor, PROCESS_FD_BINDING *);
LONG process_fd_publish(PROCESS_FD_BINDING *, PROCESS_OBSERVER **, void **);
void process_fd_bind_end(PROCESS_FD_BINDING *);
#endif

#endif
