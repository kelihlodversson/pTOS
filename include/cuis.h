/* Native CUIS syscall numbers. Arguments and results are scalars. */
#ifndef CUIS_H
#define CUIS_H
#define CUIS_M68K_SELECTOR 0x43554953    /* "CUIS" in D0 */
#define CUIS_ARM_SVC       23
#ifndef __ASSEMBLER__
#include "portab.h"

/* Former wait/input selectors 20, 24, 32, and 43–45 are reserved. */
#define CUIS_SERVICE_CLASS 0x103UL
#define CUIS_SESSION_START 0UL
#define CUIS_SESSION_NEW 1UL /* START argument: fresh endpoint, same owning PROCESS. */
#define CUIS_SESSION_BE_WORDS 2UL /* Encode typed stream payloads as big-endian words. */
#define CUIS_SESSION_CONTEXT 4UL /* Claim the primary endpoint once, then create distinct contexts. */
#define CUIS_SESSION_EXCHANGE 8UL /* Private, directly addressed reply endpoint with a reusable AES ID. */
#define CUIS_SESSION_QUERY 1UL
#define CUIS_SESSION_END 2UL
#define CUIS_WINDOW_CREATE 3UL
#define CUIS_WINDOW_CONFIGURE 4UL
#define CUIS_WINDOW_DESTROY 5UL
#define CUIS_WINDOW_SHOW 6UL
#define CUIS_WINDOW_HIDE 7UL
#define CUIS_WINDOW_RAISE 8UL
#define CUIS_WINDOW_LOWER 9UL
#define CUIS_FOCUS_QUERY 15UL
#define CUIS_ENDPOINT_PUBLISH 26UL
/* Selectors 30 and 31 were the retired CUIS byte transport. */
#define CUIS_PROCESS_WAIT_MAX 16UL /* Fixed-width PROCESS rights in a poll request. */
#define CUIS_INPUT_STATE 33UL
/* Optional sixth INPUT_STATE argument. The low nibble remains the BIOS
 * Shift, Control and Alternate state. The focused or capturing session can
 * also read the extended physical modifier bits. */
#define CUIS_INPUT_EXTENDED_MODIFIERS 1UL
#define CUIS_MOD_LEGACY_MASK 0x0fUL
#define CUIS_MOD_LEFT_ALT  0x100UL
#define CUIS_MOD_RIGHT_ALT 0x200UL
#define CUIS_MOD_META      0x400UL
#define CUIS_MOD_CAPS      0x800UL
#define CUIS_DISPLAY_LOCK 35UL
#define CUIS_REGION_INFO 36UL
#define CUIS_REGION_BACKGROUND 0x80000000UL
#define CUIS_REGION_MENU_BAR   0x80000001UL /* Bind backing during a menu surface transaction. */
/* REGION_INFO copies an indexed own-window or background clip rectangle. */
typedef struct {
    LONG x, y, width, height;
} __attribute__((aligned(4))) CUIS_RECT;
typedef char CUIS_RECT_LAYOUT[sizeof(CUIS_RECT) == 16 ? 1 : -1];
#define CUIS_NOTICE_PEEK 39UL
#define CUIS_NOTICE_PUBLISH 40UL
#define CUIS_WINDOW_INFO 42UL
#define CUIS_INPUT_INTERVAL 46UL
#define CUIS_MOUSE_LOCK 47UL
#define CUIS_KEYBOARD_LOCK 48UL
#define CUIS_DISPLAY_REDRAW 49UL
#define CUIS_SURFACE_STATUS 51UL
#define CUIS_SURFACE_BEGIN 53UL
#define CUIS_SURFACE_END 54UL
#define CUIS_CONTROL_READ 56UL
#define CUIS_POINTER_STYLE 58UL
#define CUIS_WINDOW_AT 59UL
#define CUIS_BACKGROUND 60UL
#define CUIS_DISPLAY_INFO 62UL
/* DISPLAY_INFO copies one authorized snapshot to a four-byte aligned address. */
typedef struct {
    LONG width, height, menu_height, background;
    LONG first_window, first_owner, next_window, last_window;
} __attribute__((aligned(4))) CUIS_DISPLAY_STATE;
typedef char CUIS_DISPLAY_STATE_LAYOUT[sizeof(CUIS_DISPLAY_STATE) == 32 ? 1 : -1];
/* WINDOW_INFO takes a public window ID and a four-byte aligned destination. */
typedef struct {
    LONG owner, visible, above, below;
} __attribute__((aligned(4))) CUIS_WINDOW_STATE;
typedef char CUIS_WINDOW_STATE_LAYOUT[sizeof(CUIS_WINDOW_STATE) == 16 ? 1 : -1];
#define CUIS_WINDOWS_RESET 63UL
#define CUIS_CHILD_RECEIPT 94UL
#define CUIS_KEYMAP_LOOKUP 71UL
#define CUIS_KEY_REPEAT_CONFIG 101UL
#define CUIS_ENTRY_PUBLISH 72UL
#define CUIS_ENTRY_INFO 74UL
#define CUIS_PEER_QUERY 76UL
#define CUIS_PEER_RAISE 78UL
#define CUIS_ENDPOINT_BARRIER 95UL
#define CUIS_SHUTDOWN_BATCH 96UL
#define CUIS_WINDOW_SURFACE 98UL /* Own window, surface fd, and backing x/y offsets. */
/* The owner has completed a redraw of the entire retained drawable area. */
#define CUIS_SURFACE_DRAWN 1UL
/* A clipped redraw may leave occluded content stale. */
#define CUIS_SURFACE_PARTIAL 2UL
#define CUIS_SURFACE_DETACH 0xffffffffUL
#define CUIS_ENDPOINT_FD 97UL /* Query or acquire the GEMDOS wait descriptor. */
#define CUIS_POINTER_UPDATE 99UL /* Session, operation, optional form. */
#define CUIS_WINDOW_MOVE_PREVIEW 100UL /* Own window, x, y, state. */
/* PRESENT takes a managed window, a SHOW/RAISE/LOWER operation and a focus
 * policy. An unfocused managed window still requests activation on click. */
