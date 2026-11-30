/* Stateless transport. Explicit contexts close their sessions; kernel exit
 * remains authoritative for faults, _Exit and omitted appl_exit calls. */
#include "native_bindings.h"
#include "gemerror.h"
#include "transport.h"

LONG aes_session_open(void)
{
    return cuis_call(CUIS_SESSION_START, 0);
}
LONG aes_session_query(LONG handle)
{
    return cuis_call(CUIS_SESSION_QUERY, handle);
}
LONG aes_session_close(LONG handle)
{
    return cuis_call(CUIS_SESSION_END, handle);
}

#include "fpoll_abi.h"

LONG aes_poll_clock(LONG fd)
{
    ULONG ticks;
    LONG result = (LONG)aes_gemdos_call(0x104,fd,(uintptr_t)&ticks,CUIS_FD_CLOCK);
    return result < 0 ? result : (LONG)ticks;
}

LONG aes_poll_wait(LONG fd, CUIS_POLL_REQUEST *request, CUIS_POLL_RESULT *record)
{
    PTOS_POLLFD descriptor = { fd, PTOS_POLLIN, 0 };
    LONG result;
    BOOL immediate = (request->events & CUIS_READY_TIMER) && !request->milliseconds;
    ULONG timeout = immediate ? 0 : 0xffffffffUL;

    request->size = sizeof(*request);
    result = (LONG)aes_gemdos_call(0x104,fd,(uintptr_t)request,CUIS_FD_ARM);
    if (result < 0) return result;
    if (immediate && !request->window_events && !(request->initial_events & ~CUIS_READY_TIMER) &&
        aes_process_call(0xff) != E_OK) {
        result = EACCDN;
        goto disarm;
    }
    for (;;) {
        /* The descriptor can have been rebound since ARM. An immediate
         * request must never wait on the current occupant of that slot. */
        result = (LONG)aes_gemdos_call4(GEMDOS_FPOLL_TIME64,(uintptr_t)&descriptor,1,timeout,timeout);
        if (result < 0) break;
        if (descriptor.revents & (PTOS_POLLERR | PTOS_POLLHUP | PTOS_POLLNVAL)) {
            result = EACCDN;
            break;
        }
        if (descriptor.revents & PTOS_POLLIN) {
            if (immediate) {
                CUIS_POLL_COMMIT commit = {request->generation,(uintptr_t)record};
                result = (LONG)aes_gemdos_call(0x104,fd,(uintptr_t)&commit,CUIS_FD_COMMIT);
            } else {
                result = (LONG)aes_gemdos_call(0x3f,fd,sizeof(*record),(uintptr_t)record);
            }
            if (result == sizeof(*record))
                return record->generation == request->generation ? (LONG)record->events : EACCDN;
            if (result != EAGAIN) break;
        }
        if (immediate) break;
    }
disarm:
    (void)aes_gemdos_call(0x104,fd,(uintptr_t)&request->generation,CUIS_FD_DISARM);
    return result < 0 ? result : EACCDN;
}
