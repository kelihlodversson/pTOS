/* Library-private native coordination. Applications use gem.h/GEMlib. */
#ifndef LIBAES_NATIVE_BINDINGS_H
#define LIBAES_NATIVE_BINDINGS_H
#include "autoconf.h"
#include "libaes.h"
#include "cuis.h"
#include "cuis_poll.h"
#include "fpoll_abi.h"

#define AES_WAIT_IO 0x10000UL
typedef struct {
    ULONG flags;
    QUAD interval;
    UWORD clicks, button_mask, button_state;
    CUIS_POLL_RECT rect[2];
} AES_WAIT_OPTIONS;
typedef struct {
    WORD x, y, buttons, modifiers, key, clicks;
    AES_KEY_EVENT keyboard;
} AES_WAIT_OUTPUT;

/* fds[0] is reserved for the CUIS binding. Remaining entries are ordinary
 * descriptors. The legacy message buffer belongs to the stream adapter. */
LONG aes_wait_events(const AES_WAIT_OPTIONS *options, AES_WAIT_OUTPUT *output,
                     WORD message[8], AESGLOBAL *global, PTOS_BOUND_POLLFD *fds, ULONG count);
LONG aes_poll_clock(LONG fd);
LONG aes_poll_wait(LONG fd, LONG session, CUIS_POLL_REQUEST *request, CUIS_POLL_RESULT *record);
LONG aes_poll_wait_fds(LONG fd, LONG session, CUIS_POLL_REQUEST *request,
                       CUIS_POLL_RESULT *record, PTOS_BOUND_POLLFD *fds, ULONG count,
                       UQUAD interval, UQUAD start, QUAD timeout);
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
