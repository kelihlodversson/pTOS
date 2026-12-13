/* Native CUIS input registration, wait and commit used by GEM libraries. */
#ifndef PTOS_CUIS_WAIT_H
#define PTOS_CUIS_WAIT_H
#include "native_fd_abi.h"
#include "cuis_poll.h"
#include "fpoll_abi.h"
#include "gemerror.h"

typedef UQUAD (*cuis_gemdos_call)(ULONG function, UQUAD, UQUAD, UQUAD, UQUAD);

/* Slot zero belongs to CUIS. A zero result can also indicate readiness in
 * the other slots, which retain their Fpoll_time64 revents. If a finite
 * wait races with CUIS readiness, EAGAIN allows its caller to re-arm using
 * the original deadline. */
static __inline__ LONG cuis_wait_sources(cuis_gemdos_call gemdos, LONG fd, LONG session,
                                        CUIS_POLL_REQUEST *request, const CUIS_POLL_REQUEST64 *extended,
                                        CUIS_POLL_RESULT *record, PTOS_BOUND_POLLFD *descriptors,
                                        ULONG count, QUAD timeout)
{
    CUIS_POLL_COMMIT commit = {0,(uintptr_t)record};
    BOOL immediate = (request->events & CUIS_READY_TIMER) &&
        !(extended ? extended->milliseconds : request->milliseconds);
    BOOL sample = timeout == 0;
    BOOL external;
    LONG result;

    if (!count || count > PTOS_POLL_MAX || timeout < -1) return EINVAL;
    descriptors[0] = (PTOS_BOUND_POLLFD){{-1,PTOS_POLLIN,0},0};
    if (request->events) {
        if (fd < 0) return fd;
        if (session < 0) return EACCDN;
        request->size = extended ? sizeof(*extended) : sizeof(*request);
        request->session = (ULONG)session + 1;
        result = (LONG)gemdos(GEMDOS_FCNTL32,fd,(uintptr_t)request,extended ? CUIS_FD_ARM64 : CUIS_FD_ARM,0);
        if (result < 0) return result;
        descriptors[0].pollfd.fd = fd;
        descriptors[0].binding = request->binding;
        commit.generation = request->generation;
        if (!request->binding || !commit.generation) {
            result = EACCDN;
            goto disarm;
        }
    }
    if (immediate && !request->window_events && !(request->initial_events & ~CUIS_READY_TIMER) &&
        (LONG)gemdos(0xff,0,0,0,0) != E_OK) {
        result = EACCDN;
        goto disarm;
    }
    if (immediate) timeout = 0;
    for (;;) {
        UWORD cuis_ready;
        result = (LONG)gemdos(GEMDOS_FPOLL_TIME64,(uintptr_t)descriptors,
                             PTOS_POLL_BINDINGS | count,(UQUAD)timeout >> 32,(ULONG)timeout);
        if (result < 0) break;
        cuis_ready = descriptors[0].pollfd.revents;
        external = result > (cuis_ready != 0);
        if (cuis_ready & (PTOS_POLLERR | PTOS_POLLHUP | PTOS_POLLNVAL)) {
            result = EACCDN;
            break;
        }
        if (cuis_ready & PTOS_POLLIN) {
            result = (LONG)gemdos(GEMDOS_FCNTL32,fd,(uintptr_t)&commit,CUIS_FD_COMMIT,0);
            if (result == sizeof(*record))
                return record->generation == commit.generation ? (LONG)record->events : EACCDN;
            if (result != EAGAIN) break;
        }
        if (external || !timeout || !result) {
            result = immediate && !sample && !external ? EACCDN : E_OK;
            break;
        }
        if (timeout > 0) break;
    }
disarm:
    if (request->events)
        (void)gemdos(GEMDOS_FCNTL32,fd,(uintptr_t)&commit.generation,CUIS_FD_DISARM,0);
    return result <= 0 ? result : EACCDN;
}

static __inline__ LONG cuis_wait_merged(cuis_gemdos_call gemdos, LONG fd, LONG session,
                                       CUIS_POLL_REQUEST *request, CUIS_POLL_RESULT *record,
                                       PTOS_BOUND_POLLFD *descriptors, ULONG count, QUAD timeout)
{
    return cuis_wait_sources(gemdos,fd,session,request,NULL,record,descriptors,count,timeout);
}

static __inline__ LONG cuis_wait(cuis_gemdos_call gemdos, LONG fd, LONG session, CUIS_POLL_REQUEST *request,
                                 CUIS_POLL_RESULT *record, BOOL sample)
{
    PTOS_BOUND_POLLFD descriptor;
    if (!request->events) return EINVAL;
    return cuis_wait_merged(gemdos,fd,session,request,record,&descriptor,1,sample ? 0 : -1);
}
#endif