#define CUIS_WINDOW_PRESENT 102UL
#define CUIS_WINDOW_NO_ACTIVATE 1UL
/* SHOW/RAISE only. Give a window focus within the already active session. */
#define CUIS_WINDOW_ACTIVATE_IF_FOCUSED 2UL
/* TRACKING_PREVIEW replaces the session's outline during its primary-button
 * capture. Arguments are session, CDIS invert-mask fd, x, y. Pass
 * CUIS_SURFACE_DETACH and zero coordinates to clear only the outline. */
#define CUIS_TRACKING_PREVIEW 103UL
/* Read an owned window's queued pointer sample into CUIS_POINTER_STATE.
 * Returns 1 for a sample, 0 for an empty queue, or ERANGE after lost samples. */
#define CUIS_WINDOW_POINTER_READ 104UL
#define CUIS_MOVE_CANCEL  0UL
#define CUIS_MOVE_DRAG    1UL
#define CUIS_MOVE_RELEASE 2UL
#define CUIS_POINTER_FORM 0UL
#define CUIS_POINTER_HIDE 1UL
#define CUIS_POINTER_SHOW 2UL
#define CUIS_POINTER_SHOW_RESET 3UL
#define CUIS_BARRIER_ACQUIRE 0UL
#define CUIS_BARRIER_RELEASE 1UL
#define CUIS_BARRIER_ACQUIRE_WORDS 2UL /* Coordinator payloads are native-order words. */
/* STREAM_BATCH packs the operation into the upper 32 bits. The low 32 bits
 * are zero for QUERY and the barrier token for other operations. */
#define CUIS_BATCH_STAGE 0UL
#define CUIS_BATCH_SEAL 1UL
#define CUIS_BATCH_QUERY 2UL
#define CUIS_BATCH_READ 3UL
#define CUIS_BATCH_PUBLISH 4UL /* Owner supplies CUIS_BATCH_DRAINED or CUIS_BATCH_REPLY as argument d. */
#define CUIS_BATCH_SETTLE 5UL
#define CUIS_BATCH_COMMAND(operation,token) (((UQUAD)(operation) << 32) | (ULONG)(token))
#define CUIS_BATCH_BYTES 128UL
typedef struct {
    ULONG token, work, phase;
    ULONG request_offset, request_bytes;
    ULONG result_token, result_offset, result_bytes;
} __attribute__((aligned(4))) CUIS_BATCH_STATUS;
typedef char CUIS_BATCH_STATUS_LAYOUT[sizeof(CUIS_BATCH_STATUS) == 32 ? 1 : -1];
#define CUIS_BATCH_FINISHED 4UL
#define CUIS_BATCH_REQUEST 1UL
#define CUIS_BATCH_ACCEPT 2UL
#define CUIS_BATCH_REPLY 3UL
#define CUIS_BATCH_DRAINED 4UL
#define CUIS_READY_BATCH 4096UL
#define CUIS_PEER_BY_ENDPOINT 0UL
#define CUIS_PEER_BY_ID 1UL
#define CUIS_PEER_BACKGROUND 2UL
#define CUIS_PEER_ACTIVE 3UL
#define CUIS_PEER_BY_LABEL 4UL
#define CUIS_PEER_AFTER 5UL
#define CUIS_PEER_LATEST 6UL /* Upper endpoint bound for an ordered enumeration. */
#define CUIS_LABEL_MAX 32UL
/* START can install initial metadata and a wait descriptor together.
 * PUBLISH updates the selected fields of an existing endpoint. */
#define CUIS_META_LABEL 1UL
#define CUIS_META_TAG 2UL
typedef struct {
    ULONG fields, tag, label_length;
    char label[CUIS_LABEL_MAX];
} __attribute__((aligned(4))) CUIS_ENDPOINT_METADATA;
typedef char CUIS_ENDPOINT_METADATA_LAYOUT[sizeof(CUIS_ENDPOINT_METADATA) == 44 ? 1 : -1];
/* PEER_QUERY copies one record. Client and owning PROCESS identities are distinct. */
typedef struct {
    ULONG endpoint, client_id, process_low, process_high;
    ULONG tag, state, label_length;
    char label[CUIS_LABEL_MAX];
} __attribute__((aligned(4))) CUIS_PEER_STATE;
typedef char CUIS_PEER_STATE_LAYOUT[sizeof(CUIS_PEER_STATE) == 60 &&
    offsetof(CUIS_PEER_STATE,label) == 28 ? 1 : -1];
