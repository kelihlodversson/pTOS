/* Fixed-width GEMDOS device protocol for native CUIS event waits. */
#ifndef PTOS_CUIS_POLL_H
#define PTOS_CUIS_POLL_H

#include "cuis.h"
#include "portab.h"

#define CUIS_FD_ARM       0x4350
#define CUIS_FD_DISARM    0x4351
#define CUIS_FD_ACQUIRE   0UL
#define CUIS_FD_RELEASE   1UL

typedef struct {
    LONG x, y, width, height;
    ULONG leave;
} CUIS_POLL_RECT;

typedef struct {
    UQUAD generation;          /* Zero on input. */
    ULONG size;
    ULONG events;
    ULONG milliseconds;
    ULONG minimum;
    ULONG window;              /* Optional exact native window. */
    ULONG window_events;       /* CUIS_EVENT_* when window is set. */
    ULONG button_mask, button_state, clicks, invert;
    CUIS_POLL_RECT rect[2];
    ULONG observer_count;
    ULONG observers[CUIS_PROCESS_WAIT_MAX];
    ULONG initial_events;      /* Zero on input; non-consuming level on output. */
} CUIS_POLL_REQUEST;

typedef struct {
    UQUAD generation;
    ULONG events;
    ULONG key;
    LONG x, y;
    ULONG buttons, modifiers, clicks, reserved;
} CUIS_POLL_RESULT;

typedef char CUIS_POLL_REQUEST_SIZE[(sizeof(CUIS_POLL_REQUEST) == 160) ? 1 : -1];
typedef char CUIS_POLL_RESULT_SIZE[(sizeof(CUIS_POLL_RESULT) == 40) ? 1 : -1];

#endif
