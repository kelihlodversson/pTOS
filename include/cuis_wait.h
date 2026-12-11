/* Native CUIS input registration, wait and commit used by GEM libraries. */
#ifndef PTOS_CUIS_WAIT_H
#define PTOS_CUIS_WAIT_H
#include "native_fd_abi.h"
#include "cuis_poll.h"
#include "fpoll_abi.h"
#include "gemerror.h"

typedef UQUAD (*cuis_gemdos_call)(ULONG function, UQUAD, UQUAD, UQUAD, UQUAD);

static __inline__ LONG cuis_wait(cuis_gemdos_call gemdos, LONG fd, LONG session, CUIS_POLL_REQUEST *request,
                                 CUIS_POLL_RESULT *record, BOOL sample)
{
    PTOS_BOUND_POLLFD descriptor = {{fd,PTOS_POLLIN,0},0};
    CUIS_POLL_COMMIT commit = {0,(uintptr_t)record};
    BOOL immediate = (request->events & CUIS_READY_TIMER) && !request->milliseconds;
    ULONG timeout = sample || immediate ? 0 : 0xffffffffUL;
    LONG result;

    if (fd < 0) return fd;
    if (session < 0) return EACCDN;
    request->size = sizeof(*request);
    request->session = (ULONG)session + 1;
    result = (LONG)gemdos(GEMDOS_FCNTL32,fd,(uintptr_t)request,CUIS_FD_ARM,0);
    if (result < 0) return result;
    descriptor.binding = request->binding;
    commit.generation = request->generation;
    if (!descriptor.binding || !commit.generation) {
        result = EACCDN;
        goto disarm;
    }
    if (immediate && !request->window_events && !(request->initial_events & ~CUIS_READY_TIMER) &&
        (LONG)gemdos(0xff,0,0,0,0) != E_OK) {
        result = EACCDN;
        goto disarm;
    }
    for (;;) {
        result = (LONG)gemdos(GEMDOS_FPOLL_TIME64,(uintptr_t)&descriptor,
                             PTOS_POLL_BINDINGS | 1U,timeout,timeout);
        if (result < 0) break;
        if (descriptor.pollfd.revents & (PTOS_POLLERR | PTOS_POLLHUP | PTOS_POLLNVAL)) {
            result = EACCDN;
            break;
        }
        if (descriptor.pollfd.revents & PTOS_POLLIN) {
            result = (LONG)gemdos(GEMDOS_FCNTL32,fd,(uintptr_t)&commit,CUIS_FD_COMMIT,0);
            if (result == sizeof(*record))
                return record->generation == commit.generation ? (LONG)record->events : EACCDN;
            if (result != EAGAIN) break;
        }
        if (sample || immediate) {
            result = sample ? E_OK : EACCDN;
            break;
        }
    }
disarm:
    (void)gemdos(GEMDOS_FCNTL32,fd,(uintptr_t)&commit.generation,CUIS_FD_DISARM,0);
    return result <= 0 ? result : EACCDN;
}
#endif
