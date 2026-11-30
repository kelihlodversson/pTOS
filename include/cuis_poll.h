/* Fixed-width GEMDOS device protocol for native CUIS event waits. */
#ifndef PTOS_CUIS_POLL_H
#define PTOS_CUIS_POLL_H

#include "cuis.h"
#include "portab.h"

#define CUIS_FD_ARM       0x4350
#define CUIS_FD_DISARM    0x4351
#define CUIS_FD_CLOCK     0x4352
#define CUIS_FD_COMMIT    0x4353
#define CUIS_FD_ACQUIRE   0UL
#define CUIS_FD_RELEASE   1UL

#define CUIS_POLL_ABSOLUTE_TIMER 1UL

typedef struct {
    LONG x, y, width, height;
    ULONG leave;
} CUIS_POLL_RECT;

typedef struct {
    UQUAD generation;          /* Zero on input. */
    ULONG size;
    ULONG events;
    ULONG milliseconds;        /* Original unsigned AES interval. */
    ULONG minimum;
    ULONG window;              /* Exact native window if window_events is nonzero. */
    ULONG window_events;       /* CUIS_EVENT_* when window is set. */
    ULONG button_mask, button_state, clicks, invert;
    CUIS_POLL_RECT rect[2];
    ULONG observer_count;
    ULONG observers[CUIS_PROCESS_WAIT_MAX];
    ULONG flags;
    ULONG timer_start;         /* Low 31 bits of the original 200-Hz clock. */
    ULONG initial_events;      /* Zero on input; non-consuming level on output. */
    UQUAD binding;             /* Exact PROCESS descriptor binding on output. */
    ULONG session;             /* Expected session token plus one, or zero. */
    ULONG reserved;
} CUIS_POLL_REQUEST;

typedef struct {
    UQUAD generation;
    ULONG events;
    ULONG key;
    LONG x, y;
    ULONG buttons, modifiers, clicks, reserved;
} CUIS_POLL_RESULT;

typedef struct {
    UQUAD generation;          /* Exact registration returned by ARM. */
    UQUAD output;               /* User address of a CUIS_POLL_RESULT. */
} CUIS_POLL_COMMIT;

typedef char CUIS_POLL_REQUEST_SIZE[(sizeof(CUIS_POLL_REQUEST) == 184) ? 1 : -1];
typedef char CUIS_POLL_RESULT_SIZE[(sizeof(CUIS_POLL_RESULT) == 40) ? 1 : -1];
typedef char CUIS_POLL_COMMIT_SIZE[(sizeof(CUIS_POLL_COMMIT) == 16) ? 1 : -1];

#endif
