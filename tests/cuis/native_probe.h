/* Test-only native CUIS probes. Standard GEM clients include gem.h.
 * Raw ownership/fault tests intentionally bypass the GEM adapters. */
#ifndef CUIS_NATIVE_PROBE_H
#define CUIS_NATIVE_PROBE_H
#include "autoconf.h"
#include "gem.h"
#include "gemerror.h"
#include "rectfunc.h"
#include "cuis.h"
#include "native_fd_abi.h"
static inline LONG probe_call6(ULONG function, UQUAD a, UQUAD b, UQUAD c, UQUAD d, UQUAD e, UQUAD f)
{
    register UQUAD ax __asm__("rax") = ((UQUAD)CUIS_SERVICE_CLASS << 32) | function;
    register UQUAD fourth __asm__("r10") = d, fifth __asm__("r8") = e, sixth __asm__("r9") = f;
    __asm__ volatile ("syscall" : "+a"(ax) : "D"(a), "S"(b), "d"(c), "r"(fourth), "r"(fifth), "r"(sixth)
                      : "rcx", "r11", "memory", "cc");
    return (LONG)ax;
}
static inline LONG probe_call(ULONG function, LONG handle)
{
    return probe_call6(function,(QUAD)handle,0,0,0,0,0);
}
static inline LONG probe_call5(ULONG function, LONG a, LONG b, LONG c, LONG d, LONG e)
{
    return probe_call6(function,(QUAD)a,(QUAD)b,(QUAD)c,(QUAD)d,(QUAD)e,0);
}
#include "cuis_poll.h"
#include "fpoll_abi.h"
#include "aes_message_abi.h"

static inline LONG probe_gemdos(ULONG fn, UQUAD a, UQUAD b, UQUAD c, UQUAD d)
{
    register UQUAD ax __asm__("rax") = (1ULL << 32) | fn;
    register UQUAD fourth __asm__("r10") = d;
    __asm__ volatile ("syscall" : "+a"(ax) : "D"(a),"S"(b),"d"(c),"r"(fourth) : "rcx","r11","memory","cc");
    return (LONG)ax;
}
static inline LONG probe_arm(LONG session, CUIS_POLL_REQUEST *request)
{
    LONG fd = probe_call6(CUIS_ENDPOINT_FD,session,CUIS_FD_ACQUIRE,0,0,0,0);
    LONG result;
    if (fd < 0) return fd;
    request->size = sizeof(*request);
    result = probe_gemdos(0x104,fd,(uintptr_t)request,CUIS_FD_ARM,0);
    return result < 0 ? result : fd;
}
static inline LONG probe_commit(LONG fd, UQUAD generation, PTOS_POLLFD *pollfd, CUIS_POLL_RESULT *event)
{
    LONG result = EACCDN;
    if (pollfd->revents == PTOS_POLLIN) {
        result = probe_gemdos(0x3f,fd,sizeof(*event),(uintptr_t)event,0);
        if (result == sizeof(*event)) return event->generation == generation ? (LONG)event->events : EACCDN;
    }
    (void)probe_gemdos(0x104,fd,(uintptr_t)&generation,CUIS_FD_DISARM,0);
    return result;
}
static inline LONG probe_poll(LONG fd, UQUAD generation, CUIS_POLL_RESULT *event)
{
    PTOS_POLLFD pollfd = {fd,PTOS_POLLIN,0};
    LONG result = probe_gemdos(GEMDOS_FPOLL_TIME64,(uintptr_t)&pollfd,1,0xffffffffUL,0xffffffffUL);
    return result > 0 ? probe_commit(fd,generation,&pollfd,event) : result;
}
static inline LONG probe_session_open(void) { return probe_call(CUIS_SESSION_START,0); }
static inline LONG probe_message_fd(LONG session)
{
    return probe_call6(CUIS_ENDPOINT_FD,session,CUIS_FD_MESSAGE,0,0,0,0);
}
static inline LONG probe_message_session_open(void)
{
    LONG session = probe_session_open();
    LONG fd = session < 0 ? session : probe_message_fd(session);
    return fd < 0 ? fd : session;
}
static inline LONG probe_message_write(LONG source, LONG destination, const void *payload, ULONG bytes)
{
    PTOS_SOCKADDR_UN address;
    UBYTE header[PTOS_AES_HEADER_SIZE];
    PTOS_SOCKET_IOV iov[] = {{(uintptr_t)header,sizeof(header)},{(uintptr_t)payload,bytes}};
    PTOS_SOCKET_MSG message = {(uintptr_t)&address,PTOS_AES_SOCKET_ADDR_SIZE,(uintptr_t)iov,2,0,0};
    LONG fd = probe_message_fd(source), result;
    if (fd < 0) return fd;
    ptos_aes_socket_name(&address,destination);
    ptos_aes_message_header(header,0x1e000);
    result = probe_gemdos(GEMDOS_FSENDMSG32,fd,(uintptr_t)&message,PTOS_MSG_DONTWAIT,0);
    return result == ECONNREFUSED ? EACCDN : result < 0 ? result : result - (LONG)sizeof(header);
}
static inline LONG probe_message_read(LONG session, void *payload, ULONG bytes,
                                      PTOS_SOCKET_RECORD *record, ULONG flags)
{
    UBYTE header[PTOS_AES_HEADER_SIZE];
    PTOS_SOCKET_IOV iov[] = {{(uintptr_t)header,sizeof(header)},{(uintptr_t)payload,bytes}};
    LONG fd = probe_message_fd(session), result;
    if (fd < 0) return fd;
    record->message = (PTOS_SOCKET_MSG){0,0,(uintptr_t)iov,2,0,0};
    result = probe_gemdos(GEMDOS_FRECVMSG32,fd,(uintptr_t)record,
        PTOS_MSG_DONTWAIT | PTOS_MSG_RESULT | PTOS_MSG_RECORD | flags,0);
    return result < 0 ? result : result - (LONG)sizeof(header);
}
static inline LONG probe_session_query(LONG session) { return probe_call(CUIS_SESSION_QUERY,session); }
static inline LONG probe_session_close(LONG session)
{
    (void)probe_call6(CUIS_ENDPOINT_FD,session,CUIS_FD_RELEASE,0,0,0,0);
    return probe_call(CUIS_SESSION_END,session);
}
static inline LONG probe_window_create(LONG x, LONG y, LONG width, LONG height)
{
    return probe_call5(CUIS_WINDOW_CREATE, x, y, width, height, 0);
}
static inline LONG probe_window_create_active(LONG x, LONG y, LONG width, LONG height)
{
    CUIS_WINDOW_FRAME frame = {0};
    frame.flags = CUIS_WINDOW_ACTIVATE;
    return probe_call6(CUIS_WINDOW_CREATE, (QUAD)x, (QUAD)y, width, height, (uintptr_t)&frame, 0);
}
static inline LONG probe_window_configure(LONG handle, LONG x, LONG y, LONG width, LONG height)
{
    return probe_call5(CUIS_WINDOW_CONFIGURE, handle, x, y, width, height);
}
static inline LONG probe_window_destroy(LONG handle)
{
    return probe_call5(CUIS_WINDOW_DESTROY, handle, 0, 0, 0, 0);
}

