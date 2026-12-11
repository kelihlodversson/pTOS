#ifndef PROCESS_FD_H
#define PROCESS_FD_H

#include "fs_close.h"
#include "process_observer.h"

#if CONF_WITH_FPOLL_TIME64
struct process_file;
struct _pd;
/* The SFT reference pins an exact anonymous description across callbacks. */
typedef struct {
    FS_FILE_REFERENCE file;
    struct process_file *description;
    UQUAD generation;
    LONG descriptor;
} PROCESS_FD_BINDING;

LONG xpfdopen(void);
LONG process_fd_pin(LONG descriptor, PROCESS_FD_BINDING *);
void process_fd_unpin(PROCESS_FD_BINDING *);
PROCESS_OBSERVER *process_fd_observer(const PROCESS_FD_BINDING *); /* borrowed while pinned */
void process_fd_close_exact(struct _pd *, const PROCESS_FD_BINDING *);
LONG process_fd_bind_begin(LONG descriptor, PROCESS_FD_BINDING *);
LONG process_fd_publish(PROCESS_FD_BINDING *, PROCESS_OBSERVER **, void **);
void process_fd_bind_end(PROCESS_FD_BINDING *);
#endif

#endif