#define CUIS_PEER_HAS_SURFACE 1UL
#define CUIS_PEER_HAS_BACKGROUND 2UL
#define CUIS_PEER_BACKGROUND_FRONT 4UL
#define CUIS_PEER_MESSAGE_SOCKET 8UL
/* Session-owned opaque directory entries, independent of GEM policy. */
#define CUIS_ENTRY_LIMIT 64UL
#define CUIS_ENTRY_BYTES 128UL
/* ENTRY_INFO captures the exact owner and its opaque entry in one copy. */
typedef struct {
    ULONG owner, bytes;
    char data[CUIS_ENTRY_BYTES];
} __attribute__((aligned(4))) CUIS_ENTRY_STATE;
typedef char CUIS_ENTRY_STATE_LAYOUT[sizeof(CUIS_ENTRY_STATE) == 136 ? 1 : -1];
#define CUIS_READY_CHILD 2048UL
#define CUIS_READY_CAPTURE_LOST 8192UL /* A primary-button capture was cancelled. */
#define CUIS_READY_CONTROL 512UL
#define CUIS_READY_SERVICE 1024UL
#define CUIS_MOUSE_FRESH 2UL
/* Nonblocking display acquisition with explicit lock-order conflict reporting. */
#define CUIS_DISPLAY_TRY_REDRAW 2UL
#define CUIS_READY_SURFACE 128UL
#define CUIS_READY_DISPLAY 256UL
#define CUIS_SURFACE_OWNED 1UL
#define CUIS_SURFACE_DIRTY 2UL
#define CUIS_SURFACE_POINTER 4UL
#define CUIS_SURFACE_PEEK 0UL
#define CUIS_SURFACE_CLAIM 1UL
#define CUIS_SURFACE_SETTLE 2UL
#define CUIS_READY_BUTTON 16UL
#define CUIS_READY_RECT1 32UL
#define CUIS_READY_RECT2 64UL
#define CUIS_READY_INPUT (CUIS_READY_BUTTON | CUIS_READY_RECT1 | CUIS_READY_RECT2)
#define CUIS_READY_ALL (CUIS_READY_INPUT | CUIS_READY_NOTICE | CUIS_READY_MESSAGE | CUIS_READY_TIMER | CUIS_READY_SURFACE | CUIS_READY_DISPLAY | CUIS_READY_CONTROL | CUIS_READY_SERVICE | CUIS_READY_CHILD | CUIS_READY_BATCH | CUIS_READY_CAPTURE_LOST)
#define CUIS_READY_NOTICE 4UL
#define CUIS_NOTICE_REDRAW 1UL
#define CUIS_NOTICE_ACTIVATE 2UL
typedef struct {
    ULONG window, identifier;
    UQUAD sequence;
} __attribute__((aligned(4))) CUIS_NOTICE_STATE;
typedef char CUIS_NOTICE_STATE_LAYOUT[sizeof(CUIS_NOTICE_STATE) == 16 ? 1 : -1];
#define CUIS_READY_MESSAGE 1UL
#define CUIS_READY_TIMER 2UL
#define CUIS_EVENT_CONTROL 16UL
#define CUIS_EVENT_POINTER 2UL
#define CUIS_EVENT_REDRAW 4UL
#define CUIS_POINTER_CHANGED 3UL
#define CUIS_POINTER_INSIDE 4UL
typedef struct {
    LONG x, y;
    ULONG buttons, flags, modifiers;
} __attribute__((aligned(4))) CUIS_POINTER_STATE;
typedef char CUIS_POINTER_STATE_LAYOUT[sizeof(CUIS_POINTER_STATE) == 20 ? 1 : -1];
/* Bound each session's kernel allocations independently of available RAM. */
#define CUIS_WINDOWS_PER_SESSION 64UL

/* Optional fifth argument to WINDOW_CREATE. The kernel publishes a hidden
 * window only after copying out its public identifier to this record. */
#define CUIS_WINDOW_ACTIVATE 1U
#define CUIS_WINDOW_OVERLAY 2U /* Composited above windows; never receives focus or input. */
typedef struct {
    UWORD outset_right, outset_bottom;
    UWORD content_left, content_top, content_right, content_bottom;
    UWORD corner_width, corner_height;
    UWORD flags, identifier;
} __attribute__((aligned(4))) CUIS_WINDOW_FRAME;
typedef char CUIS_WINDOW_FRAME_LAYOUT[sizeof(CUIS_WINDOW_FRAME) == 20 &&
    offsetof(CUIS_WINDOW_FRAME, identifier) == 18 ? 1 : -1];
#endif /* !__ASSEMBLER__ */
#endif