static inline LONG probe_window_show(LONG handle)
{
    return probe_call(CUIS_WINDOW_SHOW, handle);
}

static inline LONG probe_window_hide(LONG handle)
{
    return probe_call(CUIS_WINDOW_HIDE, handle);
}

static inline LONG probe_window_raise(LONG handle)
{
    return probe_call(CUIS_WINDOW_RAISE, handle);
}

static inline LONG probe_window_lower(LONG handle)
{
    return probe_call(CUIS_WINDOW_LOWER, handle);
}


static inline LONG probe_display_lock(LONG session, LONG acquire, LONG block)
{
    return probe_call6(CUIS_DISPLAY_LOCK,session,acquire,block,0,0,0);
}
static inline LONG probe_window_region(LONG window, ULONG index, LONG *x, LONG *y, LONG *width, LONG *height)
{
    CUIS_RECT rect;
    LONG result = probe_call6(CUIS_REGION_INFO,window,index,
                              x && y && width && height ? (uintptr_t)&rect : 0,0,0,0);
    if (result == 1) {
        *x = rect.x; *y = rect.y; *width = rect.width; *height = rect.height;
    }
    return result;
}

static inline LONG probe_window_focused(LONG window)
{
    return probe_call(CUIS_FOCUS_QUERY, window);
}


static inline LONG probe_event_wait(LONG window, ULONG events, LONG timeout_ms)
{
    CUIS_POLL_REQUEST request = {0};
    CUIS_POLL_RESULT event;
    LONG fd, result;
    if (timeout_ms < -1 || !events) return EINVAL;
    request.window = window; request.events = CUIS_READY_CONTROL; request.window_events = events;
    if (timeout_ms >= 0) {
        request.events |= CUIS_READY_TIMER;
        request.milliseconds = timeout_ms;
    }
    fd = probe_arm(probe_session_open(),&request);
    if (fd < 0) return fd;
    result = probe_poll(fd,request.generation,&event);
    return result > 0 ? (result & CUIS_READY_CONTROL) != 0 : result;
}

#endif
