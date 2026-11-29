/* Native window metadata; GEM decoration and compatibility stay in libaes. */
#include "native_bindings.h"
#include "gemerror.h"
#include "app_context.h"
#include "transport.h"

LONG aes_window_create(LONG x, LONG y, LONG width, LONG height)
{
    return cuis_call5(CUIS_WINDOW_CREATE, x, y, width, height, 0);
}
LONG aes_window_configure(LONG handle, LONG x, LONG y, LONG width, LONG height)
{
    return cuis_call5(CUIS_WINDOW_CONFIGURE, handle, x, y, width, height);
}
LONG aes_window_destroy(LONG handle)
{
    return cuis_call5(CUIS_WINDOW_DESTROY, handle, 0, 0, 0, 0);
}

LONG aes_window_show(LONG handle)
{
    return cuis_call(CUIS_WINDOW_SHOW, handle);
}

LONG aes_window_hide(LONG handle)
{
    return cuis_call(CUIS_WINDOW_HIDE, handle);
}

LONG aes_window_raise(LONG handle)
{
    return cuis_call(CUIS_WINDOW_RAISE, handle);
}

LONG aes_window_lower(LONG handle)
{
    return cuis_call(CUIS_WINDOW_LOWER, handle);
}


LONG aes_window_focused(LONG window)
{
    return cuis_call(CUIS_FOCUS_QUERY, window);
}

LONG aes_event_wait(LONG window, ULONG events, LONG timeout_ms, AESGLOBAL *global)
{
#if CONF_WITH_CUIS_POLL
    CUIS_POLL_REQUEST request = {0};
    CUIS_POLL_RESULT record;
    LONG result;

    if (timeout_ms < -1) return EINVAL;
    request.events = CUIS_READY_CONTROL;
    request.window = window; request.window_events = events;
    if (timeout_ms >= 0) {
        request.events |= CUIS_READY_TIMER;
        request.milliseconds = timeout_ms;
    }
    result = aes_poll_wait(aes_app_context(global)->wait_fd,&request,&record);
    return result > 0 ? (result & CUIS_READY_CONTROL) != 0 : result;
#else
    (void)global;
    return cuis_call6(CUIS_EVENT_WAIT, (QUAD)window, events, (QUAD)timeout_ms, 0, 0, 0);
#endif
}
