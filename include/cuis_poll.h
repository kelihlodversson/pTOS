/* Fixed-width GEMDOS device protocol for native CUIS endpoints. */
#ifndef PTOS_CUIS_POLL_H
#define PTOS_CUIS_POLL_H

#include "cuis.h"
#include "portab.h"

#define CUIS_FD_ARM       0x4350
#define CUIS_FD_DISARM    0x4351
#define CUIS_FD_CLOCK     0x4352
#define CUIS_FD_COMMIT    0x4353
#define CUIS_FD_STREAM    0x4354
#define CUIS_FD_ARM64     0x4355
#define CUIS_FD_CLOCK64   0x4356
#define CUIS_FD_ACQUIRE   0UL
#define CUIS_FD_RELEASE   1UL
#define CUIS_FD_MESSAGE   2UL /* Acquire the private AF_UNIX AES endpoint once. */
#define CUIS_FD_MESSAGE_NATIVE 3UL /* Route verified child completions to the socket. */

#define CUIS_POLL_ABSOLUTE_TIMER 1UL
/* Also wake a display waiter when mouse ownership makes waiting unsafe. */
#define CUIS_POLL_REDRAW_DISPLAY 2UL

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
    CUIS_POLL_REQUEST request; /* The two legacy timer fields must be zero. */
    UQUAD milliseconds;       /* Finite interval, at most INT64_MAX. */
    UQUAD timer_start;        /* Full clock value when using ABSOLUTE_TIMER. */
} CUIS_POLL_REQUEST64;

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

#define CUIS_STREAM_SNAPSHOT       1UL
#define CUIS_STREAM_OWN_RECEIPT    1UL
#define CUIS_STREAM_BATCH_RESULT   2UL
#define CUIS_STREAM_BATCH_COMPLETE 4UL

typedef struct {
    UQUAD expected_head;       /* Zero, or the exact head returned by a snapshot. */
    UQUAD buffer;              /* User address of length bytes. */
    UQUAD output;              /* User address of a CUIS_STREAM_STATE. */
    ULONG length;              /* Exact length, zero for queue state only. */
    ULONG session;             /* Expected endpoint token plus one. */
    ULONG flags;               /* CUIS_STREAM_SNAPSHOT leaves the bytes queued. */
    ULONG reserved;
} CUIS_STREAM_REQUEST;

typedef struct {
    UQUAD head;
    ULONG queued;              /* Bytes queued before any consume. */
    ULONG sender;
    ULONG batch;
    ULONG batch_offset;
    ULONG flags;
    ULONG reserved;
} CUIS_STREAM_STATE;

typedef char CUIS_POLL_REQUEST_SIZE[(sizeof(CUIS_POLL_REQUEST) == 184) ? 1 : -1];
typedef char CUIS_POLL_REQUEST64_SIZE[(sizeof(CUIS_POLL_REQUEST64) == 200) ? 1 : -1];
typedef char CUIS_POLL_RESULT_SIZE[(sizeof(CUIS_POLL_RESULT) == 40) ? 1 : -1];
typedef char CUIS_POLL_COMMIT_SIZE[(sizeof(CUIS_POLL_COMMIT) == 16) ? 1 : -1];
typedef char CUIS_STREAM_REQUEST_SIZE[(sizeof(CUIS_STREAM_REQUEST) == 40) ? 1 : -1];
typedef char CUIS_STREAM_STATE_SIZE[(sizeof(CUIS_STREAM_STATE) == 32) ? 1 : -1];

#endif
