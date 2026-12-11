/* Library-private native coordination. Applications use gem.h/GEMlib. */
#ifndef LIBAES_NATIVE_BINDINGS_H
#define LIBAES_NATIVE_BINDINGS_H
#include "autoconf.h"
#include "libaes.h"
#include "cuis.h"
#include "cuis_poll.h"
LONG aes_poll_clock(LONG fd);
LONG aes_poll_wait(LONG fd, LONG session, CUIS_POLL_REQUEST *request, CUIS_POLL_RESULT *record);
LONG aes_session_open(const CUIS_ENDPOINT_METADATA *metadata, ULONG mode);
LONG aes_session_query(LONG handle);
LONG aes_session_close(LONG handle);
LONG aes_window_create(LONG x, LONG y, LONG width, LONG height);
LONG aes_window_configure(LONG handle, LONG x, LONG y, LONG width, LONG height);
LONG aes_window_destroy(LONG handle);
LONG aes_window_show(LONG handle);
LONG aes_window_hide(LONG handle);
LONG aes_window_raise(LONG handle);
LONG aes_window_lower(LONG handle);
LONG aes_window_focused(LONG window);
LONG aes_event_wait(LONG window, ULONG events, LONG timeout_ms, AESGLOBAL *global);
#endif
