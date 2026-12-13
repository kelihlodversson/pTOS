/* Stateless transport. Explicit contexts close their sessions; kernel exit
 * remains authoritative for faults, _Exit and omitted appl_exit calls. */
#include "native_bindings.h"
#include "gemerror.h"
#include "transport.h"
#include "cuis_wait.h"

LONG aes_session_open(const CUIS_ENDPOINT_METADATA *metadata, ULONG mode)
{
    return cuis_call6(CUIS_SESSION_START,mode,(uintptr_t)metadata,0,0,0,0);
}
LONG aes_session_query(LONG handle)
{
    return cuis_call(CUIS_SESSION_QUERY, handle);
}
LONG aes_session_close(LONG handle)
{
    return cuis_call(CUIS_SESSION_END, handle);
}

LONG aes_poll_clock(LONG fd)
{
    ULONG ticks;
    LONG result = (LONG)aes_gemdos_call(GEMDOS_FCNTL32,fd,(uintptr_t)&ticks,CUIS_FD_CLOCK);
    return result < 0 ? result : (LONG)ticks;
}

static UQUAD poll_call(ULONG function, UQUAD a, UQUAD b, UQUAD c, UQUAD d)
{
    if (function == 0xff) return aes_process_call(function);
    if (function == GEMDOS_FPOLL_TIME64) return aes_gemdos_call4(function,a,b,c,d);
    return aes_gemdos_call(function,a,b,c);
}

LONG aes_poll_wait(LONG fd, LONG session, CUIS_POLL_REQUEST *request, CUIS_POLL_RESULT *record)
{
    return cuis_wait(poll_call,fd,session,request,record,FALSE);
}

LONG aes_poll_wait_fds(LONG fd, LONG session, CUIS_POLL_REQUEST *request,
                       CUIS_POLL_RESULT *record, PTOS_BOUND_POLLFD *fds, ULONG count,
                       UQUAD interval, UQUAD start, BOOL sample)
{
    if (interval > UINT32_MAX) {
        CUIS_POLL_REQUEST64 extended = {*request,interval,start};
        return cuis_wait_sources(poll_call,fd,session,&extended.request,&extended,record,fds,count,sample ? 0 : -1);
    }
    request->milliseconds = interval;
    request->timer_start = start;
    return cuis_wait_merged(poll_call,fd,session,request,record,fds,count,sample ? 0 : -1);
}
