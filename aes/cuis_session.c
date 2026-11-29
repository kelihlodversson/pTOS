/* Native GUI session identities; never interpret GEM/AES wire formats. */
#include "emutos.h"
#include "cuis.h"
#include "cuis_region.h"
#include "cuis_input.h"
#include "biosext.h"
#include "ksched.h"
#include "screen_mode.h"
#include "gemerror.h"
#include "kheap.h"
#include "string.h"
#include "mform.h"
#include "../bdos/kproc.h"
#include "../bdos/fs.h"
#include "../bdos/proc.h"
#include "../bdos/uaccess.h"
#include "../bdos/process_exec_internal.h"
#include "../include/cuis_receipt.h"
#if CONF_WITH_CUIS_POLL
#include "cuis_poll.h"
#include "fpoll_kernel.h"
#include "../bdos/process_files.h"
#include "../bdos/kthread.h"
#include "../fs/xfs.h"
#endif
#if CONF_WITH_CUIS_RECEIPT_TEST
#include "cuis_receipt_test.h"
#endif

extern PD *run;

#define CUIS_KEY_CAPACITY 16U
#define CUIS_POINTER_CAPACITY 16U
#define CUIS_WINDOW_LIMIT 256UL
#define CUIS_STREAM_BYTES 65536UL
#define CUIS_BUTTON_HISTORY_CAPACITY (4U * CUIS_POINTER_CAPACITY)
typedef struct {
    LONG sender_id;
    UBYTE data[1];
} CUIS_PACKET;
typedef struct {
    LONG x, y;
    ULONG buttons, state;
} CUIS_POINTER;
/* Durable routed-edge source; legacy normal/resume queues remain views. */
typedef struct {
    UQUAD sequence, policy;
    CUIS_POINTER event;
} CUIS_BUTTON_EDGE;
typedef struct {
    UQUAD next, policy;
    ULONG session;
    BOOL exhausted;
} CUIS_BUTTON_CURSOR;
typedef enum {
    BUTTON_HISTORY_EVENT, BUTTON_HISTORY_EMPTY, BUTTON_HISTORY_GAP,
    BUTTON_HISTORY_POLICY, BUTTON_HISTORY_EXHAUSTED, BUTTON_HISTORY_RETIRED
} CUIS_BUTTON_READ;
typedef struct cuis_stream_operation CUIS_STREAM_OPERATION;
typedef struct cuis_window {
    struct cuis_client *client;
    struct cuis_window *next;
    struct cuis_window *znext;
    ULONG handle;
    ULONG references; /* Registry/list reference plus retained event waiters. */
    BOOL retired;
    UWORD identifier; /* Globally unique among live windows; reusable after destruction. */
    LONG x, y, width, height;
    BOOL visible, redraw, managed_activation;
    ULONG notices;
    UWORD outset_right, outset_bottom;
    CUIS_RECT *display_regions, *pending_regions;
    ULONG display_region_count;
    UWORD corner_width, corner_height;
    UWORD content_left, content_top, content_right, content_bottom;
    CUIS_POINTER controls[CUIS_POINTER_CAPACITY];
    UWORD control_head, control_count;
    BOOL control_overflow;
    BOOL display_regions_valid;
    ULONG keys[CUIS_KEY_CAPACITY];
    UWORD key_head, key_count;
    CUIS_POINTER pointer[CUIS_POINTER_CAPACITY];
    UWORD pointer_head, pointer_count;
    BOOL pointer_overflow;
} CUIS_WINDOW;

typedef struct {
    LONG x, y, width, height;
    BOOL leave;
} CUIS_INPUT_RECTANGLE;
typedef struct {
    CUIS_INPUT_RECTANGLE rect[2];
    ULONG mask, state, clicks;
    BOOL invert;
} CUIS_INPUT_FILTER;
typedef struct {
    ULONG events, ready, count, start, duration;
    LONG x, y;
    ULONG buttons, modifiers;
    BOOL matched, tracking;
    UQUAD history_through, history_policy;
    UQUAD live_through; /* Last routed edge observed before button readiness. */
    UQUAD history_first; /* Oldest uncommitted source identity required by this operation. */
    BOOL history_observed;
    CUIS_BUTTON_CURSOR history_cursor;
    CUIS_BUTTON_READ history_read;
} CUIS_INPUT_WAIT;
typedef struct cuis_client {
    struct cuis_client *next;
    PD *owner; /* Borrowed only while live; cleared at retirement. */
    ULONG references; /* Registry owns one; waits retain storage, never PD. */
    BOOL retired;
    ULONG handle;
    CUIS_WINDOW *windows, *background;
    struct cuis_client *background_next;
    BOOL background_dirty;
    BOOL background_registered;
    ULONG window_count;
    UBYTE label[CUIS_LABEL_MAX];
    ULONG label_length;
    ULONG tag; /* Opaque library metadata; native CUIS does not interpret it. */
    ULONG cohort_id, cohort_bytes, cohort_unread;
    ULONG cohort_read_token, cohort_read_offset, cohort_read_bytes;
    ULONG cohort_result_token, cohort_result_bytes, cohort_result_unread;
    BOOL cohort_read_result;
    BOOL cohort_exit, cohort_delivered, cohort_accepted;
    UBYTE cohort_data[CUIS_BATCH_BYTES];
    UWORD aes_id;
    BOOL explicit_client;
    KPROC *process;
    CUIS_STREAM_OPERATION *stream_read, *stream_write;
    UQUAD stream_sequence;
    struct cuis_receipt_table *receipt_table;
    UQUAD receipt_epoch;
    ULONG receipt_observations; /* Import envelopes, including preflight/unwind. */
    UBYTE *stream_data; /* Byte ring followed by a WORD origin ring. */
    ULONG stream_head, stream_bytes;
    CUIS_BUTTON_EDGE button_history[CUIS_BUTTON_HISTORY_CAPACITY];
    UQUAD button_sequence, button_policy;
    UWORD history_head, history_count;
    BOOL history_exhausted;
    CUIS_POINTER button_edges[CUIS_POINTER_CAPACITY];
    UQUAD edge_sequence[CUIS_POINTER_CAPACITY];
    ULONG edge_head, edge_count, recent_count, recent_buttons;
    CUIS_POINTER saved_edges[CUIS_POINTER_CAPACITY];
    UQUAD saved_sequence[CUIS_POINTER_CAPACITY];
    ULONG saved_head, saved_count, saved_recent_count, saved_recent_buttons;
    BOOL isolated_mouse;
    BOOL pointer_style_set;
    UWORD pointer_hidden;
    MFORM pointer_style;
    CUIS_INPUT_FILTER input_filter;
    CUIS_INPUT_WAIT *input_wait; /* Borrowed sampler in retained client storage. */
    CUIS_INPUT_WAIT active_input;
    UQUAD wait_sequence, wait_operation; /* Session-local, never recycled. */
    CUIS_INPUT_WAIT button_resume;
    BOOL button_resume_active;
    UQUAD resume_operation; /* Reservation, not transfer of persistent history. */
    CUIS_POINTER button_resume_edges[CUIS_POINTER_CAPACITY];
    UQUAD resume_sequence[CUIS_POINTER_CAPACITY];
    UWORD button_resume_head, button_resume_count;
    ULONG keys[CUIS_KEY_CAPACITY];
    UWORD key_head, key_count;
    UWORD surface_height, surface_events;
    struct cuis_client *surface_next;
    LONG input_result[5]; /* key, count, x, y, packed buttons/modifiers */
#if CONF_WITH_CUIS_POLL
    XFS_FILE *poll_file; /* Borrowed while the SFT owns this description. */
    WORD poll_fd;
    struct cuis_session_wait *poll_wait; /* Owns the published interest. */
    ULONG poll_tid;
#endif
} CUIS_CLIENT;
typedef enum { STREAM_ADMITTED, STREAM_PENDING, STREAM_COPYING, STREAM_COMMITTED, STREAM_RETIRED } CUIS_STREAM_STATE;
struct cuis_stream_operation {
    CUIS_CLIENT *source, *receiver; /* Source retained; extra receiver ref for WRITE. */
    UQUAD token;
    ULONG session, destination, kind, length, head;
    CUIS_STREAM_STATE state;
    CUIS_PACKET *packet; /* Sole owner until this operation is reclaimed. */
};
static CUIS_CLIENT *clients;
static BOOL cohort_ready(CUIS_CLIENT *client);
static void cohort_leave(CUIS_CLIENT *client);
enum {
    BATCH_STAGING = 1,
    BATCH_SEALED,
    BATCH_REPLIED
};
static struct {
    CUIS_CLIENT *owner;
    ULONG token, remaining, phase, bytes, reply_publish_bytes;
    WORD sender;
    UBYTE data[CUIS_BATCH_BYTES];
} cohort;
static ULONG next_cohort;
static struct {
    CUIS_CLIENT *owner;
    ULONG bytes;
    UBYTE data[CUIS_ENTRY_BYTES];
} directory_entries[CUIS_ENTRY_LIMIT];
static ULONG input_interval = 450;
static void sample_input_waits(void);
static ULONG next_handle;
static UWORD last_aes_id; /* Never recycled: unread sender metadata must not alias a new client. */
static ULONG next_window_handle;
/* Front to back, containing only visible windows from all sessions. */
static CUIS_WINDOW *window_front;
static CUIS_WINDOW *focus_window;
static ULONG window_total;
static CUIS_WINDOW *pointer_hover, *pointer_capture;
static LONG pointer_x, pointer_y, pointer_width, pointer_height;
static ULONG pointer_buttons;
static BOOL pointer_activation_drag, pointer_control_drag;
static BOOL pointer_initialized, pointer_seen, pointer_suppressed, pointer_legacy_drag;
static CUIS_CLIENT *mouse_owner;
static CUIS_CLIENT *keyboard_owner;
static ULONG keyboard_depth;
static void end_keyboard(void);
static ULONG mouse_depth;
static CUIS_CLIENT *display_owner;
static ULONG display_depth;
static CUIS_RECT display_clip;
/* One process owns the physical text console. The launcher remains an
 * ordinary GUI client; this lease survives its deregistration or exit. */
static PD *console_owner;
static CUIS_CLIENT *console_launcher;
extern void vdi_cuis_console(BOOL active);

/* A process-owned top strip is generic display coordination, not a GEM
 * tree/message protocol. Focus chooses among registered surfaces. */
static CUIS_CLIENT *surface_owner, *surface_capture, *surface_front;
static CUIS_CLIENT *background_front, *background_capture;
static CUIS_CLIENT *windowless_focus;
static CUIS_WINDOW *window_at(LONG x, LONG y);
static BOOL surface_focus_pending;
static UWORD surface_height, surface_paint_height;
static CUIS_CLIENT *surface_painter;
static void damage_windows(void);
static void cancel_controls(CUIS_WINDOW *window);
static void surface_remove(CUIS_CLIENT *client)
{
    CUIS_CLIENT **link;
    for (link = &surface_front; *link && *link != client; link = &(*link)->surface_next) ;
    if (*link) *link = client->surface_next;
    client->surface_next = NULL;
}
extern void vdi_cuis_pointer(const MFORM *form, BOOL hidden);
static CUIS_CLIENT *pointer_fallback;
/* VDI owns the pixels. CUIS retains bounded data, never a caller address. */
void cuis_pointer_sync(void)
{
    UQUAD flags = cuis_input_lock();
    CUIS_CLIENT *owner = mouse_owner ? mouse_owner :
        pointer_capture ? pointer_capture->client : surface_capture ? surface_capture :
        background_capture ? background_capture :
        surface_owner && pointer_initialized && pointer_y < surface_height ? surface_owner :
        background_front && pointer_initialized && !window_at(pointer_x,pointer_y) ? background_front :
        focus_window ? focus_window->client : surface_owner;
    if (console_owner) {
        vdi_cuis_pointer(NULL,TRUE);
        cuis_input_unlock(flags); return;
    }
    if (!pointer_fallback || !pointer_fallback->pointer_style_set) {
        for (pointer_fallback = clients; pointer_fallback && !pointer_fallback->pointer_style_set;
             pointer_fallback = pointer_fallback->next) ;
    }
    if (!owner) owner = pointer_fallback;
    vdi_cuis_pointer(owner && owner->pointer_style_set ? &owner->pointer_style : NULL,
                     owner && owner->pointer_hidden);
    cuis_input_unlock(flags);
}
static void surface_choose(CUIS_CLIENT *client)
{
    UWORD height = surface_height;
    BOOL changed = surface_owner != client;
    CUIS_WINDOW *window;
    /* A surface can cover a gadget without changing window focus/stacking.
     * Invalidate both queued gestures and a capture under the old clipping. */
    if (changed || height != (client ? client->surface_height : 0))
        for (window = window_front; window; window = window->znext) cancel_controls(window);
    if (surface_owner) {
        surface_owner->surface_events = 0;
        if (changed && !keyboard_owner) surface_owner->key_head = surface_owner->key_count = 0;
    }
    surface_owner = client;
    surface_height = client ? client->surface_height : 0;
    if (client) {
        client->surface_events = CUIS_SURFACE_DIRTY;
        if (changed && !keyboard_owner) client->key_head = client->key_count = 0;
        if (pointer_initialized && pointer_y < client->surface_height && !pointer_buttons)
            client->surface_events |= CUIS_SURFACE_POINTER;
    }
    if (height != (client ? client->surface_height : 0)) damage_windows();
    cuis_pointer_sync();
}
static void surface_fallback(CUIS_CLIENT *exclude);
static void surface_register(CUIS_CLIENT *client, UWORD height)
{
    surface_remove(client);
    client->surface_height = height;
    if (height) {
        client->surface_next = surface_front; surface_front = client;
        surface_focus_pending = FALSE; surface_choose(client);
    } else if (surface_owner == client) surface_fallback(client);
}
static void surface_focus(void)
{
    if (!surface_focus_pending || display_owner || surface_capture) return;
    surface_focus_pending = FALSE;
    if (focus_window && focus_window->client->surface_height && surface_owner != focus_window->client)
        surface_choose(focus_window->client);
    else if (!focus_window && windowless_focus && windowless_focus->surface_height)
        surface_choose(windowless_focus);
    else if (!focus_window && background_front && background_front->surface_height)
        surface_choose(background_front);
}
static void surface_fallback(CUIS_CLIENT *exclude)
{
    CUIS_CLIENT *client;
    if (focus_window && focus_window->client != exclude && focus_window->client->surface_height) {
        surface_choose(focus_window->client); return;
    }
    for (client = surface_front; client; client = client->surface_next)
        if (client != exclude) break;
    surface_choose(client);
}

static LONG visible_regions(CUIS_WINDOW *window, CUIS_RECT **rects, ULONG *total)
{
    CUIS_RECT *a, *b, *swap;
    CUIS_WINDOW *cover;
    ULONG count = 1;
    LONG result, right, bottom;
    SCREEN_MODE_DESC mode;

    *rects = NULL; *total = 0;
    if (!window->visible) return E_OK;
    screen_get_current_mode_desc(&mode);
    if (!mode.width || !mode.height) return EINVFN;
    a = kalloc(CUIS_CLIP_LIMIT * sizeof(*a));
    if (!a) return ENSMEM;
    b = kalloc(CUIS_CLIP_LIMIT * sizeof(*b));
    if (!b) { kfree(a); return ENSMEM; }
    a[0].x = window->x > 0 ? window->x : 0;
    a[0].y = window->y > 0 ? window->y : 0;
    if (surface_owner && a[0].y < surface_owner->surface_height) a[0].y = surface_owner->surface_height;
    right = window->x + window->width + window->outset_right;
    bottom = window->y + window->height + window->outset_bottom;
    if (right > mode.width) right = mode.width;
    if (bottom > mode.height) bottom = mode.height;
    if (right <= a[0].x || bottom <= a[0].y) count = 0;
    else {
        a[0].width = right - a[0].x;
        a[0].height = bottom - a[0].y;
    }
    for (cover = window_front; cover && cover != window && count; cover = cover->znext) {
        CUIS_RECT occluder;
        occluder.x = cover->x; occluder.y = cover->y;
        occluder.width = cover->width + cover->outset_right;
        occluder.height = cover->height + cover->outset_bottom;
        result = cuis_region_subtract(a, count, &occluder, b, CUIS_CLIP_LIMIT);
        if (result < 0) { kfree(a); kfree(b); return result; }
        count = (ULONG)result;
        swap = a; a = b; b = swap;
    }
    kfree(b);
    if (!count) { kfree(a); a = NULL; }
    *rects = a;
    *total = count;
    return E_OK;
}

static void damage_windows(void)
{
    CUIS_WINDOW *window;
    UQUAD flags = cuis_input_lock();
    if (background_front) background_front->background_dirty = TRUE;
    for (window = window_front; window; window = window->znext) {
        window->redraw = TRUE;
        if (window->managed_activation) window->notices |= CUIS_NOTICE_REDRAW;
    }
    cuis_input_unlock(flags);
}

/* Invalidate queued border gestures whenever their target changes. */
static void cancel_controls(CUIS_WINDOW *window)
{
    if (!window) return;
    if (window->control_count || (pointer_capture == window && pointer_control_drag))
        window->control_overflow = TRUE;
    window->control_head = window->control_count = 0;
    if (pointer_capture == window && pointer_control_drag) {
        pointer_capture = NULL; pointer_control_drag = FALSE;
        pointer_suppressed = pointer_buttons != 0;
        cuis_pointer_sync();
    }
}
/* Only the front window may interpret border controls. Preserve that
 * eligibility across transient unmanaged occlusion, independently of focus. */
static void cancel_background_controls(void)
{
    CUIS_WINDOW *window;
    for (window = window_front ? window_front->znext : NULL; window; window = window->znext)
        cancel_controls(window);
}
static BOOL content_contains(CUIS_WINDOW *window)
{
    if (window->corner_width && window->corner_height &&
        (QUAD)pointer_x >= (QUAD)window->x+window->width-window->corner_width &&
        (QUAD)pointer_y >= (QUAD)window->y+window->height-window->corner_height) return FALSE;
    return (QUAD)pointer_x >= (QUAD)window->x+window->content_left &&
        (QUAD)pointer_y >= (QUAD)window->y+window->content_top &&
        (QUAD)pointer_x < (QUAD)window->x+window->width-window->content_right &&
        (QUAD)pointer_y < (QUAD)window->y+window->height-window->content_bottom;
}

/* Input IRQs excluded. A policy change invalidates cursors, never rewinds
 * the producer identity. Counter exhaustion is latched, never wrapped. */
static void button_history_policy(CUIS_CLIENT *client)
{
    if (client->button_policy == ~0ULL) client->history_exhausted = TRUE;
    else client->button_policy++;
}
static UQUAD button_history_record(CUIS_CLIENT *client, const CUIS_POINTER *event)
{
    CUIS_BUTTON_EDGE *edge;
    UWORD index;
    if (client->history_exhausted || client->button_sequence == ~0ULL) {
        client->history_exhausted = TRUE;
        return 0;
    }
    if (client->history_count == CUIS_BUTTON_HISTORY_CAPACITY) {
        client->history_head = (client->history_head+1) % CUIS_BUTTON_HISTORY_CAPACITY;
        client->history_count--;
    }
    index = (client->history_head+client->history_count++) % CUIS_BUTTON_HISTORY_CAPACITY;
    edge = &client->button_history[index];
    edge->sequence = ++client->button_sequence;
    edge->policy = client->button_policy;
    edge->event = *event;
    return edge->sequence;
}
/* Borrowed only under input exclusion. Compatibility queues select eligibility;
 * the immutable journal supplies the event. No lookup fabricates an evicted ID. */
static CUIS_BUTTON_EDGE *button_history_find(CUIS_CLIENT *client, UQUAD sequence)
{
    UQUAD offset;
    CUIS_BUTTON_EDGE *edge;
    if (!sequence || !client->history_count) return NULL;
    edge = &client->button_history[client->history_head];
    if (sequence < edge->sequence) return NULL;
    offset = sequence-edge->sequence;
    if (offset >= client->history_count) return NULL;
    edge = &client->button_history[(client->history_head+(UWORD)offset)%CUIS_BUTTON_HISTORY_CAPACITY];
    return edge->sequence == sequence ? edge : NULL;
}
static void button_history_begin(CUIS_CLIENT *client, CUIS_BUTTON_CURSOR *cursor)
{
    UWORD i;
    cursor->session = client->handle;
    cursor->policy = client->button_policy;
    cursor->exhausted = client->history_exhausted || client->button_sequence == ~0ULL;
    cursor->next = cursor->exhausted ? 0 : client->button_sequence+1;
    /* New cursors start in the current policy epoch. Old epochs are retained
     * only until bounded eviction; an existing cursor cannot cross epochs. */
    for (i = 0; i < client->history_count; i++) {
        CUIS_BUTTON_EDGE *edge = &client->button_history[(client->history_head+i)%CUIS_BUTTON_HISTORY_CAPACITY];
        if (edge->policy == cursor->policy) {
            cursor->next = edge->sequence;
            cursor->exhausted = client->history_exhausted;
            break;
        }
    }
}
static CUIS_BUTTON_READ button_history_next(CUIS_CLIENT *client, CUIS_BUTTON_CURSOR *cursor, CUIS_BUTTON_EDGE *result)
{
    CUIS_BUTTON_EDGE *edge;
    UQUAD offset;
    if (client->retired || cursor->session != client->handle) return BUTTON_HISTORY_RETIRED;
    if (cursor->policy != client->button_policy) return BUTTON_HISTORY_POLICY;
    if (cursor->exhausted || client->history_exhausted) return BUTTON_HISTORY_EXHAUSTED;
    if (!client->history_count || cursor->next > client->button_sequence) return BUTTON_HISTORY_EMPTY;
    edge = &client->button_history[client->history_head];
    if (!cursor->next || cursor->next < edge->sequence) return BUTTON_HISTORY_GAP;
    offset = cursor->next-edge->sequence;
    if (offset >= client->history_count) return BUTTON_HISTORY_GAP;
    edge = &client->button_history[(client->history_head+(UWORD)offset)%CUIS_BUTTON_HISTORY_CAPACITY];
    if (edge->sequence != cursor->next) return BUTTON_HISTORY_GAP;
    if (edge->policy != cursor->policy) return BUTTON_HISTORY_POLICY;
    *result = *edge;
    if (cursor->next == ~0ULL) cursor->exhausted = TRUE;
    else cursor->next++;
    return BUTTON_HISTORY_EVENT;
}
/* Observing the source never grants delivery eligibility or consumes a view.
 * A journal/view gap is latched and rejects commit, never successful replay. */
static void observe_button_history(CUIS_CLIENT *client, CUIS_INPUT_WAIT *wait)
{
    CUIS_BUTTON_EDGE edge;
    CUIS_BUTTON_READ result;
    if (wait->history_read != BUTTON_HISTORY_EMPTY) return;
    do { result = button_history_next(client,&wait->history_cursor,&edge); }
    while (result == BUTTON_HISTORY_EVENT);
    wait->history_read = result;
}

#if CONF_WITH_X86_64_MEMTEST
BOOL cuis_button_history_test(void)
{
    CUIS_CLIENT *client = kalloc(sizeof(*client));
    CUIS_BUTTON_CURSOR cursor, saved;
    CUIS_BUTTON_EDGE edge;
    CUIS_POINTER event;
    ULONG i;
    BOOL ok = TRUE;
    if (!client) return FALSE;
    memset(client,0,sizeof(*client));
    memset(&event,0,sizeof(event));
    client->handle = 17; client->button_policy = 1;
    button_history_begin(client,&cursor);
    for (i = 0; i < CUIS_BUTTON_HISTORY_CAPACITY+1; i++) {
        event.x = i; event.buttons = i&1;
        if (button_history_record(client,&event) != i+1) ok = FALSE;
    }
    saved = cursor;
    if (button_history_next(client,&cursor,&edge) != BUTTON_HISTORY_GAP || cursor.next != saved.next) ok = FALSE;
    button_history_begin(client,&cursor);
    for (i = 1; i <= CUIS_BUTTON_HISTORY_CAPACITY; i++)
        if (button_history_next(client,&cursor,&edge) != BUTTON_HISTORY_EVENT ||
            edge.sequence != i+1 || edge.event.x != (LONG)i || edge.event.buttons != (i&1)) ok = FALSE;
    if (button_history_next(client,&cursor,&edge) != BUTTON_HISTORY_EMPTY) ok = FALSE;
    button_history_policy(client);
    if (button_history_next(client,&cursor,&edge) != BUTTON_HISTORY_POLICY) ok = FALSE;
    kfree(client);
    return ok;
}
#endif

/* Only a successful operation consumes its tentative normal-view prefix.
 * Policy changes, FIFO overflow and newer IRQ data cannot be undone. */
static void commit_initial_history(CUIS_CLIENT *client, CUIS_INPUT_WAIT *wait)
{
    if (wait->history_observed && !client->history_exhausted &&
        wait->history_policy == client->button_policy)
        while (client->edge_count && client->edge_sequence[client->edge_head] &&
               client->edge_sequence[client->edge_head] <= wait->history_through) {
            client->edge_head = (client->edge_head+1)%CUIS_POINTER_CAPACITY;
            client->edge_count--;
        }
    wait->history_observed = FALSE;
}

/* IRQ keyboard delivery uses only the published focus pointer and its
 * resident bounded queue. Remove that pointer before a window can be freed. */
static BOOL set_focus(CUIS_WINDOW *window)
{
    UQUAD flags = cuis_input_lock();
    BOOL changed = focus_window != window || windowless_focus != NULL;
    if (changed) {
        if (windowless_focus) windowless_focus->key_head = windowless_focus->key_count = 0;
        windowless_focus = NULL;
        if (focus_window) {
            cancel_controls(focus_window);
            focus_window->key_head = focus_window->key_count = 0;
            if ((!window || window->client != focus_window->client) && focus_window->client != mouse_owner) {
                button_history_policy(focus_window->client);
                focus_window->client->edge_count = 0;
                focus_window->client->recent_count = 0;
            }
        }
        if (window) window->key_head = window->key_count = 0;
        focus_window = window;
        surface_focus_pending = TRUE;
        surface_focus();
        cuis_pointer_sync();
    }
    cuis_input_unlock(flags);
    return changed;
}

BOOL cuis_keyboard_event(ULONG key)
{
    UQUAD flags = cuis_input_lock();
    CUIS_WINDOW *window = focus_window;
    CUIS_CLIENT *client = keyboard_owner ? keyboard_owner : window ? NULL :
        windowless_focus ? windowless_focus : background_front ? background_front : surface_owner;
    if (console_owner) { cuis_input_unlock(flags); return FALSE; }
    if (client) {
        if (client->key_count < CUIS_KEY_CAPACITY) {
            client->keys[(client->key_head + client->key_count) % CUIS_KEY_CAPACITY] = key;
            client->key_count++;
        }
    } else if (window && window->key_count < CUIS_KEY_CAPACITY) {
        window->keys[(window->key_head + window->key_count) % CUIS_KEY_CAPACITY] = key;
        window->key_count++;
    }
    cuis_input_unlock(flags);
#if CONF_WITH_CUIS_POLL
    if (client || window) fpoll_notify();
#endif
    /* A full focused queue drops the newest key, never leaks it to BIOS. */
    return client != NULL || window != NULL;
}

/* All routing and topology commits use the same short IRQ exclusion.
 * The global window bound also bounds hit testing and focus redraw work. */
static CUIS_WINDOW *window_at(LONG x, LONG y)
{
    CUIS_WINDOW *window;
    for (window = window_front; window; window = window->znext)
        if (x >= window->x && x < window->x + window->width &&
            y >= window->y && y < window->y + window->height)
            return window;
    return NULL;
}

/* Eviction is a producer policy, never a rollback. A required view entry
 * cannot disappear unnoticed while a tentative consumer or resume owns it. */
static void button_history_evict(CUIS_CLIENT *client, UQUAD sequence, BOOL resume)
{
    CUIS_INPUT_WAIT *active = client->input_wait;
    if (active && (active->events & CUIS_READY_BUTTON) && active->history_first &&
        sequence >= active->history_first) active->history_read = BUTTON_HISTORY_GAP;
    if (resume && client->button_resume.history_first &&
        sequence >= client->button_resume.history_first)
        client->button_resume.history_read = BUTTON_HISTORY_GAP;
}
/* Expiry must precede admission of a packet: a delayed waiter must not
 * count a new press as part of an already completed click window. */
static void expire_button_wait(CUIS_INPUT_WAIT *wait)
{
    if (wait && wait->tracking &&
        (ULONG)(cuis_input_ticks() - wait->start) >= wait->duration)
        wait->ready |= CUIS_READY_BUTTON;
}

/* Keep session history even for windowless modal dialogs. Only trusted
 * routing calls this producer; opaque application messages never enter it. */
static void button_enqueue(CUIS_CLIENT *client, ULONG changed)
{
    CUIS_POINTER *event, snapshot;
    UQUAD sequence = 0;
    LONG x, y;
    ULONG buttons, modifiers;
    CUIS_INPUT_WAIT *wait = client->input_wait && (client->input_wait->events & CUIS_READY_BUTTON) ?
        client->input_wait : client->button_resume_active ? &client->button_resume : NULL;
    if (changed) {
        cuis_input_snapshot(&x,&y,&buttons,&modifiers);
        snapshot.x = pointer_x; snapshot.y = pointer_y;
        snapshot.buttons = pointer_buttons; snapshot.state = modifiers;
        sequence = button_history_record(client, &snapshot);
        client->recent_count = 1; client->recent_buttons = pointer_buttons;
    }
    expire_button_wait(wait);
    if (client->button_resume_active) expire_button_wait(&client->button_resume);
    if (changed && sequence) {
        if (wait && !(wait->ready & CUIS_READY_BUTTON)) {
            wait->live_through = sequence;
            if (!wait->history_first) wait->history_first = sequence;
        }
        if (client->button_resume_active && !(client->button_resume.ready & CUIS_READY_BUTTON)) {
            client->button_resume.live_through = sequence;
            if (!client->button_resume.history_first) client->button_resume.history_first = sequence;
        }
    }
    /* Observation never removes delivery eligibility. Active normal tracking
     * keeps the same bounded FIFO as an idle session; only commit consumes
     * its observed prefix. Resume uses its existing disjoint cache view. */
    if (changed) {
        if (client->button_resume_active && !(wait->ready & CUIS_READY_BUTTON)) {
            if (client->button_resume_count == CUIS_POINTER_CAPACITY) {
                button_history_evict(client,client->resume_sequence[client->button_resume_head],TRUE);
                client->button_resume_head = (client->button_resume_head+1) % CUIS_POINTER_CAPACITY;
                client->button_resume_count--;
            }
            client->resume_sequence[(client->button_resume_head+client->button_resume_count)%CUIS_POINTER_CAPACITY] = sequence;
            event = &client->button_resume_edges[(client->button_resume_head+client->button_resume_count++) % CUIS_POINTER_CAPACITY];
        } else {
            if (client->edge_count == CUIS_POINTER_CAPACITY) {
                button_history_evict(client,client->edge_sequence[client->edge_head],FALSE);
                client->edge_head = (client->edge_head + 1) % CUIS_POINTER_CAPACITY;
                client->edge_count--;
            }
            client->edge_sequence[(client->edge_head+client->edge_count)%CUIS_POINTER_CAPACITY] = sequence;
            event = &client->button_edges[(client->edge_head + client->edge_count++) % CUIS_POINTER_CAPACITY];
        }
        *event = snapshot;
    }
}
/* Cached edges belong to the resumed predicate only after a compatible
 * wait consumes it. Abandonment returns them ahead of later normal history. */
static void abandon_button_resume(CUIS_CLIENT *client)
{
    CUIS_POINTER edges[CUIS_POINTER_CAPACITY];
    UQUAD sequences[CUIS_POINTER_CAPACITY];
    UWORD i, count = client->button_resume_count+client->edge_count;
    UWORD skip = count > CUIS_POINTER_CAPACITY ? count-CUIS_POINTER_CAPACITY : 0;
    if (!client->button_resume_active) return;
    for (i = skip; i < count; i++) {
        if (i < client->button_resume_count) {
            edges[i-skip] = client->button_resume_edges[(client->button_resume_head+i) % CUIS_POINTER_CAPACITY];
            sequences[i-skip] = client->resume_sequence[(client->button_resume_head+i)%CUIS_POINTER_CAPACITY];
        } else {
            edges[i-skip] = client->button_edges[(client->edge_head+i-client->button_resume_count) % CUIS_POINTER_CAPACITY];
            sequences[i-skip] = client->edge_sequence[(client->edge_head+i-client->button_resume_count)%CUIS_POINTER_CAPACITY];
        }
    }
    client->edge_head = 0; client->edge_count = count-skip;
    memcpy(client->button_edges,edges,client->edge_count*sizeof(edges[0]));
    memcpy(client->edge_sequence,sequences,client->edge_count*sizeof(sequences[0]));
    client->button_resume_active = FALSE;
    client->button_resume_head = client->button_resume_count = 0;
}
static void pointer_enqueue(CUIS_WINDOW *window, ULONG changed, BOOL inside)
{
    CUIS_POINTER *event;
    if (!window) return;
    button_enqueue(window->client, changed);
    if (window->pointer_count) {
        event = &window->pointer[(window->pointer_head + window->pointer_count - 1) % CUIS_POINTER_CAPACITY];
        if (!changed && !(event->state & CUIS_POINTER_CHANGED) &&
            ((event->state & CUIS_POINTER_INSIDE) != 0) == inside &&
            event->buttons == pointer_buttons) {
            event->x = pointer_x; event->y = pointer_y;
            return;
        }
    }
    if (window->pointer_count == CUIS_POINTER_CAPACITY) {
        window->pointer_head = window->pointer_count = 0;
        window->pointer_overflow = TRUE;
        changed = 0; /* Retain a resynchronization snapshot after lost edges. */
    }
    event = &window->pointer[(window->pointer_head + window->pointer_count) % CUIS_POINTER_CAPACITY];
    event->x = pointer_x; event->y = pointer_y;
    event->buttons = pointer_buttons;
    event->state = changed | (inside ? CUIS_POINTER_INSIDE : 0);
    window->pointer_count++;
}
static void control_enqueue(CUIS_WINDOW *window, ULONG changed)
{
    CUIS_POINTER *event;
    if (!window) return;
    if (window->control_count && !changed) {
        event = &window->controls[(window->control_head+window->control_count-1)%CUIS_POINTER_CAPACITY];
        if (!(event->state & CUIS_POINTER_CHANGED) && event->buttons == pointer_buttons) {
            event->x = pointer_x; event->y = pointer_y; return;
        }
    }
    if (window->control_count == CUIS_POINTER_CAPACITY) {
        window->control_head = window->control_count = 0;
        window->control_overflow = TRUE;
        changed = 0;
    }
    event = &window->controls[(window->control_head+window->control_count)%CUIS_POINTER_CAPACITY];
    event->x = pointer_x; event->y = pointer_y;
    event->buttons = pointer_buttons; event->state = changed;
    window->control_count++;
}
static BOOL route_pointer(ULONG changed)
{
    CUIS_WINDOW *hit, *target;
    BOOL consumed;
    if (console_owner) return TRUE;
    if (!pointer_initialized || pointer_suppressed || pointer_legacy_drag) return FALSE;
    hit = window_at(pointer_x, pointer_y);
    if (mouse_owner) {
        if (mouse_owner->isolated_mouse) {
            /* A private gesture must not append menu presses/releases to
             * ordinary window queues. Only its session predicates see them. */
            pointer_hover = NULL;
            button_enqueue(mouse_owner,changed);
            if (!pointer_buttons) pointer_capture = NULL;
            return TRUE;
        }
        /* A global mouse grab never raises/focuses a hit window. Native
         * window queues can follow an owned visible window, but the session
         * predicates/history also work when the dialog has no windows. */
        for (target = mouse_owner->windows; target && !target->visible; target = target->next) ;
        if (focus_window && focus_window->client == mouse_owner) target = focus_window;
        if (pointer_hover && pointer_hover != target) pointer_enqueue(pointer_hover, 0, FALSE);
        pointer_hover = target;
        if (target) pointer_enqueue(target, changed, target == hit);
        else button_enqueue(mouse_owner, changed);
        if (!pointer_buttons) pointer_capture = NULL;
        return TRUE;
    }
    if (!background_capture && (surface_capture || (surface_owner && !pointer_capture && pointer_y < surface_owner->surface_height))) {
        CUIS_CLIENT *client = surface_capture ? surface_capture : surface_owner;
        if (pointer_hover) pointer_enqueue(pointer_hover,0,FALSE);
        pointer_hover = NULL;
        client->surface_events |= CUIS_SURFACE_POINTER;
        if (pointer_buttons) surface_capture = client;
        /* Surface gestures are consumed by its owner-side handler, not
         * ordinary application button history. A subsequent mouse grab
         * samples the current held state without replaying a bar press. */
        if (!pointer_buttons && surface_capture) {
            sample_input_waits(); surface_capture = NULL; surface_focus();
        }
        return TRUE;
    }
    if (background_capture || (!pointer_capture && !hit && background_front)) {
        CUIS_CLIENT *client = background_capture ? background_capture : background_front;
        if (pointer_hover) pointer_enqueue(pointer_hover,0,FALSE);
        pointer_hover = NULL;
        if (changed & pointer_buttons) {
            if (set_focus(NULL)) damage_windows();
            surface_focus_pending = TRUE; surface_focus();
            background_capture = client;
        }
        button_enqueue(client,changed);
        if (!pointer_buttons && background_capture) {
            sample_input_waits(); background_capture = NULL; surface_focus();
        }
        return TRUE;
    }
    if (!pointer_capture && (changed & pointer_buttons)) {
        if (hit) {
            pointer_capture = hit;
            if (hit->managed_activation && hit != window_front) {
                hit->notices |= CUIS_NOTICE_ACTIVATE;
                pointer_activation_drag = TRUE;
            } else {
                if (set_focus(hit)) damage_windows();
                pointer_control_drag = !content_contains(hit);
            }
        } else {
            if (pointer_hover) pointer_enqueue(pointer_hover, 0, FALSE);
            pointer_hover = NULL;
            if (set_focus(NULL)) damage_windows();
            pointer_legacy_drag = TRUE;
            return FALSE;
        }
    }
    if (pointer_activation_drag) {
        if (!pointer_buttons) { pointer_capture = NULL; pointer_activation_drag = FALSE; }
        return TRUE; /* A click-to-top is not also application button input. */
    }
    if (pointer_control_drag && pointer_capture) {
        control_enqueue(pointer_capture,changed);
        pointer_hover = NULL;
        if (!pointer_buttons) pointer_capture = NULL;
        return TRUE;
    }
    /* Border hover must not satisfy ordinary application predicates/history. */
    if (!pointer_capture && hit && !content_contains(hit)) {
        if (pointer_hover) pointer_enqueue(pointer_hover,0,FALSE);
        pointer_hover = NULL; return TRUE;
    }
    target = pointer_capture ? pointer_capture : hit;
    consumed = target != NULL;
    if (pointer_hover && pointer_hover != target) pointer_enqueue(pointer_hover, 0, pointer_hover == hit);
    pointer_hover = target;
    pointer_enqueue(target, changed, target == hit);
    if (pointer_capture && !pointer_buttons) {
        /* A focus change during the drag must not steal its release. The
         * activation-gesture branch above deliberately bypasses sampling. */
        sample_input_waits();
        pointer_capture = NULL;
        if (pointer_hover != hit) {
            pointer_enqueue(pointer_hover, 0, pointer_hover == hit);
            pointer_hover = hit;
            pointer_enqueue(hit, 0, TRUE);
        }
    }
    return consumed;
}
static void refresh_pointer_bounds(void)
{
    SCREEN_MODE_DESC mode;
    LONG x, y, old_x, old_y;
    ULONG buttons;
    BOOL legacy;
    UQUAD flags;
    screen_get_current_mode_desc(&mode);
    if (!mode.width || !mode.height) return;
    flags = cuis_input_lock();
    pointer_width = mode.width > 32768U ? 32768L : mode.width;
    pointer_height = mode.height > 32768U ? 32768L : mode.height;
    old_x = pointer_x; old_y = pointer_y;
    legacy = cuis_input_pointer_state(&x, &y, &buttons);
    if (legacy) {
        cuis_input_clip_pointer(&x, &y);
        pointer_x = x; pointer_y = y;
    }
    if (!pointer_initialized) {
        if (legacy) {
            if (!pointer_seen) pointer_buttons = buttons & 3;
        } else {
            pointer_x = pointer_width / 2; pointer_y = pointer_height / 2;
        }
        pointer_legacy_drag = pointer_buttons != 0;
        pointer_initialized = TRUE;
    }
    if (pointer_x >= pointer_width) pointer_x = pointer_width - 1;
    if (pointer_y >= pointer_height) pointer_y = pointer_height - 1;
    if (pointer_x < 0) pointer_x = 0;
    if (pointer_y < 0) pointer_y = 0;
    if (pointer_x != old_x || pointer_y != old_y) route_pointer(0);
    cuis_input_unlock(flags);
}
BOOL cuis_pointer_packet(WORD dx, WORD dy, ULONG buttons, LONG *out_x, LONG *out_y)
{
    UQUAD flags = cuis_input_lock();
    LONG x, y;
    ULONG old = pointer_buttons, ignored;
    BOOL consumed, legacy;
    pointer_seen = TRUE;
    pointer_buttons = buttons & 3;
    if (!pointer_initialized) {
        cuis_input_unlock(flags);
        return FALSE;
    }
    legacy = cuis_input_pointer_state(&x, &y, &ignored);
    if (!legacy) { x = pointer_x; y = pointer_y; }
    x += dx; y += dy;
    if (legacy) cuis_input_clip_pointer(&x, &y);
    pointer_x = x < 0 ? 0 : x >= pointer_width ? pointer_width - 1 : x;
    pointer_y = y < 0 ? 0 : y >= pointer_height ? pointer_height - 1 : y;
    if (out_x) *out_x = pointer_x;
    if (out_y) *out_y = pointer_y;
    if (console_owner) consumed = TRUE;
    else if (pointer_suppressed || pointer_legacy_drag) {
        consumed = pointer_suppressed;
        if (!pointer_buttons) {
            pointer_suppressed = pointer_legacy_drag = FALSE;
            route_pointer(0); /* No foreign release without its matching press. */
        }
    } else consumed = route_pointer(old ^ pointer_buttons);
    cuis_pointer_sync();
    sample_input_waits();
    if (!pointer_buttons) pointer_control_drag = FALSE;
    cuis_input_unlock(flags);
    return consumed;
}
void cuis_mouse_packet(SBYTE *packet)
{
    if (!cuis_input_standard_pointer() && ((UBYTE)packet[0] & 0xf8) == 0xf8 &&
        cuis_pointer_packet(packet[1], packet[2],
            ((packet[0] & 2) >> 1) | ((packet[0] & 1) << 1), NULL, NULL)) return;
    cuis_input_call_pointer(packet);
}

static void unlink_visible(CUIS_WINDOW *window)
{
    CUIS_WINDOW **link;
    for (link = &window_front; *link && *link != window;
         link = &(*link)->znext) ;
    if (*link) *link = window->znext;
    window->znext = NULL;
}

static void hide_window(CUIS_WINDOW *window)
{
    UQUAD flags = cuis_input_lock();
    if (!window->visible) { cuis_input_unlock(flags); return; }
    unlink_visible(window);
    cancel_background_controls();
    window->visible = FALSE;
    cancel_controls(window);
    window->redraw = FALSE;
    window->notices = 0;
    window->pointer_head = window->pointer_count = 0;
    window->pointer_overflow = FALSE;
    if (window->client != mouse_owner) {
        button_history_policy(window->client);
        window->client->edge_count = window->client->recent_count = 0;
    }
    if (pointer_capture == window) {
        pointer_capture = NULL;
        pointer_activation_drag = FALSE;
        pointer_suppressed = !mouse_owner && pointer_buttons != 0;
    }
    if (pointer_hover == window) pointer_hover = NULL;
    if (focus_window == window) set_focus(window_front);
    route_pointer(0);
    cuis_pointer_sync();
    cuis_input_unlock(flags);
    damage_windows();
}

static void background_remove(CUIS_CLIENT *client)
{
    CUIS_CLIENT **link;
    BOOL active = background_front == client;
    for (link = &background_front; *link && *link != client; link = &(*link)->background_next) ;
    if (*link) *link = client->background_next;
    client->background_next = NULL; client->background_dirty = FALSE;
    if (background_capture == client) {
        background_capture = NULL; pointer_suppressed = pointer_buttons != 0;
    }
    if (active) {
        if (keyboard_owner != client) client->key_head = client->key_count = 0;
        if (background_front) background_front->background_dirty = TRUE;
    }
}

static CUIS_CLIENT **find_any_owner(PD *owner)
{
    CUIS_CLIENT **link;
    for (link = &clients; *link && (*link)->owner != owner;
         link = &(*link)->next) ;
    return link;
}

/* Implicit GUI operations bind only the default endpoint. Explicit survivors
 * must never silently become the default after SESSION_END. PROCESS cleanup
 * deliberately uses find_any_owner() to retire every endpoint. */
static CUIS_CLIENT **find_owner(PD *owner)
{
    CUIS_CLIENT **link;
    for (link=&clients; *link && ((*link)->owner!=owner || (*link)->explicit_client);
         link=&(*link)->next) ;
    return link;
}

/* An endpoint handle authenticates a GUI operation within the current PROCESS.
 * The default implicit window/input binding remains the default client; explicit
 * peer/stream/session operations may address additional clients. */
static CUIS_CLIENT *owned_client(UQUAD handle)
{
    CUIS_CLIENT *client;
    for (client=clients;client;client=client->next)
        if (client->owner==run && client->handle==handle) return client;
    return NULL;
}

static void clear_display_regions(CUIS_CLIENT *client)
{
    CUIS_WINDOW *window;
    for (window = client->background ? client->background : client->windows; window;
         window = window == client->background ? client->windows : window->next) {
        if (window->display_regions) kfree(window->display_regions);
        if (window->pending_regions) kfree(window->pending_regions);
        window->pending_regions = NULL;
        window->display_regions = NULL;
        window->display_regions_valid = FALSE;
    }
}

static BOOL display_available(void *argument)
{
    (void)argument;
    return !console_owner && !display_owner;
}

LONG cuis_pointer_style(UQUAD handle, UQUAD address, UQUAD hidden)
{
    CUIS_CLIENT *client = *find_owner(run);
    MFORM form;
    UQUAD flags;
    if (handle > 0x7fffffffULL || hidden > 32767) return EINVAL;
    if (!client || handle != client->handle) return EACCDN;
    if (!address || !kproc_copy_from_user(&form,address,sizeof(form))) return EIMBA;
    flags = cuis_input_lock();
    client->pointer_style = form; client->pointer_style_set = TRUE;
    client->pointer_hidden = hidden;
    cuis_pointer_sync();
    cuis_input_unlock(flags); return E_OK;
}
/* Bounded shared UI preferences: interpretation belongs to libaes. */
static UWORD ui_settings[CUIS_SETTINGS_LIMIT];
static UQUAD ui_settings_set;
LONG cuis_setting(UQUAD slot, UQUAD value, UQUAD other, UQUAD other_value, UQUAD mask)
{
    CUIS_CLIENT *client;
    LONG result;
    UQUAD flags = cuis_input_lock();
    client = *find_owner(run);
    if (!client) result = EACCDN;
    else if (slot >= CUIS_SETTINGS_LIMIT || mask > 3 || ((mask & 1) && value > 65535) ||
             ((mask & 2) && (other >= CUIS_SETTINGS_LIMIT || other_value > 65535))) result = EINVAL;
    else if (!mask) result = ui_settings_set & (1ULL << slot) ? ui_settings[slot] : EFILNF;
    else if (display_owner != client) result = EACCDN;
    else {
        if (mask & 1) { ui_settings[slot] = value; ui_settings_set |= 1ULL << slot; }
        if (mask & 2) { ui_settings[other] = other_value; ui_settings_set |= 1ULL << other; }
        result = E_OK;
    }
    cuis_input_unlock(flags); return result;
}

/* Persistent bounded UI context bytes. Only userspace interprets the data. */
typedef struct {
    UBYTE *data;
    ULONG bytes;
    UQUAD generation;
} CUIS_CONTEXT_DATA;
static CUIS_CONTEXT_DATA ui_contexts[CUIS_CONTEXT_SLOTS];

static BOOL context_client(UQUAD session, BOOL display)
{
    CUIS_CLIENT *client = *find_owner(run);
    return client && session == client->handle && (!display || display_owner == client);
}
LONG cuis_context(UQUAD session, UQUAD slot, UQUAD action, UQUAD address, UQUAD bytes, UQUAD offset)
{
    CUIS_CONTEXT_DATA *context;
    UBYTE *staged, *old = NULL;
    ULONG size, available;
    UQUAD flags, generation = 0;
    LONG result;
    if (session > 0x7fffffffULL || slot >= CUIS_CONTEXT_SLOTS || action > CUIS_CONTEXT_SIZE ||
        offset > CUIS_CONTEXT_BYTES || bytes > CUIS_CONTEXT_BYTES-offset ||
        (action == CUIS_CONTEXT_SIZE && (address || bytes || offset))) return EINVAL;
    flags = cuis_input_lock();
    if (!context_client(session,action != CUIS_CONTEXT_SIZE)) {
        cuis_input_unlock(flags); return EACCDN;
    }
    context = ui_contexts+slot;
    if (action == CUIS_CONTEXT_SIZE) {
        result = context->bytes; cuis_input_unlock(flags); return result;
    }
    if (!bytes) { cuis_input_unlock(flags); return E_OK; }
    size = action == CUIS_CONTEXT_READ ? bytes :
        (context->bytes > offset+bytes ? context->bytes : offset+bytes);
    cuis_input_unlock(flags);
    staged = kalloc(size);
    if (!staged) return ENSMEM;
    flags = cuis_input_lock();
    if (!context_client(session,TRUE)) result = EACCDN;
    else if (action == CUIS_CONTEXT_WRITE && context->bytes > size) result = EAGAIN;
    else {
        memset(staged,0,size);
        generation = context->generation;
        if (action == CUIS_CONTEXT_WRITE) {
            if (context->bytes) memcpy(staged,context->data,context->bytes);
        } else {
            available = offset < context->bytes ? context->bytes-offset : 0;
            if (available > bytes) available = bytes;
            if (available) memcpy(staged,context->data+offset,available);
        }
        result = E_OK;
    }
    cuis_input_unlock(flags);
    if (result == E_OK && !(action == CUIS_CONTEXT_READ ?
        kproc_copy_to_user(address,staged,bytes) : kproc_copy_from_user(staged+offset,address,bytes))) result = EIMBA;
    flags = cuis_input_lock();
    if (result == E_OK && !context_client(session,TRUE)) result = EACCDN;
    if (result == E_OK && action == CUIS_CONTEXT_WRITE) {
        if (generation != context->generation) result = EAGAIN;
        else {
            old = context->data; context->data = staged; staged = NULL;
            context->bytes = size; context->generation++;
        }
    }
    cuis_input_unlock(flags);
    if (old) kfree(old);
    if (staged) kfree(staged);
    return result;
}

#if CONF_WITH_X86_64_MEMTEST
/* The boot fixture verifies persistence, then reclaims just its intentional
 * context values before checking all other allocations for leaks. */
BOOL cuis_context_test_reset(void)
{
    UBYTE *pending[CUIS_CONTEXT_SLOTS];
    ULONG i;
    BOOL retained = FALSE;
    UQUAD flags = cuis_input_lock();
    if (clients) { cuis_input_unlock(flags); return FALSE; }
    for (i = 0; i < CUIS_CONTEXT_SLOTS; i++) {
        pending[i] = ui_contexts[i].data;
        if (pending[i]) retained = TRUE;
        memset(ui_contexts+i,0,sizeof(ui_contexts[i]));
    }
    cuis_input_unlock(flags);
    for (i = 0; i < CUIS_CONTEXT_SLOTS; i++) if (pending[i]) kfree(pending[i]);
    return retained;
}
#endif

/* Generic bottom surface ownership. GEM tree pointers stay in libaes. */
LONG cuis_background(UQUAD handle, UQUAD action)
{
    CUIS_CLIENT *client;
    LONG result = E_OK;
    UQUAD flags;
    if (handle > 0x7fffffffULL || action > 4) return EINVAL;
    flags = cuis_input_lock();
    client = *find_owner(run);
    if (!client || client->handle != handle) result = EACCDN;
    else if (action == 2) result = background_front == client ?
        1 | (client->background_dirty ? 2 : 0) : 0;
    else if (display_owner != client) result = EACCDN;
    else if (action == 3 || action == 4) {
        if (background_front != client) result = EACCDN;
        else client->background_dirty = action == 4;
    } else if (background_capture && background_capture != client) result = EAGAIN;
    else if (action && background_front == client) {
        client->background_registered = TRUE; client->background_dirty = TRUE;
    }
    else {
        background_remove(client);
        client->background_registered = action != 0;
        if (action) {
            if (background_front && keyboard_owner != background_front)
                background_front->key_head = background_front->key_count = 0;
            client->background_next = background_front;
            background_front = client; client->background_dirty = TRUE;
            if (keyboard_owner != client) client->key_head = client->key_count = 0;
        }
        surface_focus_pending = TRUE; surface_focus();
        cuis_pointer_sync(); sample_input_waits();
    }
    cuis_input_unlock(flags); return result;
}

/* Screen metrics are shared metadata; every result is a scalar. */
LONG cuis_display_info(UQUAD selector)
{
    SCREEN_MODE_DESC mode;
    LONG result;
    UQUAD flags = cuis_input_lock();
    if (!*find_owner(run)) result = EACCDN;
    else if (selector > 3) result = EINVAL;
    else {
        screen_get_current_mode_desc(&mode);
        if (!mode.width || !mode.height) result = EINVFN;
        else result = selector == 0 ? mode.width : selector == 1 ? mode.height :
            selector == 2 ? surface_height : background_front ? background_front->aes_id : 0;
    }
    cuis_input_unlock(flags); return result;
}

LONG cuis_surface_service(ULONG function, UQUAD handle, UQUAD argument)
{
    CUIS_CLIENT *client;
    SCREEN_MODE_DESC mode;
    UQUAD flags;
    LONG result;
    if (handle > 0x7fffffffULL) return EINVAL;
    flags = cuis_input_lock();
    client = *find_owner(run);
    if (!client || client->handle != handle) { cuis_input_unlock(flags); return EACCDN; }
    if (function == CUIS_SURFACE_STATUS) {
        if (argument > 2) result = EINVAL;
        else if (argument == 2) {
            if (surface_owner != client) result = EACCDN;
            else { client->surface_events |= CUIS_SURFACE_DIRTY; result = E_OK; }
        } else {
            result = surface_owner == client ? CUIS_SURFACE_OWNED | (mouse_owner ? 0 : client->surface_events) : 0;
            if (argument && !mouse_owner) client->surface_events = 0;
        }
    } else if (function == CUIS_SURFACE_BEGIN) {
        screen_get_current_mode_desc(&mode);
        if (!argument || argument > 32767 || argument >= mode.height || !mode.width) result = EINVAL;
        else if (display_owner != client || surface_painter) result = EACCDN;
        else if ((surface_capture && surface_capture != client) || (mouse_owner && mouse_owner != client)) result = EAGAIN;
        else { surface_painter = client; surface_paint_height = argument; result = E_OK; }
    } else if (function == CUIS_SURFACE_END) {
        if (argument > 1) result = EINVAL;
        else if (display_owner != client || surface_painter != client) result = EACCDN;
        else if (argument && surface_capture && surface_capture != client) result = EAGAIN;
        else {
            if (argument) surface_register(client,surface_paint_height);
            surface_painter = NULL; surface_paint_height = 0; result = E_OK;
        }
    } else if (function == CUIS_SURFACE_REGISTER) {
        screen_get_current_mode_desc(&mode);
        if (argument && (argument > 32767 || argument >= mode.height || !mode.width)) result = EINVAL;
        else if ((display_owner && display_owner != client) ||
                 (surface_capture && surface_capture != client)) result = EAGAIN;
        else {
            if (surface_painter) result = EACCDN;
            else { surface_register(client,argument); result = E_OK; }
        }
    } else result = EINVFN;
    cuis_input_unlock(flags);
    return result;
}

/* Input IRQs excluded, cooperative kernel serialization. A retained GUI
 * object does not retain PROCESS resources. Retirement removes all routing
 * and registry membership before dropping the list's reference. */
static BOOL client_get(CUIS_CLIENT *client)
{
    if (client->retired || client->references == 0xffffffffUL) return FALSE;
    client->references++;
    return TRUE;
}
static void client_put(CUIS_CLIENT *client)
{
    if (!--client->references) {
        if (client->stream_data) kfree(client->stream_data);
        kproc_release(client->process);
        kfree(client);
    }
}

#if CONF_WITH_CUIS_POLL
static CUIS_CLIENT *endpoint_client(const FILEPTR *file)
{
    return (CUIS_CLIENT *)(uintptr_t)file->fc.index;
}

/* This description can have pins after Fclose or Fforce removed its
 * only binding. Match the actual file object before using its authority. */
static BOOL endpoint_binding_live(const CUIS_CLIENT *client, const FILEPTR *file)
{
    FS_HANDLE handle;

    return client->poll_file && &client->poll_file->fp == file &&
        fs_handle_lookup(client->poll_fd,&handle) == E_OK && !handle.bios &&
        handle.slot->f_xfs == client->poll_file;
}

static void endpoint_abort(CUIS_CLIENT *client, ULONG tid);
static long _cdecl endpoint_read(FILEPTR *file, char *buffer, long bytes);
static long _cdecl endpoint_level(const FILEPTR *file, UWORD events, UQUAD *next_tick);

static long _cdecl endpoint_close(FILEPTR *file, int pid)
{
    CUIS_CLIENT *client = endpoint_client(file);
    UQUAD flags = cuis_input_lock();

    (void)pid;
    client->poll_file = NULL;

    cuis_input_unlock(flags);
    endpoint_abort(client,0);
    client_put(client);
    return E_OK;
}

static long _cdecl endpoint_ioctl_spec(const FILEPTR *file, UWORD command, XFS_IOCTL_SPEC *spec)
{
    (void)file;
    if (command == CUIS_FD_ARM) {
        spec->kind = XFS_IOCTL_INOUT;
        spec->size = sizeof(CUIS_POLL_REQUEST);
    } else if (command == CUIS_FD_DISARM) {
        spec->kind = XFS_IOCTL_IN;
        spec->size = sizeof(UQUAD);
    } else if (command == CUIS_FD_CLOCK) {
        spec->kind = XFS_IOCTL_OUT;
        spec->size = sizeof(ULONG);
    } else return EINVFN;
    return E_OK;
}

static long _cdecl endpoint_ioctl(FILEPTR *file, UWORD command, void *buffer, ULONG bytes);

static DEVDRV endpoint_device = { .read = endpoint_read, .close = endpoint_close };
static const struct ptos_xfs_extensions endpoint_extensions = {
    .version = PTOS_XFS_EXT_VERSION, .size = sizeof(endpoint_extensions),
    .ready_at = endpoint_level, .ioctl = endpoint_ioctl, .ioctl_spec = endpoint_ioctl_spec,
    .flags = PTOS_XFS_STREAM_IO
};

LONG cuis_endpoint_fd(UQUAD session, UQUAD action)
{
    CUIS_CLIENT *client;
    XFS_FILE *description;
    FS_CLOSE_REPORT close;
    UQUAD flags;
    LONG result;

    if (session > 0x7fffffffULL || action > CUIS_FD_RELEASE) return EINVAL;
    client = owned_client(session);
    if (!client) return EACCDN;
    if (client->poll_file) {
        if (!endpoint_binding_live(client,&client->poll_file->fp)) return EIHNDL;
        if (action == CUIS_FD_RELEASE)
            return process_files_close(run, client->poll_fd, TRUE, &close);
        return client->poll_fd;
    }
    if (action == CUIS_FD_RELEASE) return E_OK;
    description = ptos_xfs_alloc(sizeof(*description));
    if (!description) return ENSMEM;
    memset(description, 0, sizeof(*description));
    flags = cuis_input_lock();
    if (!client_get(client)) {
        cuis_input_unlock(flags);
        ptos_xfs_free(description);
        return EACCDN;
    }
    description->fp.links = 1;
    description->fp.flags = RO_MODE;
    description->fp.dev = &endpoint_device;
    description->fp.fc.index = (long)(uintptr_t)client;
    description->extensions = &endpoint_extensions;
    result = xfs_publish_private_device(description);
    if (result >= 0) {
        client->poll_file = description;
        client->poll_fd = (WORD)result;
    }
    cuis_input_unlock(flags);
    if (result < 0) xfs_close_file(description);
    return result;
}
#endif
static void window_put(CUIS_WINDOW *window)
{
    if (!--window->references) kfree(window);
}
static void window_retire(CUIS_WINDOW *window)
{
    UQUAD flags = cuis_input_lock();
    window->retired = TRUE;
    window_put(window);
    cuis_input_unlock(flags);
}

/* Opt-in callers have an explicit cleanup boundary for retained references
 * and tentative state. They restore IRQs before entering termination. */
static BOOL cancelable_wait(BOOL (*ready)(void *), void *argument)
{
    KSCHED_WAIT_RESULT result = ksched_wait_cancelable(ready, argument);
    if (result == KSCHED_WAIT_UNMANAGED) cuis_input_idle();
    return result == KSCHED_WAIT_CANCELLED;
}
static LONG cancel_after_unlock(UQUAD flags)
{
    cuis_input_unlock(flags);
#if CONF_WITH_MULTITHREADING
    ksched_cancel_point();
#endif
    return EACCDN; /* defensive fallback; managed cancellation does not return */
}

LONG cuis_display_lock(UQUAD handle, UQUAD acquire, UQUAD block)
{
    CUIS_CLIENT *client;
    SCREEN_MODE_DESC mode;
    UQUAD flags;
    if (handle > 0x7fffffffULL || acquire > 1 || block > 1 || (!acquire && block)) return EINVAL;
    flags = cuis_input_lock();
    for (;;) {
        if (ksched_cancellation_pending()) return cancel_after_unlock(flags);
        client = *find_owner(run);
        if (!client || client->handle != handle) { cuis_input_unlock(flags); return EACCDN; }
        if (!acquire) {
            if (display_owner != client) { cuis_input_unlock(flags); return EACCDN; }
            if (!--display_depth) {
                if (surface_painter == client) { surface_painter = NULL; surface_paint_height = 0; }
                end_keyboard(); clear_display_regions(client); display_owner = NULL; surface_focus();
            }
            cuis_input_unlock(flags); return E_OK;
        }
        if (display_owner == client) {
            if (display_depth == 0xffffffffUL) { cuis_input_unlock(flags); return ERANGE; }
            display_depth++;
            cuis_input_unlock(flags); return E_OK;
        }
        if (!console_owner && !display_owner) {
            screen_get_current_mode_desc(&mode);
            if (!mode.width || !mode.height) { cuis_input_unlock(flags); return EINVFN; }
            display_clip.x = display_clip.y = 0;
            display_clip.width = mode.width; display_clip.height = mode.height;
            display_depth = 1; display_owner = client;
            cuis_input_unlock(flags); return E_OK;
        }
        /* A mouse owner must never sleep behind a foreign drawing owner:
         * that owner can be waiting for this gesture's mouse control.
         * EACCDN distinguishes contention from the EAGAIN borrow case below;
         * ordinary nonblocking callers retain their existing EAGAIN result. */
        if (block && mouse_owner == client) {
            cuis_input_unlock(flags); return EACCDN;
        }
        if (!block) { cuis_input_unlock(flags); return EAGAIN; }
        /* This is an IRQ mask, not a held mutex. ksched_block requires
         * masked IRQs and restores the selected task's saved context; idle
         * uses STI/HLT/CLI. Unlocking here would race the availability check
         * against waiter publication (or HLT) and lose a release wakeup. */
        if (cancelable_wait(display_available, NULL)) return cancel_after_unlock(flags);
    }
}

/* Call with IRQs excluded; a foreign held drag cannot be taken over. */
static BOOL mouse_available(void *argument)
{
    CUIS_CLIENT *client = argument;
    return client->retired || (!console_owner && !mouse_owner && (!pointer_buttons ||
        surface_capture == client || background_capture == client ||
        (pointer_capture && pointer_capture->client == client && !pointer_activation_drag)));
}

static void end_keyboard(void)
{
    if (keyboard_owner) keyboard_owner->key_head = keyboard_owner->key_count = 0;
    keyboard_owner = NULL; keyboard_depth = 0;
}

LONG cuis_keyboard_lock(UQUAD handle, UQUAD acquire)
{
    CUIS_CLIENT *client;
    UQUAD flags;
    if (handle > 0x7fffffffULL || acquire > 1) return EINVAL;
    flags = cuis_input_lock();
    client = *find_owner(run);
    if (!client || client->handle != handle || display_owner != client || mouse_owner != client) {
        cuis_input_unlock(flags); return EACCDN;
    }
    if (acquire) {
        if (keyboard_depth == 0xffffffffUL) { cuis_input_unlock(flags); return ERANGE; }
        if (!keyboard_owner) {
            keyboard_owner = client;
            client->key_head = client->key_count = 0;
            if (focus_window && focus_window->client == client)
                focus_window->key_head = focus_window->key_count = 0;
        }
        keyboard_depth++;
    } else {
        if (keyboard_owner != client) { cuis_input_unlock(flags); return EACCDN; }
        if (!--keyboard_depth) end_keyboard();
    }
    cuis_input_unlock(flags); return E_OK;
}

LONG cuis_display_redraw(UQUAD handle, UQUAD x, UQUAD y, UQUAD width, UQUAD height)
{
    CUIS_CLIENT *client;
    CUIS_WINDOW *window;
    UQUAD flags;
    if (handle > 0x7fffffffULL || x != (UQUAD)(QUAD)(LONG)x || y != (UQUAD)(QUAD)(LONG)y ||
        width > 32767 || height > 32767) return EINVAL;
    flags = cuis_input_lock();
    client = *find_owner(run);
    if (!client || client->handle != handle || display_owner != client) {
        cuis_input_unlock(flags); return EACCDN;
    }
    if (width && height && background_front) background_front->background_dirty = TRUE;
    if (width && height) for (window = window_front; window; window = window->znext) {
        if ((QUAD)window->x < (QUAD)(LONG)x + (LONG)width && (QUAD)window->x + window->width + window->outset_right > (LONG)x &&
            (QUAD)window->y < (QUAD)(LONG)y + (LONG)height && (QUAD)window->y + window->height + window->outset_bottom > (LONG)y) {
            window->redraw = TRUE;
            if (window->managed_activation) window->notices |= CUIS_NOTICE_REDRAW;
        }
    }
    cuis_input_unlock(flags); return E_OK;
}

static void end_mouse(void)
{
    CUIS_CLIENT *client = mouse_owner;
    end_keyboard();
    button_history_policy(mouse_owner);
    mouse_owner->edge_count = mouse_owner->recent_count = 0;
    mouse_owner = NULL; mouse_depth = 0;
    pointer_capture = pointer_hover = NULL; surface_capture = NULL; background_capture = NULL;
    pointer_activation_drag = pointer_control_drag = FALSE;
    /* Never deliver a release without the press that belonged to the grab. */
    pointer_suppressed = pointer_buttons != 0;
    route_pointer(0);
    if (client->isolated_mouse) {
        memcpy(client->button_edges,client->saved_edges,sizeof(client->button_edges));
        memcpy(client->edge_sequence,client->saved_sequence,sizeof(client->edge_sequence));
        client->edge_head = client->saved_head; client->edge_count = client->saved_count;
        client->recent_count = client->saved_recent_count; client->recent_buttons = client->saved_recent_buttons;
        client->isolated_mouse = FALSE;
    }
    surface_focus();
    cuis_pointer_sync();
    sample_input_waits();
}

LONG cuis_mouse_lock(UQUAD handle, UQUAD acquire, UQUAD block)
{
    BOOL cancel;
    CUIS_CLIENT *client;
    CUIS_WINDOW *window;
    UQUAD flags;
    if (handle > 0x7fffffffULL || acquire > CUIS_MOUSE_FRESH || block > 1 || (!acquire && block)) return EINVAL;
    refresh_pointer_bounds();
    flags = cuis_input_lock();
    for (;;) {
        if (ksched_cancellation_pending()) return cancel_after_unlock(flags);
        client = *find_owner(run);
        if (!client || client->handle != handle) { cuis_input_unlock(flags); return EACCDN; }
        if (!acquire) {
            if (mouse_owner != client) { cuis_input_unlock(flags); return EACCDN; }
            if (!--mouse_depth) end_mouse();
            cuis_input_unlock(flags); return E_OK;
        }
        if (mouse_owner == client) {
            if (acquire == CUIS_MOUSE_FRESH) { cuis_input_unlock(flags); return EACCDN; }
            if (mouse_depth == 0xffffffffUL) { cuis_input_unlock(flags); return ERANGE; }
            mouse_depth++;
            cuis_input_unlock(flags); return E_OK;
        }
        if (mouse_available(client)) {
            if (acquire == CUIS_MOUSE_FRESH) {
                button_history_policy(client);
                abandon_button_resume(client);
                memcpy(client->saved_edges,client->button_edges,sizeof(client->button_edges));
                memcpy(client->saved_sequence,client->edge_sequence,sizeof(client->edge_sequence));
                client->saved_head = client->edge_head; client->saved_count = client->edge_count;
                client->saved_recent_count = client->recent_count; client->saved_recent_buttons = client->recent_buttons;
                client->button_resume_active = FALSE;
                client->edge_head = client->edge_count = client->recent_count = 0;
                client->recent_buttons = 0; client->isolated_mouse = TRUE;
            }
            for (window = window_front; window; window = window->znext) cancel_controls(window);
            mouse_owner = client; mouse_depth = 1;
            cuis_pointer_sync();
            pointer_capture = NULL;
            route_pointer(0);
            sample_input_waits();
            cuis_input_unlock(flags); return E_OK;
        }
        if (!block) { cuis_input_unlock(flags); return EAGAIN; }
        /* Keep the availability test and waiter publication under the same
         * IRQ mask, just like DISPLAY_LOCK; no lock spans task execution. */
        if (!client_get(client)) { cuis_input_unlock(flags); return EACCDN; }
        cancel = cancelable_wait(mouse_available, client);
        client_put(client);
        if (cancel) return cancel_after_unlock(flags);
    }
}

static void receipt_release_table(struct cuis_receipt_table *table, KPROC *owner);
static ULONG receipt_wait_handles(const CUIS_CLIENT *source, ULONG *handles);
static BOOL receipt_pending_cleanup(const CUIS_CLIENT *source);
static void session_exit_client(CUIS_CLIENT *client)
{
    CUIS_CLIENT **link=&clients;
    while (*link && *link!=client) link=&(*link)->next;
    if (*link) {
        CUIS_WINDOW *window;
        struct cuis_receipt_table *table;
        ULONG i;
        UQUAD flags = cuis_input_lock();
        client->retired = TRUE; /* Predicates wake without targeting a replacement session. */
#if CONF_WITH_CUIS_POLL
        if (client->poll_file) fpoll_notify();
#endif
        table=client->receipt_table;
        client->receipt_table=NULL;
        if (client->stream_read) client->stream_read->state = STREAM_RETIRED;
        if (client->stream_write) client->stream_write->state = STREAM_RETIRED;
        cohort_leave(client);
        for (i = 0; i < CUIS_ENTRY_LIMIT; i++)
            if (directory_entries[i].owner == client) directory_entries[i].owner = NULL;
        /* A backing fault can terminate a syscall without unwinding its
         * launch frame. Never retain a session that teardown will free. */
        if (console_launcher == client) console_launcher = NULL;
        client->input_wait = NULL;
        if (windowless_focus == client) windowless_focus = NULL;
        background_remove(client);
        client->pointer_style_set = FALSE; client->pointer_hidden = 0;
        if (pointer_fallback == client) pointer_fallback = NULL;
        if (surface_painter == client) { surface_painter = NULL; surface_paint_height = 0; }
        client->surface_height = 0; surface_remove(client);
        if (surface_capture == client) { surface_capture = NULL; pointer_suppressed = pointer_buttons != 0; }
        if (surface_owner == client) surface_fallback(client);
        if (mouse_owner == client) end_mouse();
        cuis_input_unlock(flags);
        if (display_owner == client) { clear_display_regions(client); display_owner = NULL; display_depth = 0; }
        while ((window = client->windows) != NULL) {
            client->windows = window->next;
            hide_window(window);
            window_total--;
            window_retire(window);
        }
        if (client->background) {
            clear_display_regions(client);
            kfree(client->background);
        }
        flags = cuis_input_lock();
        surface_focus();
        cuis_pointer_sync();
        *link = client->next;
        client->owner = NULL;
        cuis_input_unlock(flags);
#if CONF_WITH_CUIS_POLL
        endpoint_abort(client,0);
#endif
        receipt_release_table(table,client->process);
        client_put(client);
    }
}

#if CONF_WITH_EXEC_REPLACE
/* Pexec(200): the PROCESS that holds the console continues on a new
 * basepage. The lease follows it; the old basepage's disposal must not end
 * it. No allocation and no failure: this runs inside the commit. */
void cuis_exec_rekey(PD *old, PD *new)
{
    UQUAD flags = cuis_input_lock();
    if (console_owner == old) console_owner = new;
    cuis_input_unlock(flags);
}
#endif

void cuis_process_exit(PD *owner)
{
    CUIS_CLIENT *client;
    if (console_owner && console_owner == owner) {
        UQUAD flags = cuis_input_lock();
        console_owner = NULL;
        vdi_cuis_console(FALSE);
        pointer_suppressed = pointer_buttons != 0;
        if (surface_owner) surface_owner->surface_events |= CUIS_SURFACE_DIRTY;
        damage_windows(); cuis_pointer_sync();
        cuis_input_unlock(flags);
    }
    while ((client=*find_any_owner(owner))!=NULL) session_exit_client(client);
}

#if CONF_WITH_X86_64_MEMTEST
BOOL cuis_update_active(void) { return display_owner != NULL; }
BOOL cuis_mouse_active(void) { return mouse_owner != NULL; }
BOOL cuis_focus_active(void) { return focus_window != NULL; }
BOOL cuis_pointer_attached(void) { return pointer_hover != NULL || pointer_capture != NULL; }
ULONG cuis_visible_window_count(void)
{
    CUIS_WINDOW *window;
    ULONG count = 0;
    for (window = window_front; window; window = window->znext) count++;
    return count;
}
ULONG cuis_window_count(void)
{
    CUIS_CLIENT *client;
    ULONG count = 0;
    for (client = clients; client; client = client->next)
        count += client->window_count;
    return count;
}
ULONG cuis_session_count(void)
{
    CUIS_CLIENT *client;
    ULONG count = 0;
    for (client = clients; client; client = client->next) count++;
    return count;
}
#endif

LONG cuis_service(ULONG function, UQUAD handle)
{
    CUIS_CLIENT *client;
    KPROC *process;
    UQUAD flags;

    switch (function) {
    case CUIS_SESSION_START:
        if (handle > CUIS_SESSION_NEW) return EINVAL;
        refresh_pointer_bounds();
        client = *find_owner(run);
        if (client && !handle) return (LONG)client->handle;
        if (cohort.owner) return EAGAIN; /* A stable, closed cohort is in progress. */

        /* Keep every successful result non-negative and never recycle a
         * handle. Stop at the signed 32-bit limit instead of wrapping. */
        if (next_handle > 0x7fffffffUL || last_aes_id==32767) return ENSMEM;
        process = kproc_retain(run);
        if (!process) return EACCDN;
        client = kalloc(sizeof(*client));
        if (!client) { kproc_release(process); return ENSMEM; }
        client->process = process;
        client->references = 1; client->retired = FALSE;
        client->explicit_client = handle == CUIS_SESSION_NEW;
        client->windows = client->background = NULL;
        client->background_next = NULL; client->background_dirty = FALSE;
        client->background_registered = FALSE;
        client->window_count = 0;
        client->label_length = 0;
        client->tag = 0;
        client->cohort_id = client->cohort_bytes = client->cohort_unread = 0;
        client->cohort_read_token = client->cohort_read_offset = client->cohort_read_bytes = 0;
        client->cohort_result_token = client->cohort_result_bytes = client->cohort_result_unread = 0;
        client->cohort_read_result = FALSE;
        client->cohort_exit = client->cohort_delivered = client->cohort_accepted = FALSE;
        client->stream_read = client->stream_write = NULL; client->stream_sequence = 0;
        client->stream_data = NULL;
        client->receipt_table = NULL;
        client->receipt_epoch = client->receipt_observations = 0;
        client->stream_head = client->stream_bytes = 0;
        client->button_sequence = 0; client->button_policy = 1;
        client->history_head = client->history_count = 0; client->history_exhausted = FALSE;
        client->edge_head = client->edge_count = client->recent_count = client->recent_buttons = 0;
        client->input_wait = NULL;
        client->wait_sequence = client->wait_operation = 0;
#if CONF_WITH_CUIS_POLL
        client->poll_file = NULL;
        client->poll_wait = NULL;
        client->poll_tid = 0;
        client->poll_fd = -1;
#endif
        client->button_resume_active = FALSE; client->resume_operation = 0;
        client->button_resume_head = client->button_resume_count = 0;
        client->isolated_mouse = FALSE;
        client->pointer_style_set = FALSE; client->pointer_hidden = 0;
        client->surface_height = client->surface_events = 0; client->surface_next = NULL;
        client->key_head = client->key_count = 0;
        memset(&client->input_filter, 0, sizeof(client->input_filter));
        memset(client->input_result, 0, sizeof(client->input_result));
        client->owner = run;
        flags = cuis_input_lock();
        if (last_aes_id==32767 || next_handle > 0x7fffffffUL) {
            cuis_input_unlock(flags);
            kproc_release(process); kfree(client); return ENSMEM;
        }
        client->aes_id = ++last_aes_id;
        client->handle = next_handle++;
        if (handle == CUIS_SESSION_NEW) {
            CUIS_CLIENT **tail=&clients;
            while (*tail) tail=&(*tail)->next;
            client->next=NULL; *tail=client; /* Preserve existing default binding. */
        } else { client->next=clients; clients=client; }
        cuis_input_unlock(flags);
        return (LONG)client->handle;
    case CUIS_SESSION_QUERY:
    case CUIS_SESSION_END:
        if (handle > 0x7fffffffULL) return EINVAL;
        client = owned_client(handle);
        if (!client) return EACCDN;
        if (function == CUIS_SESSION_END) session_exit_client(client);
        return E_OK;
    default:
        return EINVFN;
    }
}

static CUIS_CLIENT *find_handle(UQUAD handle)
{
    CUIS_CLIENT *client;
    for (client = clients; client && client->handle != handle; client = client->next) ;
    return client;
}

/* A closed cohort coordinates opaque requests, acknowledgements and session
 * exits. It never decodes a GUI message or chooses application policy. */
static void cohort_clear(void)
{
    CUIS_CLIENT *client;
    for (client = clients; client; client = client->next) client->cohort_id = 0;
    memset(&cohort,0,sizeof(cohort));
}
static void cohort_leave(CUIS_CLIENT *client)
{
    if (cohort.owner == client) cohort_clear();
    else if (cohort.owner && client->cohort_id == cohort.token) {
        if (!client->cohort_accepted && cohort.remaining) cohort.remaining--;
        client->cohort_id = 0;
    }
}
static ULONG cohort_work(CUIS_CLIENT *client)
{
    if (!cohort.owner) return 0;
    if (client == cohort.owner) {
        ULONG space=CUIS_STREAM_BYTES-client->stream_bytes;
        if (cohort.phase == BATCH_REPLIED) {
            ULONG bytes=cohort.reply_publish_bytes ? cohort.reply_publish_bytes:cohort.bytes;
            if (space >= bytes) return CUIS_BATCH_REPLY;
        } else if (cohort.phase == BATCH_SEALED && !cohort.remaining && space >= cohort.bytes)
            return CUIS_BATCH_DRAINED;
    } else if (cohort.phase == BATCH_SEALED && client->cohort_id == cohort.token) {
        if (!client->cohort_delivered && client->cohort_bytes &&
            CUIS_STREAM_BYTES-client->stream_bytes >= client->cohort_bytes) return CUIS_BATCH_REQUEST;
        if (client->cohort_delivered && !client->cohort_exit && !client->cohort_accepted &&
            !client->cohort_unread) return CUIS_BATCH_ACCEPT;
    }
    return 0;
}
static BOOL cohort_ready(CUIS_CLIENT *client) { return cohort_work(client) != 0; }

/* AES IDs occupy only the low 15 bits. For a receipt delivered to its own
 * endpoint, the first entry records the packet length. Its sender is the
 * receiving endpoint itself, and the rest of the entries still carry its ID. */
#define STREAM_RECEIPT_START 0x8000U

/* The caller holds input exclusion and has reserved ring capacity. */
static void stream_append(CUIS_CLIENT *client, const UBYTE *data, ULONG bytes, UWORD sender,
                          BOOL own_receipt)
{
    ULONG at = (client->stream_head+client->stream_bytes)%CUIS_STREAM_BYTES;
    ULONG first = CUIS_STREAM_BYTES-at, i;
    UWORD *senders = (UWORD *)(client->stream_data+CUIS_STREAM_BYTES);
    if (first > bytes) first = bytes;
    memcpy(client->stream_data+at,data,first);
    if (first < bytes) memcpy(client->stream_data,data+first,bytes-first);
    for (i = 0; i < bytes; i++) senders[(at+i)%CUIS_STREAM_BYTES] = (UWORD)sender;
    if (own_receipt) senders[at] = STREAM_RECEIPT_START | (UWORD)bytes;
    client->stream_bytes += bytes;
}
LONG cuis_endpoint_barrier(UQUAD session, UQUAD action, UQUAD token)
{
    CUIS_CLIENT *client, *peer;
    UQUAD flags;
    LONG result=E_OK;
    if (session>0x7fffffffULL || token>0x7fffffffULL || action>CUIS_BARRIER_RELEASE)
        return EINVAL;
    flags=cuis_input_lock();
    client=owned_client(session);
    if (!client) { result=EACCDN; goto out; }
    if (action==CUIS_BARRIER_RELEASE) {
        if (cohort.owner!=client || cohort.token!=token) result=EACCDN;
        else cohort_clear();
        goto out;
    }
    if (token) { result=EINVAL; goto out; }
    if (cohort.owner || console_owner || mouse_owner || keyboard_owner || pointer_capture ||
        background_capture || surface_capture || display_owner) { result=EAGAIN; goto out; }
    if (next_cohort==0x7fffffffUL) { result=ENSMEM; goto out; }
    if (!client->stream_data) client->stream_data=kalloc(CUIS_STREAM_BYTES*(1+sizeof(UWORD)));
    if (!client->stream_data) { result=ENSMEM; goto out; }
    cohort.owner=client;
    cohort.token=++next_cohort;
    cohort.phase=BATCH_STAGING;
    cohort.sender=client->aes_id;
    for (peer=clients;peer;peer=peer->next) if (peer!=client) {
        peer->cohort_id=cohort.token;
        peer->cohort_bytes=peer->cohort_unread=0;
        peer->cohort_delivered=peer->cohort_accepted=peer->cohort_exit=FALSE;
        cohort.remaining++;
    }
    result=(LONG)cohort.token;
out:
    cuis_input_unlock(flags);
    return result;
}

LONG cuis_stream_batch(UQUAD session, UQUAD command, UQUAD a, UQUAD b, UQUAD c, UQUAD d)
{
    ULONG function=(ULONG)(command>>32), token=(ULONG)command;
    CUIS_CLIENT *client, *peer;
    UQUAD flags;
    UBYTE data[CUIS_BATCH_BYTES];
    ULONG length=0, work;
    LONG result=E_OK;
    BOOL owner;
    UQUAD address=0;
    if (session>0x7fffffffULL || token>0x7fffffffUL) return EINVAL;
    if (function>CUIS_BATCH_SETTLE) return EINVFN;
    flags=cuis_input_lock();
    client=owned_client(session);
    if (!client) { result=EACCDN; goto out; }
    owner=cohort.owner==client;
    if (function == CUIS_BATCH_QUERY) {
        if (token > CUIS_BATCH_RESULT_BYTES || a || b || c || d) result = EINVAL;
        else if (token >= CUIS_BATCH_RESULT_ID) {
            /* Results remain attributable after refusal clears the cohort,
             * and retain their old generation if a new operation starts. */
            if (!client->cohort_read_result || !client->cohort_read_token) result = EFILNF;
            else if (token == CUIS_BATCH_RESULT_ID) result = (LONG)client->cohort_read_token;
            else result = token == CUIS_BATCH_RESULT_OFFSET ? (LONG)client->cohort_read_offset : (LONG)client->cohort_read_bytes;
        }
        else if (!cohort.owner || (!owner && client->cohort_id != cohort.token)) result = EFILNF;
        else if (token == CUIS_BATCH_STATE) result = owner ? (LONG)cohort.phase : EACCDN;
        else if (token == CUIS_BATCH_READ_OFFSET || token == CUIS_BATCH_READ_BYTES) {
            if (owner || cohort.phase != BATCH_SEALED || client->cohort_read_result || client->cohort_read_token != cohort.token) result = EFILNF;
            else result = token == CUIS_BATCH_READ_OFFSET ? (LONG)client->cohort_read_offset : (LONG)client->cohort_read_bytes;
        }
        else result = token == CUIS_BATCH_ID ? (LONG)cohort.token : (LONG)cohort_work(client);
        goto out;
    }
    if (!cohort.owner || cohort.token != token || (!owner && client->cohort_id != token)) {
        result = EACCDN; goto out;
    }
    if (function==CUIS_BATCH_SETTLE && !a && !b && !c && !d) {
        if (owner || cohort_work(client)!=CUIS_BATCH_ACCEPT) result=EAGAIN;
        else { client->cohort_accepted=TRUE; cohort.remaining--; }
        goto out;
    }
    work=cohort_work(client);
    if (function==CUIS_BATCH_READ) {
        if (work!=CUIS_BATCH_REQUEST && work!=CUIS_BATCH_REPLY) { result=EAGAIN; goto out; }
        length=owner ? cohort.bytes:client->cohort_bytes;
        if (b>CUIS_BATCH_BYTES || b<length || c || d) { result=ERANGE; goto out; }
        memcpy(data,owner ? cohort.data:client->cohort_data,length);
        cuis_input_unlock(flags);
        if (!kproc_copy_to_user(a,data,length)) return EIMBA;
        flags=cuis_input_lock();
        client=owned_client(session);
        result=client && cohort.owner && cohort.token==token && cohort_work(client)==work ?
               (LONG)length:EAGAIN;
        goto out;
    }
    if (function==CUIS_BATCH_PUBLISH) {
        WORD sender;
        if (!owner) {
            if (a || b || c || d) { result=EINVAL; goto out; }
            if (work!=CUIS_BATCH_REQUEST) { result=EAGAIN; goto out; }
            client->cohort_unread=client->stream_bytes+client->cohort_bytes;
            stream_append(client,client->cohort_data,client->cohort_bytes,cohort.owner->aes_id,FALSE);
            client->cohort_delivered=TRUE;
            goto out;
        }
        if (c>1 || (d!=CUIS_BATCH_DRAINED && d!=CUIS_BATCH_REPLY)) { result=EINVAL; goto out; }
        /* The bytes were chosen for the caller's observed work state. A
         * refusal may arrive between QUERY and PUBLISH or during copyin. */
        if (work!=d) { result=EAGAIN; goto out; }
        if ((!a && (b || work==CUIS_BATCH_DRAINED)) ||
            (a && (!b || b>CUIS_BATCH_BYTES || (work==CUIS_BATCH_DRAINED && b!=cohort.bytes))) ||
            (work==CUIS_BATCH_REPLY && cohort.reply_publish_bytes &&
             (a ? b:cohort.bytes)!=cohort.reply_publish_bytes)) {
            result=EINVAL;
            goto out;
        }
        if (a) {
            length=(ULONG)b;
            cuis_input_unlock(flags);
            if (!kproc_copy_from_user(data,a,length)) return EIMBA;
            flags=cuis_input_lock();
            client=owned_client(session);
            if (!client || cohort.owner!=client || cohort.token!=token) {
                result=EACCDN;
                goto out;
            }
            if (cohort_work(client)!=d) { result=EAGAIN; goto out; }
        } else length=cohort.bytes;
        if (CUIS_STREAM_BYTES-client->stream_bytes<length) { result=EAGAIN; goto out; }
        sender=cohort.sender;
        client->cohort_result_token=cohort.token;
        client->cohort_result_bytes=length;
        client->cohort_result_unread=client->stream_bytes+length;
        stream_append(client,a ? data:cohort.data,length,sender,FALSE);
        if (c) cohort_clear(); /* Generic barrier disposition selected by the owner. */
        else cohort.phase=CUIS_BATCH_FINISHED;
        goto out;
    }
    if (function==CUIS_BATCH_SEAL) {
        if (!owner || cohort.phase!=BATCH_STAGING || !a || a>CUIS_BATCH_BYTES || b>CUIS_BATCH_BYTES || c || d) {
            result=EINVAL;
            goto out;
        }
        for (peer=clients;peer;peer=peer->next)
            if (peer->cohort_id==token && !peer->cohort_bytes) { result=EAGAIN; goto out; }
        cohort.bytes=(ULONG)a; /* Only the expected size, supplied at seal. */
        cohort.reply_publish_bytes=(ULONG)b;
        cohort.phase=BATCH_SEALED;
        goto out;
    }
    if (function == CUIS_BATCH_STAGE) {
        if (!owner || cohort.phase != BATCH_STAGING || a > 0x7fffffffULL || !c || c > CUIS_BATCH_BYTES || d > 1) {
            result = EINVAL; goto out;
        }
        address = b; length = (ULONG)c;
    } else if (function == CUIS_BATCH_SETTLE) {
        if (owner || cohort.phase != BATCH_SEALED || !client->cohort_bytes || !a || !b || b > CUIS_BATCH_BYTES || d ||
            c > client->cohort_bytes || (c && (!client->cohort_delivered ||
            client->cohort_unread > client->cohort_bytes-c))) {
            result = EACCDN; goto out;
        }
        address = a; length = (ULONG)b;
    } else { result = EINVFN; goto out; }
    cuis_input_unlock(flags);
    if (!kproc_copy_from_user(data,address,length)) return EIMBA;
    flags = cuis_input_lock();
    client = owned_client(session);
    if (!client || !cohort.owner || cohort.token != token) {
        result = EACCDN; goto out;
    }
    if (function == CUIS_BATCH_STAGE) {
        peer = find_handle(a);
        if (cohort.owner != client || cohort.phase != BATCH_STAGING) result = EACCDN;
        else if (!peer || peer->cohort_id != token) result = EFILNF;
        else {
            if (!peer->stream_data) peer->stream_data = kalloc(CUIS_STREAM_BYTES*(1+sizeof(UWORD)));
            if (!peer->stream_data) result = ENSMEM;
            else {
                memcpy(peer->cohort_data,data,length); peer->cohort_bytes = length;
                peer->cohort_exit = (BOOL)d;
            }
        }
    } else if (client->cohort_id != token || cohort.phase != BATCH_SEALED || !client->cohort_bytes ||
        c > client->cohort_bytes || (c && (!client->cohort_delivered ||
        client->cohort_unread > client->cohort_bytes-c)))
        result = EACCDN;
    else {
        memcpy(cohort.data,data,length); cohort.bytes = length;
        cohort.sender = (WORD)client->aes_id; cohort.phase = BATCH_REPLIED;
    }
out:
    cuis_input_unlock(flags); return result;
}

/* Copy through a stack snapshot: user access may schedule, fault, or remove
 * a session. Never carry a client pointer across a user copy. Session handles
 * are never recycled, including after an explicit deregistration. */
LONG cuis_entry_service(ULONG function, UQUAD session, UQUAD slot, UQUAD peer, UQUAD address, UQUAD bytes)
{
    CUIS_CLIENT *client, *owner;
    UBYTE data[CUIS_ENTRY_BYTES];
    UQUAD flags;
    ULONG length;
    LONG result;
    if (slot >= CUIS_ENTRY_LIMIT || session > 0x7fffffffULL) return EINVAL;
    if (function != CUIS_ENTRY_PUBLISH && function != CUIS_ENTRY_OWNER && function != CUIS_ENTRY_READ) return EINVFN;
    client = *find_owner(run);
    if (!client || client->handle != session) return EACCDN;
    if (function == CUIS_ENTRY_PUBLISH) {
        if (!bytes || bytes > CUIS_ENTRY_BYTES || peer) return EINVAL;
        if (!kproc_copy_from_user(data,address,(ULONG)bytes)) return EIMBA;
    } else if (function == CUIS_ENTRY_READ && (peer > 0x7fffffffULL || bytes > CUIS_ENTRY_BYTES)) return EINVAL;
    flags = cuis_input_lock();
    client = *find_owner(run);
    if (!client || client->handle != session) { cuis_input_unlock(flags); return EACCDN; }
    owner = directory_entries[slot].owner;
    if (function == CUIS_ENTRY_PUBLISH) {
        if (owner) result = EAGAIN;
        else {
            memcpy(directory_entries[slot].data,data,(ULONG)bytes);
            directory_entries[slot].bytes = (ULONG)bytes;
            directory_entries[slot].owner = client;
            result = (LONG)slot;
        }
    } else if (!owner) result = EFILNF;
    else if (function == CUIS_ENTRY_OWNER) result = (LONG)owner->handle;
    else if (owner->handle != peer) result = EAGAIN;
    else if (bytes < directory_entries[slot].bytes) result = ERANGE;
    else {
        length = directory_entries[slot].bytes;
        memcpy(data,directory_entries[slot].data,length);
        result = (LONG)length;
    }
    cuis_input_unlock(flags);
    if (function == CUIS_ENTRY_READ && result >= 0 &&
        !kproc_copy_to_user(address,data,(ULONG)result)) return EIMBA;
    return result;
}

/* Labels are opaque bytes. Filename/GEM naming policy belongs to libaes. */
LONG cuis_directory_service(ULONG function, UQUAD a, UQUAD b, UQUAD c)
{
    CUIS_CLIENT *client = function==CUIS_SESSION_LABEL ? owned_client(a) : *find_owner(run), *peer, *found = NULL;
    UBYTE label[CUIS_LABEL_MAX];
    if (!client) return EACCDN;
    if (function == CUIS_LABEL_FIND) {
        if (!b || b > CUIS_LABEL_MAX) return EINVAL;
        if (!kproc_copy_from_user(label, a, (ULONG)b)) return EIMBA;
        for (peer = clients; peer; peer = peer->next)
            if (peer->label_length == b && !memcmp(peer->label, label, (ULONG)b) &&
                (!found || peer->handle < found->handle)) found = peer;
        return found ? (LONG)found->handle : EFILNF;
    }
    if (a > 0x7fffffffULL) return EINVAL;
    if (a != client->handle) return EACCDN;
    if (function == CUIS_SESSION_LABEL) {
        if (c > CUIS_LABEL_MAX) return EINVAL;
        if (c && !kproc_copy_from_user(label, b, (ULONG)c)) return EIMBA;
        if (c) memcpy(client->label, label, (ULONG)c);
        client->label_length = (ULONG)c;
        return E_OK;
    }
    return EINVFN;
}

/* Enumeration uses non-recycled session handles instead of mutable list
 * offsets. Snapshot opaque labels before copyout, which can schedule or
 * terminate a client. No peer pointer survives a user copy. */
LONG cuis_peer_service(ULONG function, UQUAD session, UQUAD handle, UQUAD field, UQUAD address, UQUAD bytes)
{
    CUIS_CLIENT *client, *peer, *selected = NULL;
    UBYTE label[CUIS_LABEL_MAX];
    UQUAD flags;
    LONG result = EFILNF;
    if (session > 0x7fffffffULL) return EINVAL;
    flags = cuis_input_lock();
    client = owned_client(session);
    if (!client) { cuis_input_unlock(flags); return EACCDN; }
    if (function == CUIS_SESSION_TAG) {
        if (handle > 0x7fffffffULL) result = EINVAL;
        else { client->tag = (ULONG)handle; result = E_OK; }
    } else if (function == CUIS_PEER_NEXT) {
        if (handle > 0x7fffffffULL && handle != ~0ULL) result = EINVAL;
        else {
            for (peer = clients; peer; peer = peer->next)
                if ((handle == ~0ULL || peer->handle > handle) &&
                    (!selected || peer->handle < selected->handle)) selected = peer;
            if (selected) result = (LONG)selected->handle;
        }
    } else if (function == CUIS_PEER_RAISE) {
        CUIS_WINDOW **link, *window, *selected_windows = NULL, **tail = &selected_windows;
        if (handle > 0x7fffffffULL) result = EINVAL;
        else if (!(peer = find_handle(handle))) result = EFILNF;
        else if (console_owner || (display_owner && display_owner != client) || mouse_owner || keyboard_owner ||
                 pointer_capture || background_capture || surface_capture) result = EAGAIN;
        else {
            /* Extract one client's windows without reversing their order or
             * changing the relative order of the other clients' windows. */
            for (link = &window_front; (window = *link) != NULL; ) {
                if (window->client != peer) link = &window->znext;
                else { *link = window->znext; *tail = window; tail = &window->znext; }
            }
            if (selected_windows) {
                *tail = window_front; window_front = selected_windows;
                set_focus(selected_windows);
            } else {
                if (windowless_focus != peer) { set_focus(NULL); windowless_focus = peer; }
                surface_focus_pending = TRUE; surface_focus();
            }
            cancel_background_controls(); route_pointer(0); damage_windows();
            result = E_OK;
        }
    } else if (function != CUIS_PEER_QUERY) result = EINVFN;
    else if (field > CUIS_PEER_HANDLE || handle > 0x7fffffffULL || bytes > CUIS_LABEL_MAX) result = EINVAL;
    else if (field == CUIS_PEER_HANDLE) {
        if (!handle || handle>32767 || address || bytes) result=EINVAL;
        else {
            for (peer=clients; peer; peer=peer->next)
                if (peer->aes_id==handle) { result=(LONG)peer->handle; break; }
        }
    } else if (field == CUIS_PEER_BACKGROUND || field == CUIS_PEER_ACTIVE) {
        if (handle || address || bytes) result = EINVAL;
        else {
            selected = field == CUIS_PEER_BACKGROUND ? background_front : console_owner ? NULL :
                focus_window ? focus_window->client : windowless_focus ? windowless_focus :
                background_front ? background_front : surface_owner;
            if (selected) result = (LONG)selected->handle;
        }
    } else if ((peer = find_handle(handle)) != NULL) {
        if (field == CUIS_PEER_LABEL) {
            if (bytes < peer->label_length) result = ERANGE;
            else {
                result = (LONG)peer->label_length;
                if (result) memcpy(label,peer->label,(ULONG)result);
            }
        } else if (field == CUIS_PEER_IDENTITY) {
            if (bytes != sizeof(CUIS_PEER_IDENTITY_DATA)) result = EINVAL;
            else {
                CUIS_PEER_IDENTITY_DATA identity;
                UQUAD number = kproc_ref_number(peer->process);
                identity.client_id = peer->aes_id;
                identity.process_low = (ULONG)number;
                identity.process_high = (ULONG)(number >> 32);
                identity.reserved = 0;
                memcpy(label, &identity, sizeof(identity));
                result = sizeof(identity);
            }
        } else if (address || bytes) result = EINVAL;
        else if (field == CUIS_PEER_TAG) result = (LONG)peer->tag;
        else result = (peer->surface_height ? CUIS_PEER_HAS_SURFACE : 0) |
                      (peer->background_registered ? CUIS_PEER_HAS_BACKGROUND : 0);
    }
    cuis_input_unlock(flags);
    if (function == CUIS_PEER_QUERY && (field == CUIS_PEER_LABEL || field == CUIS_PEER_IDENTITY) && result > 0 &&
        !kproc_copy_to_user(address,label,(ULONG)result)) return EIMBA;
    return result;
}

/* Geometry slots contain sign-extended LONGs, not truncated machine words.
 * Positive extents and representable exclusive right/bottom edges keep later
 * intersection arithmetic well defined. Negative origins are permitted. */
static BOOL valid_geometry(UQUAD x, UQUAD y, UQUAD width, UQUAD height)
{
    return x == (UQUAD)(QUAD)(LONG)x && y == (UQUAD)(QUAD)(LONG)y &&
           width > 0 && width <= 0x7fffffffULL &&
           height > 0 && height <= 0x7fffffffULL &&
           (QUAD)x + (QUAD)width <= 0x7fffffffLL &&
           (QUAD)y + (QUAD)height <= 0x7fffffffLL;
}

static UWORD window_identifier(void)
{
    UBYTE used[CUIS_WINDOW_LIMIT + 1] = { 0 };
    CUIS_CLIENT *client;
    CUIS_WINDOW *window;
    UWORD id;
    for (client = clients; client; client = client->next)
        for (window = client->windows; window; window = window->next) {
            if (!window->identifier || window->identifier > CUIS_WINDOW_LIMIT) return 0;
            used[window->identifier] = 1;
        }
    for (id = 1; id <= CUIS_WINDOW_LIMIT; id++)
        if (!used[id]) return id;
    return 0; /* The global quota is checked before allocating a window. */
}

LONG cuis_window_service(ULONG function, UQUAD a, UQUAD b, UQUAD c,
                         UQUAD d, UQUAD e)
{
    CUIS_CLIENT *client;
    CUIS_WINDOW **link, **back, *window;
    UQUAD flags;
    BOOL changed;

    if (!((function >= CUIS_WINDOW_CREATE && function <= CUIS_WINDOW_LOWER) ||
          function == CUIS_FOCUS_QUERY ||
          function == CUIS_WINDOW_IDENTIFY || function == CUIS_WINDOW_OUTSET || function == CUIS_WINDOW_POLICY ||
          function == CUIS_WINDOW_CONTENT || function == CUIS_WINDOW_CORNER)) return EINVFN;
    client = *find_owner(run);
    if (!client) return EACCDN;
    if (function == CUIS_WINDOW_CREATE) {
        if (display_owner && display_owner != client) return EAGAIN;
        if (!valid_geometry(a, b, c, d)) return EINVAL;
        if (window_total >= CUIS_WINDOW_LIMIT || client->window_count >= CUIS_WINDOWS_PER_SESSION ||
            next_window_handle > 0x7fffffffUL) return ENSMEM;
        window = kalloc(sizeof(*window));
        if (!window) return ENSMEM;
        window->identifier = window_identifier();
        if (!window->identifier) { kfree(window); return ENSMEM; }
        window->references = 1; window->retired = FALSE;
        window->client = client;
        window->handle = next_window_handle++;
        window->znext = NULL;
        window->display_regions = window->pending_regions = NULL; window->display_regions_valid = FALSE;
        window->display_region_count = 0;
        window->corner_width = window->corner_height = 0;
        window->content_left = window->content_top = window->content_right = window->content_bottom = 0;
        window->control_head = window->control_count = 0; window->control_overflow = FALSE;
        window->outset_right = window->outset_bottom = 0;
        window->visible = FALSE;
        window->managed_activation = FALSE; window->notices = 0;
        window->redraw = FALSE;
        window->key_head = window->key_count = 0;
        window->pointer_head = window->pointer_count = 0;
        window->pointer_overflow = FALSE;
        window->x = (LONG)a; window->y = (LONG)b;
        window->width = (LONG)c; window->height = (LONG)d;
        /* Mouse-grab IRQ routing traverses this list, including hidden
         * entries. Publish only a fully initialized node under its IRQ mask. */
        flags = cuis_input_lock();
        window->next = client->windows;
        client->windows = window;
        client->window_count++;
        window_total++;
        cuis_input_unlock(flags);
        return (LONG)window->handle;
    }
    if (a > 0x7fffffffULL) return EINVAL;
    for (link = &client->windows; *link && (*link)->handle != a;
         link = &(*link)->next) ;
    window = *link;
    if (!window) return EACCDN;
    if (function == CUIS_WINDOW_IDENTIFY) return window->identifier;
    if (function == CUIS_FOCUS_QUERY) return focus_window == window ? 1 : 0;
    if (display_owner && display_owner != client) return EAGAIN;
    switch (function) {
    case CUIS_WINDOW_DESTROY:
        if (window->pending_regions) kfree(window->pending_regions);
        if (window->display_regions) kfree(window->display_regions);
        hide_window(window);
        *link = window->next;
        client->window_count--;
        window_total--;
        window_retire(window);
        break;
    case CUIS_WINDOW_CONFIGURE:
        if (!valid_geometry(b, c, d, e) ||
            d + window->outset_right > 0x7fffffffULL || e + window->outset_bottom > 0x7fffffffULL ||
            (QUAD)b + (QUAD)d + window->outset_right > 0x7fffffffLL ||
            (QUAD)c + (QUAD)e + window->outset_bottom > 0x7fffffffLL) return EINVAL;
        if (window->x == (LONG)b && window->y == (LONG)c &&
            window->width == (LONG)d && window->height == (LONG)e) break;
        flags = cuis_input_lock();
        cancel_controls(window);
        window->x = (LONG)b; window->y = (LONG)c;
        window->width = (LONG)d; window->height = (LONG)e;
        route_pointer(0);
        cuis_input_unlock(flags);
        if (window->visible) damage_windows();
        break;
    case CUIS_WINDOW_CORNER:
        /* Generic bottom-right control rectangle, independent of content
         * insets and current size. Zero in either dimension disables it. */
        if (b > 32767 || c > 32767) return EINVAL;
        flags = cuis_input_lock();
        cancel_controls(window);
        window->corner_width = b; window->corner_height = c;
        route_pointer(0);
        cuis_input_unlock(flags);
        break;
    case CUIS_WINDOW_CONTENT:
        /* Insets are independent of current size so hidden windows can be
         * configured before opening; an empty content area is permitted. */
        if (b > 32767 || c > 32767 || d > 32767 || e > 32767) return EINVAL;
        flags = cuis_input_lock();
        cancel_controls(window);
        window->content_left = b; window->content_top = c;
        window->content_right = d; window->content_bottom = e;
        route_pointer(0);
        cuis_input_unlock(flags);
        break;
    case CUIS_WINDOW_POLICY:
        if (b > 1) return EINVAL;
        flags = cuis_input_lock();
        window->managed_activation = (BOOL)b;
        window->notices = b && window->visible ? CUIS_NOTICE_REDRAW : 0;
        cuis_input_unlock(flags);
        break;
    case CUIS_WINDOW_OUTSET:
        if (b > 0xffffULL || c > 0xffffULL ||
            (QUAD)window->width + (QUAD)b > 0x7fffffffLL || (QUAD)window->height + (QUAD)c > 0x7fffffffLL ||
            (QUAD)window->x + window->width + (QUAD)b > 0x7fffffffLL ||
            (QUAD)window->y + window->height + (QUAD)c > 0x7fffffffLL) return EINVAL;
        window->outset_right = (UWORD)b; window->outset_bottom = (UWORD)c;
        if (window->visible) damage_windows();
        break;
    case CUIS_WINDOW_SHOW:
        if (window->visible) break;
        flags = cuis_input_lock();
        window->visible = TRUE;
        window->znext = window_front;
        window_front = window;
        cancel_background_controls();
        if (window->managed_activation) set_focus(window);
        route_pointer(0);
        cuis_input_unlock(flags);
        damage_windows();
        break;
    case CUIS_WINDOW_HIDE:
        hide_window(window);
        break;
    case CUIS_WINDOW_RAISE:
        if (!window->visible) return EINVAL;
        flags = cuis_input_lock();
        window->notices &= ~CUIS_NOTICE_ACTIVATE;
        if (window == window_front) {
            changed = window->managed_activation && set_focus(window);
            cuis_input_unlock(flags);
            if (changed) damage_windows();
            break;
        }
        unlink_visible(window);
        window->znext = window_front;
        window_front = window;
        cancel_background_controls();
        if (window->managed_activation) set_focus(window);
        route_pointer(0);
        cuis_input_unlock(flags);
        damage_windows();
        break;
    case CUIS_WINDOW_LOWER:
        if (!window->visible) return EINVAL;
        if (!window->znext) break;
        flags = cuis_input_lock();
        unlink_visible(window);
        for (back = &window_front; *back; back = &(*back)->znext) ;
        *back = window;
        cancel_background_controls();
        if (window->managed_activation && focus_window == window) set_focus(window_front);
        route_pointer(0);
        cuis_input_unlock(flags);
        damage_windows();
        break;
    }
    return E_OK;
}

/* Multitasking GEM resets only the caller, retaining its live session. */
LONG cuis_windows_reset(UQUAD handle)
{
    CUIS_CLIENT *client;
    LONG result;
    UQUAD flags;
    if (handle > 0x7fffffffULL) return EINVAL;
    flags = cuis_input_lock();
    client = *find_owner(run);
    if (!client || client->handle != handle) { cuis_input_unlock(flags); return EACCDN; }
    if (mouse_owner == client) end_mouse();
    if (keyboard_owner == client) end_keyboard();
    cuis_input_unlock(flags);
    result = cuis_display_lock(handle,1,1);
    if (result != E_OK) return result;
    while (client->windows) {
        result = cuis_window_service(CUIS_WINDOW_DESTROY,client->windows->handle,0,0,0,0);
        if (result != E_OK) { (void)cuis_display_lock(handle,0,0); return result; }
    }
    flags = cuis_input_lock();
    client->pointer_hidden = 0;
    if (surface_painter == client) { surface_painter = NULL; surface_paint_height = 0; }
    clear_display_regions(client);
    display_depth = 0; display_owner = NULL;
    surface_focus(); cuis_pointer_sync();
    cuis_input_unlock(flags); return E_OK;
}

/* User-output access can tear down the process/window. Resolve identities
 * again before committing or discarding the fault-cleanup-owned candidate. */
static LONG finish_region_refresh(PD *owner, ULONG session, ULONG handle,
                                   CUIS_RECT *candidate, ULONG count, BOOL commit)
{
    CUIS_CLIENT *client = *find_owner(owner);
    CUIS_WINDOW *window;
    if (!client || client->handle != session) return EACCDN;
    if (handle == 0x80000000UL) window = client->background;
    else for (window = client->windows; window && window->handle != handle; window = window->next) ;
    if (!window || window->pending_regions != candidate) return EACCDN;
    if (commit && display_owner == client) {
        if (window->display_regions) kfree(window->display_regions);
        window->display_regions = window->pending_regions;
        window->display_region_count = count;
        window->display_regions_valid = TRUE;
        window->pending_regions = NULL;
        return E_OK;
    }
    if (window->pending_regions) kfree(window->pending_regions);
    window->pending_regions = NULL;
    return commit ? EACCDN : E_OK;
}

static LONG region_service(UQUAD handle, UQUAD index, UQUAD x, UQUAD y,
                            UQUAD width, UQUAD height, BOOL background)
{
    CUIS_CLIENT *client;
    CUIS_WINDOW *window;
    CUIS_RECT *rects = NULL, rect;
    ULONG count = 0, session;
    LONG result;
    PD *owner = run;
    BOOL refresh = FALSE;
    if (handle > 0x7fffffffULL || index > 0xffffffffULL) return EINVAL;
    client = *find_owner(run);
    if (!client) return EACCDN;
    if (background) {
        SCREEN_MODE_DESC mode;
        if (handle != client->handle) return EACCDN;
        if (!client->background) {
            client->background = kalloc(sizeof(*client->background));
            if (!client->background) return ENSMEM;
            memset(client->background,0,sizeof(*client->background));
        }
        window = client->background;
        screen_get_current_mode_desc(&mode);
        window->width = mode.width; window->height = mode.height;
        window->visible = TRUE;
        handle = 0x80000000UL;
    } else {
        for (window = client->windows; window && window->handle != handle; window = window->next) ;
        if (!window) return EACCDN;
    }
    session = client->handle;
    if (window->pending_regions) return EAGAIN;
    if (display_owner == client) {
        /* FIRST refreshes, NEXT retains its snapshot even if an occluding
         * peer exits. Per-window caches also allow interleaved GEM loops. */
        if (!index || !window->display_regions_valid) {
            result = visible_regions(window, &rects, &count);
            if (result < 0) return result;
            window->pending_regions = rects;
            refresh = TRUE;
            if (index >= count) {
                result = finish_region_refresh(owner, session, (ULONG)handle, rects, count, TRUE);
                return result < 0 ? result : 0;
            }
            rect = rects[(ULONG)index];
        } else {
            if (index >= window->display_region_count) return 0;
            rect = window->display_regions[(ULONG)index];
        }
    } else {
        result = visible_regions(window, &rects, &count);
        if (result < 0) return result;
        if (index >= count) { if (rects) kfree(rects); return 0; }
        rect = rects[(ULONG)index];
        kfree(rects);
    }
    if (!kproc_validate_user_write(x, sizeof(LONG)) || !kproc_validate_user_write(y, sizeof(LONG)) ||
        !kproc_validate_user_write(width, sizeof(LONG)) || !kproc_validate_user_write(height, sizeof(LONG)) ||
        !kproc_copy_to_user(x, &rect.x, sizeof(LONG)) || !kproc_copy_to_user(y, &rect.y, sizeof(LONG)) ||
        !kproc_copy_to_user(width, &rect.width, sizeof(LONG)) || !kproc_copy_to_user(height, &rect.height, sizeof(LONG))) {
        if (refresh) (void)finish_region_refresh(owner, session, (ULONG)handle, rects, count, FALSE);
        return EIMBA;
    }
    if (refresh) {
        result = finish_region_refresh(owner, session, (ULONG)handle, rects, count, TRUE);
        if (result < 0) return result;
    }
    return 1;
}

LONG cuis_region_service(UQUAD handle, UQUAD index, UQUAD x, UQUAD y,
                         UQUAD width, UQUAD height)
{
    return region_service(handle,index,x,y,width,height,FALSE);
}
LONG cuis_background_region(UQUAD handle, UQUAD index, UQUAD x, UQUAD y,
                             UQUAD width, UQUAD height)
{
    return region_service(handle,index,x,y,width,height,TRUE);
}

/* 0 retains legacy native VDI behavior; 1 requires the immutable owned
 * snapshot. A different update owner blocks native screen writes. */
LONG cuis_vdi_policy(void)
{
    if (console_owner) return EAGAIN;
    if (display_owner) return display_owner->owner == run ? 1 : EAGAIN;
    return *find_owner(run) ? EACCDN : 0;
}
BOOL cuis_vdi_clip(ULONG index, CUIS_RECT *rect)
{
    if (display_owner) {
        if (display_owner->owner != run || index) return FALSE;
        *rect = display_clip;
        if (surface_owner && surface_owner != display_owner && surface_painter != display_owner) {
            LONG cut = surface_owner->surface_height;
            if (cut > rect->height) cut = rect->height;
            rect->height -= cut; rect->y += cut;
        }
        return TRUE;
    }
    return FALSE;
}

static BOOL window_ready(const CUIS_WINDOW *window, ULONG events)
{
    return window && (((events & CUIS_EVENT_KEY) && focus_window == window && window->key_count) ||
        ((events & CUIS_EVENT_POINTER) && (window->pointer_count || window->pointer_overflow)) ||
        ((events & CUIS_EVENT_REDRAW) && window->redraw) ||
        ((events & CUIS_EVENT_CONTROL) && (window->control_overflow || (!mouse_owner && window->control_count))));
}

#if !CONF_WITH_CUIS_POLL
typedef struct {
    CUIS_CLIENT *client;
    CUIS_WINDOW *window;
    ULONG events, start, duration;
    LONG timeout;
} CUIS_WAIT;

/* A scheduler predicate sees kernel-owned state only, with IRQs masked. */
static BOOL wait_ready(void *argument)
{
    CUIS_WAIT *wait = argument;
    CUIS_WINDOW *window = wait->window;
    ULONG events = wait->events;
    if (wait->client->retired || (window && window->retired)) return TRUE;
    if (window && (!window->visible || (events == CUIS_EVENT_KEY && focus_window != window))) return TRUE;
    if (window_ready(window,events)) return TRUE;
    return wait->timeout >= 0 && (ULONG)(cuis_input_ticks() - wait->start) >= wait->duration;
}

/* One retained wait scope. No input queue is consumed here: READY only
 * advertises data for the separate read operation. Cancel wins before ready.
 * The predicate is unpublished by ksched before these references are put. */
static LONG finish_event_wait(CUIS_WAIT *wait, UQUAD flags, LONG result, BOOL cancel)
{
    if (wait->window) window_put(wait->window);
    client_put(wait->client);
    if (cancel) return cancel_after_unlock(flags);
    cuis_input_unlock(flags);
    return result;
}

static LONG wait_events(CUIS_CLIENT *client, CUIS_WINDOW *window, ULONG events, UQUAD argument)
{
    LONG timeout;
    ULONG duration = 0;
    UQUAD flags;
    CUIS_WAIT wait;
    timeout = (LONG)argument;
    if (argument != (UQUAD)(QUAD)timeout || timeout < -1) return EINVAL;
    /* Include the current partial tick: positive waits must not expire early. */
    if (timeout > 0) duration = (ULONG)timeout / 5 + ((ULONG)timeout % 5 != 0) + 1;
    flags = cuis_input_lock();
    if (!client_get(client)) { cuis_input_unlock(flags); return EACCDN; }
    if (window && (window->client != client || window->retired || window->references == 0xffffffffUL)) {
        client_put(client); cuis_input_unlock(flags); return EACCDN;
    }
    if (window) window->references++;
    wait.client = client; wait.window = window; wait.events = events;
    wait.start = cuis_input_ticks(); wait.duration = duration; wait.timeout = timeout;
    for (;;) {
        if (ksched_cancellation_pending()) return finish_event_wait(&wait,flags,EACCDN,TRUE);
        if (client->retired || (window && (window->retired || !window->visible ||
            (events == CUIS_EVENT_KEY && focus_window != window))))
            return finish_event_wait(&wait,flags,EACCDN,FALSE);
        if (window_ready(window,events)) return finish_event_wait(&wait,flags,1,FALSE);
        if (timeout >= 0 && (ULONG)(cuis_input_ticks() - wait.start) >= duration)
            return finish_event_wait(&wait,flags,0,FALSE);
#if CONF_WITH_X86_64_MEMTEST
        if (timeout == -1) cuis_input_test_wait(events);
#endif
        if (cancelable_wait(wait_ready, &wait)) return finish_event_wait(&wait,flags,EACCDN,TRUE);
    }
}

/* A timer has no input/message predicate, and never consumes queued events.
 * All unsigned 32-bit millisecond intervals fit the wrap-safe tick span. */
LONG cuis_delay_service(UQUAD handle, UQUAD milliseconds)
{
    CUIS_CLIENT *client = *find_owner(run);
    CUIS_WAIT wait;
    UQUAD flags;
    if (handle > 0x7fffffffULL || milliseconds > 0xffffffffULL) return EINVAL;
    if (!client || client->handle != handle) return EACCDN;
    if (!milliseconds) return ksched_yield();
    flags = cuis_input_lock();
    if (!client_get(client)) { cuis_input_unlock(flags); return EACCDN; }
    wait.client = client; wait.window = NULL; wait.events = 0;
    wait.start = cuis_input_ticks(); wait.timeout = 0;
    wait.duration = (ULONG)(milliseconds / 5 + (milliseconds % 5 != 0) + 1);
    for (;;) {
        if (ksched_cancellation_pending()) return finish_event_wait(&wait,flags,EACCDN,TRUE);
        if (client->retired) return finish_event_wait(&wait,flags,EACCDN,FALSE);
        if (wait_ready(&wait)) break;
        if (cancelable_wait(wait_ready, &wait)) return finish_event_wait(&wait,flags,EACCDN,TRUE);
    }
    return finish_event_wait(&wait,flags,E_OK,FALSE);
}

#endif

#if CONF_WITH_CUIS_OBSERVER_TEST
static ULONG observer_wait_leases;
ULONG cuis_observer_test_leases(void) { return observer_wait_leases; }
#endif

/* The caller still retains client. Keep the fence until all imported
 * canonical references have actually been released outside exclusion. */
static void receipt_observation_end(CUIS_CLIENT *client)
{
    UQUAD flags=cuis_input_lock();
    client->receipt_observations--;
    cuis_input_unlock(flags);
}

typedef struct cuis_session_wait {
    CUIS_CLIENT *client;
    ULONG events, minimum, start, timer_start, duration;
#if CONF_WITH_CUIS_POLL
    CUIS_WINDOW *window;
    ULONG window_events;
#endif
    BOOL resumed_button;
    UQUAD resume_policy;
    CUIS_INPUT_WAIT *input;
    UQUAD operation;
    KSCHED_CLEANUP_SCOPE cleanup;
    KPROC *owner;
    PROCESS_OBSERVER *observers[CUIS_PROCESS_WAIT_MAX];
    ULONG observer_count;
    BOOL receipt_observing, track_receipts, receipt_right_closed;
    UQUAD receipt_epoch, exec_close_sequence;
} CUIS_SESSION_WAIT_STATE;

static BOOL client_window(CUIS_CLIENT *client, CUIS_WINDOW *window)
{
    CUIS_WINDOW *scan;
    for (scan = client->windows; scan; scan = scan->next)
        if (scan == window) return TRUE;
    return FALSE;
}

/* Called with IRQs excluded, both at registration and from the trusted mouse
 * producer. Latch crossings/presses before a later IRQ can reverse them. */
static void sample_input(CUIS_CLIENT *client, CUIS_INPUT_WAIT *wait, BOOL initial)
{
    CUIS_INPUT_FILTER *filter = &client->input_filter;
    CUIS_INPUT_RECTANGLE *rect;
    CUIS_POINTER *edge;
    ULONG i, bit, observed;
    BOOL owned, match, inside;
    LONG x, y;
    ULONG buttons, modifiers;
    if (console_owner) return;
    if (wait == &client->active_input && (wait->events & CUIS_READY_BUTTON))
        observe_button_history(client,wait);
    cuis_input_snapshot(&x, &y, &buttons, &modifiers);
    if (pointer_initialized) { x = pointer_x; y = pointer_y; buttons = pointer_buttons; }
    owned = !pointer_suppressed && !pointer_legacy_drag && !pointer_activation_drag && !pointer_control_drag &&
        (mouse_owner ? mouse_owner == client :
         surface_capture ? FALSE :
         background_capture ? background_capture == client :
         pointer_capture ? client_window(client, pointer_capture) :
         surface_owner && y < surface_owner->surface_height ? FALSE :
         background_front && !window_at(x,y) ? background_front == client :
         client_window(client, focus_window));
    if (owned) {
        for (i = 0; i < 2; i++) {
            bit = i ? CUIS_READY_RECT2 : CUIS_READY_RECT1;
            rect = &filter->rect[i];
            inside = rect->width > 0 && rect->height > 0 && x >= rect->x && y >= rect->y &&
                (QUAD)x < (QUAD)rect->x + rect->width && (QUAD)y < (QUAD)rect->y + rect->height;
            if ((wait->events & bit) && (inside != rect->leave)) wait->ready |= bit;
        }
    }
    /* Border hover suppresses live button predicates, not MU_M1/MU_M2.
     * Trusted work-area history below still retains its original ownership. */
    if (!mouse_owner && !pointer_capture && !background_capture && window_at(pointer_x, pointer_y) &&
        !content_contains(window_at(pointer_x, pointer_y))) owned = FALSE;
    if (initial && (wait->events & CUIS_READY_BUTTON)) {
        /* GEM's quick check retains a press/release pair that arrived before
         * the wait was registered. A bounded private history is independent
         * of the transitional per-window native pointer queues. Stop after
         * the first matching edge so subsequent waits retain FIFO history.
         * These edges were already routed to this owner by trusted input;
         * current focus only governs live predicates, not queued history. */
        wait->history_policy = client->button_policy;
        observed = 0;
        while (observed < client->edge_count && !(wait->ready & CUIS_READY_BUTTON)) {
            ULONG index = (client->edge_head+observed++)%CUIS_POINTER_CAPACITY;
            CUIS_BUTTON_EDGE *record = button_history_find(client,client->edge_sequence[index]);
            if (!record) { wait->history_read = BUTTON_HISTORY_GAP; return; }
            edge = &record->event;
            if (!wait->history_first) wait->history_first = record->sequence;
            wait->history_through = record->sequence;
            wait->history_observed = TRUE;
            if (((edge->buttons & filter->mask) == (filter->state & filter->mask)) != filter->invert) {
                wait->ready |= CUIS_READY_BUTTON;
                wait->count = filter->clicks ? 1 : 0;
                wait->x = edge->x; wait->y = edge->y;
                wait->buttons = edge->buttons; wait->modifiers = edge->state;
            }
        }
    }
    expire_button_wait(wait);
    if ((wait->events & CUIS_READY_BUTTON) && !(wait->ready & CUIS_READY_BUTTON)) {
        match = owned && (((buttons & filter->mask) == (filter->state & filter->mask)) != filter->invert);
        if (match && !wait->matched) {
            if (!wait->tracking) {
                wait->count = initial && client->recent_buttons == buttons && client->recent_count ? client->recent_count : 1;
                if (wait->count > filter->clicks) wait->count = filter->clicks;
                wait->start = cuis_input_ticks();
                wait->duration = input_interval / 5 + (input_interval % 5 != 0) + 1;
                wait->tracking = !initial && filter->clicks > 1;
            } else {
                /* GEM extends the original click window by three ticks. */
                if (wait->count < filter->clicks) {
                    wait->count++;
                    wait->duration += 3;
                }
            }
            wait->x = x; wait->y = y; wait->buttons = buttons; wait->modifiers = modifiers;
            if (!wait->tracking) wait->ready |= CUIS_READY_BUTTON;
        }
        wait->matched = match;
    }
    if (!(wait->ready & CUIS_READY_BUTTON) && !wait->tracking) {
        wait->x = x; wait->y = y; wait->buttons = buttons; wait->modifiers = modifiers;
    }
}

static void sample_input_waits(void)
{
    CUIS_CLIENT *client;
    for (client = clients; client; client = client->next) {
        if (client->button_resume_active) sample_input(client,&client->button_resume,FALSE);
        if (client->input_wait) sample_input(client,client->input_wait,FALSE);
    }
#if CONF_WITH_CUIS_POLL
    fpoll_notify();
#endif
}

static BOOL notices_ready(CUIS_CLIENT *client)
{
    CUIS_WINDOW *window;
    if (background_front == client && client->background_dirty) return TRUE;
    for (window = client->windows; window; window = window->next)
        if (window->notices) return TRUE;
    return FALSE;
}

static LONG session_ready(CUIS_SESSION_WAIT_STATE *wait)
{
    CUIS_WINDOW *control;
    LONG result = 0;
    CUIS_WINDOW *window = focus_window;
    if (wait->client->retired) return 0;
    if ((wait->events & CUIS_READY_TIMER) && (ULONG)(cuis_input_ticks() - wait->timer_start) >= wait->duration)
        result |= CUIS_READY_TIMER;
#if CONF_WITH_CUIS_POLL
    if (wait->window) {
        control = wait->window;
        if (window_ready(control,wait->window_events))
            result |= CUIS_READY_CONTROL;
        return result;
    }
#endif
    if (wait->events & CUIS_READY_INPUT) {
        sample_input(wait->client, wait->input, FALSE);
        result |= wait->input->ready;
        if ((wait->events & CUIS_READY_KEY) &&
            (keyboard_owner ? (keyboard_owner == wait->client && wait->client->key_count) :
             (window ? client_window(wait->client, window) && window->key_count :
              (windowless_focus ? windowless_focus : background_front ? background_front : surface_owner) == wait->client && wait->client->key_count)))
            result |= CUIS_READY_KEY;
    }
    if ((wait->events & CUIS_READY_STREAM) && wait->client->stream_bytes >= wait->minimum)
        result |= CUIS_READY_STREAM;
    if ((wait->events & CUIS_READY_NOTICE) && notices_ready(wait->client)) result |= CUIS_READY_NOTICE;
    if (wait->events & CUIS_READY_CHILD) {
        ULONG i;
        if (wait->track_receipts && (wait->receipt_epoch!=wait->client->receipt_epoch ||
            receipt_pending_cleanup(wait->client) || wait->receipt_right_closed ||
            (wait->receipt_observing && wait->exec_close_sequence!=kproc_exec_close_sequence(wait->owner))))
            result |= CUIS_READY_CHILD;
        for (i=0;i<wait->observer_count;i++)
            if (process_observer_ready(wait->observers[i])) { result |= CUIS_READY_CHILD; break; }
    }
    if ((wait->events & CUIS_READY_BATCH) && cohort_ready(wait->client) &&
        (!wait->input->tracking || result)) result |= CUIS_READY_BATCH;
    if ((wait->events & CUIS_READY_DISPLAY) && !console_owner &&
        (display_owner == wait->client || display_available(wait->client)) &&
        (!wait->input->tracking || result)) result |= CUIS_READY_DISPLAY;
    /* Internal work must not end an unfinished multi-click wait. Keep its
     * count, snapshot and original deadline resident until a user event is
     * ready; report the pending surface alongside that event. */
    if ((wait->events & CUIS_READY_SURFACE) && !console_owner && !mouse_owner && surface_owner == wait->client &&
        wait->client->surface_events && (!wait->input->tracking || result))
        result |= CUIS_READY_SURFACE;
    if ((wait->events & CUIS_READY_CONTROL) && !console_owner && (!wait->input->tracking || result)) {
        for (control = wait->client->windows; control; control = control->next)
            if (control->control_overflow || (!mouse_owner && control->control_count)) { result |= CUIS_READY_CONTROL; break; }
    }
    /* A generic maintenance wake has its own short dispatch cadence. It
     * must not complete/restart an unfinished multi-click accumulation;
     * defer it just like other internal readiness until a public event is
     * ready. The caller's independent TIMER deadline remains in force. */
    if ((wait->events & CUIS_READY_SERVICE) &&
        (ULONG)(cuis_input_ticks()-wait->start) >= 2 &&
        (!wait->input->tracking || result)) result |= CUIS_READY_SERVICE;
    return result;
}

static BOOL resume_adoption_invalid(CUIS_SESSION_WAIT_STATE *wait)
{
    CUIS_CLIENT *client = wait->client;
    return ((wait->events & CUIS_READY_BUTTON) && client->button_policy != wait->resume_policy) ||
        (wait->resumed_button &&
        (client->resume_operation != wait->operation || !client->button_resume_active ||
         client->history_exhausted));
}
static LONG session_input_error(CUIS_SESSION_WAIT_STATE *wait)
{
    CUIS_CLIENT *client = wait->client;
#if CONF_WITH_CUIS_POLL
    if (wait->window && (wait->window->retired || !wait->window->visible ||
        (wait->window_events == CUIS_EVENT_KEY && focus_window != wait->window))) return EACCDN;
#endif
    if (resume_adoption_invalid(wait)) return EAGAIN;
    if (!(wait->events & CUIS_READY_BUTTON)) return E_OK;
    if (client->history_exhausted || wait->input->history_read == BUTTON_HISTORY_GAP ||
        wait->input->history_read == BUTTON_HISTORY_EXHAUSTED ||
        (wait->input->history_first && !button_history_find(client,wait->input->history_first)))
        return ERANGE;
    return E_OK;
}
#if !CONF_WITH_CUIS_POLL || CONF_WITH_CUIS_OBSERVER_TEST
static BOOL session_wait_ready(void *argument)
{
    CUIS_SESSION_WAIT_STATE *wait = argument;
    return wait->client->retired || session_input_error(wait) || session_ready(wait) != 0;
}
static BOOL session_poll_ready(void *argument) { (void)argument; return TRUE; }

#endif

/* Only the matching admitted operation may unpublish the sampler. Its client
 * reference owns the sampler storage even after SESSION_END drops the registry.
 * The scheduler has removed its predicate before calling this finalizer. */
static void unpublish_session_wait(CUIS_SESSION_WAIT_STATE *wait)
{
    CUIS_CLIENT *client = wait->client;
    if (client && wait->operation && client->wait_operation == wait->operation) {
        if (client->input_wait == wait->input) client->input_wait = NULL;
        if (client->resume_operation == wait->operation) client->resume_operation = 0;
        client->wait_operation = 0;
    }
}

static void release_session_wait(CUIS_SESSION_WAIT_STATE *wait)
{
    CUIS_CLIENT *client = wait->client;

    while (wait->observer_count) {
#if CONF_WITH_CUIS_OBSERVER_TEST
        observer_wait_leases--;
#endif
        process_observer_release(&wait->observers[--wait->observer_count]);
    }
    if (wait->receipt_observing) receipt_observation_end(client);
#if CONF_WITH_CUIS_POLL
    if (wait->window) window_put(wait->window);
#endif
    if (client) client_put(client);
    if (wait->owner) kproc_release(wait->owner);
}

#if !CONF_WITH_CUIS_POLL || CONF_WITH_CUIS_OBSERVER_TEST
static LONG finish_session_wait(CUIS_SESSION_WAIT_STATE *wait, UQUAD flags, LONG result, BOOL cancel)
{
    unpublish_session_wait(wait);
    cuis_input_unlock(flags);
    release_session_wait(wait);
    ksched_cleanup_end(&wait->cleanup);
#if CONF_WITH_MULTITHREADING
    if (cancel) ksched_cancel_point();
#else
    (void)cancel;
#endif
    return result;
}

#endif

/* The sole consumer boundary for the existing normal/resume/live views.
 * IRQ sampling only observes; cache prefixes and checkpoint ownership change
 * here, after validation, without allocation, callback or yield. */
static LONG commit_session_input(CUIS_SESSION_WAIT_STATE *wait, LONG ready)
{
    CUIS_CLIENT *client = wait->client;
    CUIS_INPUT_WAIT *input = wait->input;
    if (client->retired || client->wait_operation != wait->operation) return EACCDN;
    { LONG error = session_input_error(wait); if (error) return error; }

    if (!wait->resumed_button && input->live_through &&
        wait->resume_policy == client->button_policy) {
        input->history_policy = wait->resume_policy;
        if (!input->history_observed || input->history_through < input->live_through)
            input->history_through = input->live_through;
        input->history_observed = TRUE;
    }
    commit_initial_history(client,input);
    if (wait->resumed_button) {
        while (client->button_resume_count &&
               client->resume_sequence[client->button_resume_head] &&
               client->resume_sequence[client->button_resume_head] <= input->live_through) {
            client->button_resume_head = (client->button_resume_head+1)%CUIS_POINTER_CAPACITY;
            client->button_resume_count--;
        }
    }
    if (!(ready & CUIS_READY_BUTTON)) {
        if (((ready & CUIS_READY_CHILD) || wait->resumed_button) && input->tracking) {
            client->button_resume = *input;
            client->button_resume.history_first = 0; /* Committed checkpoint is self-contained. */
            client->button_resume.events = CUIS_READY_BUTTON;
            client->button_resume.ready = 0;
            client->button_resume_active = TRUE;
            /* New checkpoint has no pre-existing resume view. An adopted
             * checkpoint retains any suffix newer than the observed prefix. */
            if (!wait->resumed_button) client->button_resume_head = client->button_resume_count = 0;
        } else if (wait->resumed_button) abandon_button_resume(client);
        input->tracking = FALSE;
        sample_input(client,input,FALSE);
    } else if (wait->resumed_button) {
        /* Unconsumed suffix is returned in FIFO order, never thrown away
         * merely because the adopted predicate completed. */
        abandon_button_resume(client);
    }
    return E_OK;
}

/* Import exact PROCESS observations before publishing the input sampler.
 * Restore IRQ exclusion before validating the retained endpoint again. */
static LONG prepare_session_wait(CUIS_SESSION_WAIT_STATE *wait, ULONG minimum, ULONG events,
                                 ULONG milliseconds, ULONG *handles, ULONG observer_count,
                                 UQUAD *flags)
{
    CUIS_CLIENT *client = wait->client;
    BOOL explicit_observers = observer_count != 0;
    ULONG i, j;
    LONG ready;

    wait->events=(ULONG)events; wait->minimum=(ULONG)minimum;
    wait->start=wait->timer_start=cuis_input_ticks();
    wait->duration=(events & CUIS_READY_TIMER) && milliseconds ?
        (ULONG)(milliseconds / 5 + (milliseconds % 5 != 0) + 1) : 0;
    if ((events & CUIS_READY_CHILD) && !explicit_observers) {
        wait->track_receipts=TRUE;
        wait->receipt_epoch=client->receipt_epoch;
        observer_count=receipt_wait_handles(client,handles);
        if (observer_count) wait->exec_close_sequence=kproc_exec_close_sequence(wait->owner);
    }
    if (observer_count) {
        if (client->receipt_observations==0xffffffffUL)
            return EAGAIN;
        client->receipt_observations++;
        wait->receipt_observing=TRUE;
        cuis_input_unlock(*flags);
        ready=E_OK;
        /* Validate the complete copied array before taking the first lease. */
        if (!ready) for (i=0;i<(ULONG)observer_count;i++) {
            if (!handles[i]) { ready=EINVAL; break; }
            for (j=0;j<i;j++) if (handles[j]==handles[i]) { ready=EINVAL; break; }
            if (ready) break;
        }
        if (!ready) for (i=0;i<(ULONG)observer_count;i++) {
            ready=proc_exec_retain_observer(wait->owner,handles[i],FALSE,
                                            &wait->observers[wait->observer_count]);
            if (!explicit_observers && ready==EIHNDL) {
                /* Return for recovery even if CLOSE preceded our snapshot. */
                wait->receipt_right_closed=TRUE;
                ready=E_OK;
                continue;
            }
            if (ready) break;
            wait->observer_count++;
#if CONF_WITH_CUIS_OBSERVER_TEST
            observer_wait_leases++;
#endif
        }
        *flags=cuis_input_lock();
        if (ready) return ready;
    }
    /* Fallible preflight can yield. Neither PD reuse nor a new endpoint may
     * inherit this retained endpoint/PROCESS identity or tentative wait. */
    if (client->retired || owned_client(client->handle)!=client)
        return EACCDN;
    if (ksched_cancellation_pending()) return EACCDN;
    if (client->wait_operation || client->resume_operation)
        return EACCDN;
    if ((events & CUIS_READY_BUTTON) && client->history_exhausted)
        return ERANGE;
    if (client->wait_sequence == ~0ULL) return ERANGE;
    return E_OK;
}

static void activate_session_wait(CUIS_SESSION_WAIT_STATE *wait)
{
    CUIS_CLIENT *client = wait->client;
    ULONG events = wait->events;

    wait->operation = client->wait_operation = ++client->wait_sequence;
    wait->input = &client->active_input;
    if (events & CUIS_READY_INPUT) refresh_pointer_bounds();
    memset(wait->input, 0, sizeof(*wait->input));
    wait->input->events = (ULONG)events;
    if (events & CUIS_READY_BUTTON) {
        button_history_begin(client,&wait->input->history_cursor);
        wait->input->history_read = BUTTON_HISTORY_EMPTY;
    }
    wait->resumed_button = FALSE;
    wait->resume_policy = client->button_policy;
    if ((events & CUIS_READY_BUTTON) && client->button_resume_active) {
        *wait->input = client->button_resume;
        wait->input->events = (ULONG)events;
        wait->input->history_observed = FALSE;
        wait->input->history_first = client->button_resume_count ?
            client->resume_sequence[client->button_resume_head] : 0;
        button_history_begin(client,&wait->input->history_cursor);
        if (wait->input->history_read != BUTTON_HISTORY_GAP)
            wait->input->history_read = BUTTON_HISTORY_EMPTY;
        client->resume_operation = wait->operation;
        wait->resumed_button = TRUE;
        sample_input(client,wait->input,FALSE);
    } else if (events & CUIS_READY_INPUT) {
        sample_input(client,wait->input,TRUE);
    }
    if (events & CUIS_READY_INPUT) {
        client->input_wait = wait->input;
    }
}

#if !CONF_WITH_CUIS_POLL || CONF_WITH_CUIS_OBSERVER_TEST
/* Stream/notice checks do not consume data. Input completion captures a
 * key and predicate snapshot; one timer start survives all wakeups. No GEM
 * event masks or header formats cross this native scalar interface. */
LONG cuis_session_wait(UQUAD handle, UQUAD minimum, UQUAD events, UQUAD milliseconds,
                       UQUAD observer_address, UQUAD observer_count)
{
    CUIS_CLIENT *client;
    CUIS_SESSION_WAIT_STATE wait={0};
    UQUAD flags;
    LONG ready;
    ULONG handles[CUIS_PROCESS_WAIT_MAX];
    BOOL explicit_observers=observer_count!=0;
    if (handle > 0x7fffffffULL || !events || events > CUIS_READY_ALL ||
        ((events & CUIS_READY_STREAM) && (!minimum || minimum > CUIS_STREAM_MAX)) ||
        ((events & CUIS_READY_TIMER) && milliseconds > 0xffffffffULL)) return EINVAL;
    if (observer_count>CUIS_PROCESS_WAIT_MAX || (!observer_count && observer_address) ||
        (observer_count && !(events & CUIS_READY_CHILD))) return EINVAL;
    if (observer_count && (!observer_address || observer_address>0xffffffffULL ||
        observer_count*4 > 0x100000000ULL-observer_address)) return EIMBA;
    if (observer_count && (observer_address & 3)) return EINVAL;
    ksched_cleanup_begin(&wait.cleanup);
    if (events & CUIS_READY_CHILD) wait.owner=kproc_retain(run);
    flags = cuis_input_lock();
    client = (events & CUIS_READY_CHILD) ? owned_client(handle):*find_owner(run);
    if (client && client->handle!=handle) client=NULL;
    if ((events & CUIS_READY_CHILD) && (!wait.owner || !client || client->process!=wait.owner))
        return finish_session_wait(&wait,flags,EACCDN,FALSE);
    if (!client || !client_get(client)) return finish_session_wait(&wait,flags,EACCDN,FALSE);
    wait.client = client;
    if (explicit_observers) {
        cuis_input_unlock(flags);
        ready = kproc_copy_from_user_checked(handles,observer_address,(ULONG)observer_count*4);
        flags = cuis_input_lock();
        if (ready) return finish_session_wait(&wait,flags,ready,FALSE);
    }
    ready = prepare_session_wait(&wait,minimum,events,milliseconds,handles,observer_count,&flags);
    if (ready) return finish_session_wait(&wait,flags,ready,ksched_cancellation_pending());
    activate_session_wait(&wait);
#if CONF_WITH_CUIS_OBSERVER_TEST && CONF_WITH_X86_64_MEMTEST
    if (wait.receipt_observing) {
        extern void x86_64_memtest_observer_wait_admitted(void);
        cuis_input_unlock(flags);
        x86_64_memtest_observer_wait_admitted();
        flags=cuis_input_lock();
    }
#endif
    if ((events & CUIS_READY_TIMER) && !milliseconds && !(session_ready(&wait) & ~CUIS_READY_TIMER)) {
        /* A zero timer poll also gives cooperative peers one opportunity,
         * unless a requested source was already ready at the initial check. */
        KSCHED_WAIT_RESULT result = ksched_wait_cancelable(session_poll_ready,NULL);
        if (result == KSCHED_WAIT_CANCELLED) return finish_session_wait(&wait,flags,EACCDN,TRUE);
        if (result == KSCHED_WAIT_UNMANAGED) {
            cuis_input_unlock(flags);
            ksched_yield();
            flags = cuis_input_lock();
        }
    }
    for (;;) {
        /* Cancellation wins until the non-yielding commit. Cleanup unpublishes
         * both operation identities before putting storage/restoring IRQs. */
        if (ksched_cancellation_pending()) return finish_session_wait(&wait,flags,EACCDN,TRUE);
        if (client->retired) return finish_session_wait(&wait,flags,EACCDN,FALSE);
        { LONG error = session_input_error(&wait); if (error) return finish_session_wait(&wait,flags,error,FALSE); }
        ready = session_ready(&wait);
        if (ready) {
            if (client->wait_operation != wait.operation) return finish_session_wait(&wait,flags,EACCDN,FALSE);
            if (events & CUIS_READY_INPUT) {
                LONG error = commit_session_input(&wait,ready);
                if (error) return finish_session_wait(&wait,flags,error,FALSE);
                client->input_result[0] = 0;
                if (ready & CUIS_READY_KEY) {
                    if (keyboard_owner == client || (!focus_window &&
                        (windowless_focus ? windowless_focus : background_front ? background_front : surface_owner) == client)) {
                        client->input_result[0] = client->keys[client->key_head];
                        client->key_head = (client->key_head + 1) % CUIS_KEY_CAPACITY;
                        client->key_count--;
                    } else {
                        client->input_result[0] = focus_window->keys[focus_window->key_head];
                        focus_window->key_head = (focus_window->key_head + 1) % CUIS_KEY_CAPACITY;
                        focus_window->key_count--;
                    }
                }
                /* A per-call cap must not reduce a completed click count.
                 * Queued edges belong to newer input, not this snapshot. */
                if ((ready & CUIS_READY_BUTTON) && wait.input->buttons == pointer_buttons &&
                    !client->edge_count && wait.input->count > client->recent_count) {
                    client->recent_buttons = pointer_buttons; client->recent_count = wait.input->count;
                }
                client->input_result[1] = ready & CUIS_READY_BUTTON ? wait.input->count : 0;
                client->input_result[2] = wait.input->x; client->input_result[3] = wait.input->y;
                client->input_result[4] = (wait.input->buttons & 0xffff) | ((wait.input->modifiers & 0xffff) << 16);
            }
            return finish_session_wait(&wait,flags,ready,FALSE);
        }
        if (cancelable_wait(session_wait_ready,&wait)) return finish_session_wait(&wait,flags,EACCDN,TRUE);
    }
}

#endif

static void configure_rect(CUIS_CLIENT *client, ULONG index, const CUIS_INPUT_RECTANGLE *rect)
{
    CUIS_INPUT_RECTANGLE *old = &client->input_filter.rect[index];
    if (old->x != rect->x || old->y != rect->y || old->width != rect->width ||
        old->height != rect->height || old->leave != rect->leave) button_history_policy(client);
    *old = *rect;
}

static void configure_button(CUIS_CLIENT *client, ULONG mask, ULONG state, ULONG clicks, BOOL invert)
{
    CUIS_INPUT_FILTER *filter = &client->input_filter;
    if (filter->mask != mask || filter->state != state || filter->clicks != clicks || filter->invert != invert) {
        button_history_policy(client);
        abandon_button_resume(client);
    }
    filter->mask = mask;
    filter->state = state;
    filter->clicks = clicks;
    filter->invert = invert;
}

#if CONF_WITH_CUIS_POLL
static CUIS_SESSION_WAIT_STATE *detach_endpoint_wait(CUIS_CLIENT *client)
{
    CUIS_SESSION_WAIT_STATE *wait = client->poll_wait;
    if (wait) {
        client->poll_wait = NULL;
        client->poll_tid = 0;
        unpublish_session_wait(wait);
    }
    return wait;
}

static void release_endpoint_wait(CUIS_SESSION_WAIT_STATE *wait)
{
    if (!wait) return;
    release_session_wait(wait);
    kfree(wait);
}

static void endpoint_abort(CUIS_CLIENT *client, ULONG tid)
{
    UQUAD flags = cuis_input_lock();
    CUIS_SESSION_WAIT_STATE *wait = !tid || client->poll_tid == tid ? detach_endpoint_wait(client) : NULL;
    cuis_input_unlock(flags);
    release_endpoint_wait(wait);
}

void cuis_thread_exit(ULONG tid)
{
    CUIS_CLIENT *client;

    /* THREAD teardown runs outside the scheduler leaf on the stopped
     * execution's behalf. Each operation is unpublished before final puts. */
    if (!tid) return;
    for (;;) {
        for (client = clients; client && client->poll_tid != tid; client = client->next) {}
        if (!client) return;
        endpoint_abort(client,tid);
    }
}

static void endpoint_check_at(UQUAD *next_tick, LONG *level, ULONG start, ULONG duration)
{
    ULONG elapsed = cuis_input_ticks() - start;
    UQUAD now = fpoll_now(), tick = now + (elapsed < duration ? duration-elapsed : 0);
    if (!(*level & FS_READY_RESAMPLE) || tick-now < *next_tick-now)
        *next_tick = tick;
    *level |= FS_READY_RESAMPLE;
}

static long _cdecl endpoint_level(const FILEPTR *file, UWORD events, UQUAD *next_tick)
{
    CUIS_CLIENT *client = endpoint_client(file);
    UQUAD flags = cuis_input_lock();
    CUIS_SESSION_WAIT_STATE *wait = client->poll_wait;
    LONG result = 0;

    if (client->retired) result = FS_READY_HANGUP;
    else if (client->owner != run) result = FS_READY_ERROR;
    else if (wait) {
        if (client->poll_tid != kthread_tid(ksched_exit_thread(run)) || session_input_error(wait))
            result = FS_READY_ERROR;
        else if (events & FS_READY_READ) {
            LONG ready = session_ready(wait);
            if (session_input_error(wait)) result = FS_READY_ERROR;
            else if (ready) result = FS_READY_READ;
            else {
                if (wait->events & CUIS_READY_TIMER)
                    endpoint_check_at(next_tick,&result,wait->timer_start,wait->duration);
                if (wait->input->tracking)
                    endpoint_check_at(next_tick,&result,wait->input->start,wait->input->duration);
                else if (wait->events & CUIS_READY_SERVICE)
                    endpoint_check_at(next_tick,&result,wait->start,2);
            }
        }
    }
    cuis_input_unlock(flags);
    return result;
}

static long _cdecl endpoint_read(FILEPTR *file, char *buffer, long bytes)
{
    CUIS_CLIENT *client = endpoint_client(file);
    CUIS_SESSION_WAIT_STATE *wait, *done = NULL;
    CUIS_POLL_RESULT record = {0};
    KPROC_USER_COPY copy = {0};
    UQUAD flags;
    LONG result, ready;

    if (bytes < (long)sizeof(record)) return EINVAL;
    result = kproc_user_copy_begin(&copy,(uintptr_t)buffer,sizeof(record),TRUE);
    if (result) return result;

    flags = cuis_input_lock();
    wait = client->poll_wait;
    if (client->retired || client->owner != run || ksched_cancellation_pending()) result = EACCDN;
    else if (!endpoint_binding_live(client,file)) result = EIHNDL;
    else if (!wait) result = EAGAIN;
    else if (client->poll_tid != kthread_tid(ksched_exit_thread(run))) result = EACCDN;
    else if ((result = session_input_error(wait)) == E_OK) {
        ready = session_ready(wait);
        result = session_input_error(wait);
        if (!result && !ready) result = EAGAIN;
        if (!result) {
            CUIS_WINDOW *key_window = focus_window;
            BOOL local_key = keyboard_owner == client || !key_window;

            record.generation = wait->operation;
            record.events = ready;
            if (ready & CUIS_READY_KEY)
                record.key = local_key ? client->keys[client->key_head] : key_window->keys[key_window->key_head];
            if (ready & CUIS_READY_BUTTON) {
                record.clicks = wait->input->count;
                record.x = wait->input->x; record.y = wait->input->y;
                record.buttons = wait->input->buttons; record.modifiers = wait->input->modifiers;
            } else {
                cuis_input_snapshot(&record.x,&record.y,&record.buttons,&record.modifiers);
                if (pointer_initialized) {
                    record.x = pointer_x; record.y = pointer_y; record.buttons = pointer_buttons;
                }
            }
            /* The pinned copy is bounded and cannot yield. No driver or
             * scheduler owner lock spans it. IRQ exclusion keeps the sampled
             * key, focus and history prefix exact until the dequeue. */
            if (!kproc_user_copy_write(&copy,&record)) result = EIMBA;
            else {
                if (wait->events & CUIS_READY_INPUT) {
                    if (commit_session_input(wait,ready))
                        panic("CUIS endpoint: admitted input changed after copy");
                    if (ready & CUIS_READY_KEY) {
                        if (local_key) {
                            client->key_head = (client->key_head+1) % CUIS_KEY_CAPACITY;
                            client->key_count--;
                        } else {
                            key_window->key_head = (key_window->key_head+1) % CUIS_KEY_CAPACITY;
                            key_window->key_count--;
                        }
                    }
                    if ((ready & CUIS_READY_BUTTON) && wait->input->buttons == pointer_buttons &&
                        !client->edge_count && wait->input->count > client->recent_count) {
                        client->recent_buttons = pointer_buttons;
                        client->recent_count = wait->input->count;
                    }
                }
                done = detach_endpoint_wait(client);
                result = sizeof(record);
            }
        }
    }
    cuis_input_unlock(flags);
    kproc_user_copy_end(&copy);
    release_endpoint_wait(done);
    return result;
}

static LONG validate_endpoint_request(const CUIS_POLL_REQUEST *request)
{
    ULONG i;

    if (request->size != sizeof(*request) || request->generation || request->initial_events ||
        (request->flags & ~CUIS_POLL_ABSOLUTE_TIMER) || request->timer_start > 0x7fffffffUL ||
        (request->flags && !(request->events & CUIS_READY_TIMER)) ||
        (!request->flags && request->timer_start) ||
        !request->events || (request->events & ~CUIS_READY_ALL) ||
        ((request->events & CUIS_READY_STREAM) && (!request->minimum || request->minimum > CUIS_STREAM_MAX)) ||
        request->observer_count > CUIS_PROCESS_WAIT_MAX ||
        (request->observer_count && !(request->events & CUIS_READY_CHILD)) ||
        request->button_mask > 0xffff || request->button_state > 0xffff ||
        request->clicks > 255 || request->invert > 1 ||
        (!request->window_events && request->window) || request->window > 0x7fffffffUL ||
        (request->window_events && ((request->events & ~CUIS_READY_TIMER) != CUIS_READY_CONTROL)) ||
        (request->window_events & ~(CUIS_EVENT_KEY | CUIS_EVENT_POINTER | CUIS_EVENT_REDRAW | CUIS_EVENT_CONTROL)))
        return EINVAL;
    for (i = 0; i < 2; i++)
        if (request->rect[i].leave > 1) return EINVAL;
    return E_OK;
}

static long _cdecl endpoint_ioctl(FILEPTR *file, UWORD command, void *buffer, ULONG bytes)
{
    CUIS_CLIENT *client = endpoint_client(file);
    CUIS_SESSION_WAIT_STATE *wait = NULL;
    ULONG tid = kthread_tid(ksched_exit_thread(run));
    CUIS_POLL_REQUEST *request = buffer;
    UQUAD flags;
    ULONG handles[CUIS_PROCESS_WAIT_MAX], i;
    LONG result = E_OK;

    if (!tid || client->retired || client->owner != run || ksched_cancellation_pending()) return EACCDN;
    if (!endpoint_binding_live(client,file)) return EIHNDL;
    if (command == CUIS_FD_CLOCK && bytes == sizeof(ULONG)) {
        *(ULONG *)buffer = (ULONG)fpoll_now() & 0x7fffffffUL;
        return E_OK;
    }
    if (command == CUIS_FD_DISARM && bytes == sizeof(UQUAD)) {
        flags = cuis_input_lock();
        if (client->poll_wait && client->poll_wait->operation == *(UQUAD *)buffer) {
            if (client->poll_tid != tid) result = EACCDN;
            else wait = detach_endpoint_wait(client);
        }
        cuis_input_unlock(flags);
        release_endpoint_wait(wait);
        return result;
    }
    if (command != CUIS_FD_ARM || bytes != sizeof(*request)) return EINVAL;
    result = validate_endpoint_request(request);
    if (result) return result;
    wait = kalloc(sizeof(*wait));
    if (!wait) return ENSMEM;
    memset(wait,0,sizeof(*wait));
    memcpy(handles,request->observers,request->observer_count * sizeof(handles[0]));
    if (request->events & CUIS_READY_CHILD) wait->owner = kproc_retain(run);
    flags = cuis_input_lock();
    if (!client_get(client)) result = EACCDN;
    else {
        wait->client = client;
        if ((request->events & CUIS_READY_CHILD) && (!wait->owner || wait->owner != client->process))
            result = EACCDN;
        else result = prepare_session_wait(wait,request->minimum,request->events,request->milliseconds,
                                           handles,request->observer_count,&flags);
    }
    if (!result && !endpoint_binding_live(client,file)) result = EIHNDL;
    if (!result && request->window_events) {
        CUIS_WINDOW *window;
        for (window = client->windows; window && window->handle != request->window; window = window->next) {}
        if (!window || !window->visible || window->retired || window->references == 0xffffffffUL) result = EACCDN;
        else {
            window->references++;
            wait->window = window;
            wait->window_events = request->window_events;
        }
    }
    if (!result) {
        if (request->flags & CUIS_POLL_ABSOLUTE_TIMER) {
            ULONG elapsed = (wait->timer_start - request->timer_start) & 0x7fffffffUL;
            wait->duration = elapsed < wait->duration ? wait->duration - elapsed : 0;
        }
        for (i = 0; i < 2; i++) {
            const CUIS_POLL_RECT *requested = &request->rect[i];
            CUIS_INPUT_RECTANGLE rect = {
                requested->x, requested->y, requested->width, requested->height, requested->leave
            };
            if (request->events & (CUIS_READY_RECT1 << i)) configure_rect(client,i,&rect);
        }
        if (request->events & CUIS_READY_BUTTON)
            configure_button(client,request->button_mask,request->button_state,request->clicks,request->invert);
        activate_session_wait(wait);
        client->poll_wait = wait;
        client->poll_tid = tid;
        /* XFS already holds the output mapping. All remaining ARM work is
         * non-yielding, so that lease stays valid through generation copyout. */
        request->generation = wait->operation;
        request->initial_events = session_ready(wait);
        wait = NULL;
    }
    cuis_input_unlock(flags);
    release_endpoint_wait(wait);
#if CONF_WITH_X86_64_MEMTEST
    if (!result && request->window_events && !(request->events & CUIS_READY_TIMER) && !request->initial_events)
        cuis_input_test_wait(request->window_events);
#endif
    return result;
}
#endif

/* Rectangle slot in bit zero, leave predicate in bit one. All geometry
 * arguments are signed LONG scalars; no userspace request structures. */
LONG cuis_input_config(ULONG function, UQUAD session, UQUAD a, UQUAD b, UQUAD c, UQUAD d, UQUAD e)
{
    CUIS_CLIENT *client;
    CUIS_INPUT_RECTANGLE rect;
    UQUAD flags, outputs[5];
    LONG values[5];
    ULONG i;
    if (session > 0x7fffffffULL) return EINVAL;
    if (function == CUIS_INPUT_RECT) {
        if (a > 3 || b != (UQUAD)(QUAD)(LONG)b || c != (UQUAD)(QUAD)(LONG)c ||
            d != (UQUAD)(QUAD)(LONG)d || e != (UQUAD)(QUAD)(LONG)e) return EINVAL;
        rect.x = (LONG)b; rect.y = (LONG)c; rect.width = (LONG)d; rect.height = (LONG)e;
        rect.leave = (a & 2) != 0;
    } else if (function == CUIS_INPUT_BUTTON) {
        if (a > 0xffff || b > 0xffff || c > 255 || d > 1 || e) return EINVAL;
    } else if (function == CUIS_INPUT_INTERVAL) {
        if (b > 1 || (b && (!a || a > 5000)) || c || d || e) return EINVAL;
    } else if (function != CUIS_INPUT_RESULT) return EINVFN;
    flags = cuis_input_lock();
    client = *find_owner(run);
    if (!client || client->handle != session) { cuis_input_unlock(flags); return EACCDN; }
    if (function == CUIS_INPUT_RECT) {
        configure_rect(client,a & 1,&rect);
    } else if (function == CUIS_INPUT_BUTTON) {
        configure_button(client,a,b,c,d);
    } else if (function == CUIS_INPUT_INTERVAL) {
        if (b && input_interval != (ULONG)a) {
            CUIS_CLIENT *peer;
            for (peer = clients; peer; peer = peer->next) button_history_policy(peer);
            input_interval = (ULONG)a;
        }
        i = input_interval;
        cuis_input_unlock(flags); return (LONG)i;
    } else {
        memcpy(values, client->input_result, sizeof(values));
        cuis_input_unlock(flags);
        outputs[0] = a; outputs[1] = b; outputs[2] = c; outputs[3] = d; outputs[4] = e;
        for (i = 0; i < 5; i++)
            if (!kproc_validate_user_write(outputs[i], sizeof(LONG))) return EIMBA;
        for (i = 0; i < 5; i++)
            if (!kproc_copy_to_user(outputs[i], &values[i], sizeof(LONG))) return EIMBA;
        return E_OK;
    }
    cuis_input_unlock(flags); return E_OK;
}

LONG cuis_state_service(UQUAD handle, UQUAD x, UQUAD y, UQUAD buttons, UQUAD modifiers)
{
    CUIS_CLIENT *client = *find_owner(run);
    LONG sx, sy;
    ULONG sb, sm;
    UQUAD flags;
    BOOL copied;
    if (handle > 0x7fffffffULL) return EINVAL;
    if (!client || handle != client->handle) return EACCDN;
    if (!kproc_validate_user_write(x, sizeof(LONG)) || !kproc_validate_user_write(y, sizeof(LONG)) ||
        !kproc_validate_user_write(buttons, sizeof(ULONG)) || !kproc_validate_user_write(modifiers, sizeof(ULONG))) return EIMBA;
    flags = cuis_input_lock();
    cuis_input_snapshot(&sx, &sy, &sb, &sm);
    /* The standard vector synchronizes Line-A, including native VDI cursor
     * changes. Custom-vector packets consumed by CUIS never reach it. */
    if (!cuis_input_standard_pointer() && pointer_initialized) {
        sx = pointer_x; sy = pointer_y; sb = pointer_buttons;
    }
    copied = kproc_copy_to_user(x, &sx, sizeof(sx)) && kproc_copy_to_user(y, &sy, sizeof(sy)) &&
             kproc_copy_to_user(buttons, &sb, sizeof(sb)) && kproc_copy_to_user(modifiers, &sm, sizeof(sm));
    cuis_input_unlock(flags);
    return copied ? E_OK : EIMBA;
}

static CUIS_STREAM_OPERATION **stream_slot(CUIS_STREAM_OPERATION *operation)
{
    return operation->kind == CUIS_STREAM_WRITE ?
        &operation->source->stream_write : &operation->source->stream_read;
}
static BOOL stream_owned(CUIS_STREAM_OPERATION *operation)
{
    return operation->state != STREAM_RETIRED && operation->state != STREAM_COMMITTED &&
        operation->token && operation->token <= operation->source->stream_sequence &&
        !operation->source->retired && !operation->receiver->retired &&
        operation->source->handle == operation->session &&
        operation->receiver->handle == operation->destination &&
        *stream_slot(operation) == operation;
}
static BOOL stream_ready(void *argument)
{
    CUIS_STREAM_OPERATION *operation = argument;
    if (!stream_owned(operation)) return TRUE;
    return operation->kind == CUIS_STREAM_WRITE ?
        CUIS_STREAM_BYTES-operation->receiver->stream_bytes >= operation->length :
        operation->source->stream_bytes >= operation->length;
}
/* Consumes the owning handle. Teardown can retire, but never free this scope. */
static LONG stream_finish(CUIS_STREAM_OPERATION **handle, UQUAD flags, LONG result)
{
    CUIS_STREAM_OPERATION *operation = *handle;
    *handle = NULL;
    if (operation) {
        if (*stream_slot(operation) == operation) *stream_slot(operation) = NULL;
        if (operation->packet) kfree(operation->packet);
        if (operation->kind == CUIS_STREAM_WRITE) client_put(operation->receiver);
        client_put(operation->source);
        kfree(operation);
    }
    cuis_input_unlock(flags);
    return result;
}

/* Exact transfers. Faulting preflight precedes resource admission; subsequent
 * copies are resident-only, so they cannot xterm an owning continuation. */
LONG cuis_stream_service(ULONG function, UQUAD handle, UQUAD buffer, UQUAD length,
                         UQUAD block, UQUAD sender)
{
    CUIS_CLIENT *client, *peer;
    CUIS_STREAM_OPERATION *operation;
    CUIS_STREAM_OPERATION **slot;
    UQUAD flags;
    ULONG session, bytes;
    UWORD *senders;
    UWORD origin;
    LONG source_info;
    BOOL write, copied;
    BOOL receipt_origin = function == CUIS_STREAM_READ && block == CUIS_STREAM_READ_ORIGIN;
    UBYTE *storage;
    if (function != CUIS_STREAM_READ && function != CUIS_STREAM_WRITE &&
        function != CUIS_STREAM_PEEK && function != CUIS_STREAM_PENDING) return EINVFN;
    if (handle > 0x7fffffffULL || length > CUIS_STREAM_MAX ||
        (block > 1 && !receipt_origin) || (receipt_origin && !sender)) return EINVAL;
    block = block == 1;
    if (function==CUIS_STREAM_WRITE && sender>0x80000000ULL) return EINVAL;
    flags=cuis_input_lock();
    client=function==CUIS_STREAM_WRITE ? (sender ? owned_client(sender-1) : *find_owner(run)) : owned_client(handle);
    if (!client || client->retired) { cuis_input_unlock(flags); return EACCDN; }
    if (client->explicit_client && block) { cuis_input_unlock(flags); return EINVFN; }

    if (function == CUIS_STREAM_PENDING) {
        LONG result = buffer || length || block || sender ? EINVAL : (LONG)client->stream_bytes;
        cuis_input_unlock(flags); return result;
    }
    peer = find_handle(handle);
    if (!peer || peer->retired) { cuis_input_unlock(flags); return EACCDN; }
    if (!length) { cuis_input_unlock(flags); return 0; }
    write = function == CUIS_STREAM_WRITE;
    slot = write ? &client->stream_write : &client->stream_read;
    if (*slot) { cuis_input_unlock(flags); return EACCDN; }
    if (!write && !block && client->stream_bytes < length) { cuis_input_unlock(flags); return EAGAIN; }
    session = client->handle; /* No borrowed pointer survives faulting preflight. */
    cuis_input_unlock(flags);
    if (write ? !kproc_validate_user_range(buffer,(ULONG)length) :
        (!kproc_validate_user_write(buffer,(ULONG)length) ||
         (sender && !kproc_validate_user_write(sender,sizeof(LONG))))) return EIMBA;
    flags = cuis_input_lock();
    client = owned_client(session); peer = find_handle(handle);
    if (!client || client->retired || client->handle != session || !peer || peer->retired) { cuis_input_unlock(flags); return EACCDN; }
    slot = write ? &client->stream_write : &client->stream_read;
    if (*slot) { cuis_input_unlock(flags); return EACCDN; }
    if (client->stream_sequence == ~0ULL) { cuis_input_unlock(flags); return ERANGE; }
    operation = kalloc(sizeof(*operation));
    if (!operation) { cuis_input_unlock(flags); return ENSMEM; }
    if (!client_get(client)) { kfree(operation); cuis_input_unlock(flags); return EACCDN; }
    if (write && !client_get(peer)) {
        client_put(client); kfree(operation); cuis_input_unlock(flags); return EACCDN;
    }
    operation->source = client; operation->receiver = peer;
    operation->session = session; operation->destination = (ULONG)handle;
    operation->token = ++client->stream_sequence;
    operation->kind = function; operation->length = (ULONG)length; operation->head = 0;
    operation->packet = NULL; operation->state = STREAM_ADMITTED;
    *slot = operation;
    if (write) {
        cuis_input_unlock(flags);
        operation->packet = kalloc(sizeof(*operation->packet)+(ULONG)length-1);
        flags = cuis_input_lock();
        if (!stream_owned(operation)) return stream_finish(&operation,flags,EACCDN);
        if (!operation->packet) return stream_finish(&operation,flags,ENSMEM);
        operation->packet->sender_id = client->aes_id;
        cuis_input_unlock(flags);
        copied = kproc_copy_from_user_resident(operation->packet->data,buffer,(ULONG)length);
        flags = cuis_input_lock();
        if (!stream_owned(operation)) return stream_finish(&operation,flags,EACCDN);
        if (!copied) return stream_finish(&operation,flags,EIMBA);
        if (!peer->stream_data) {
            cuis_input_unlock(flags);
            storage = kalloc(CUIS_STREAM_BYTES*(1+sizeof(UWORD)));
            flags = cuis_input_lock();
            if (!stream_owned(operation)) {
                if (storage) kfree(storage);
                return stream_finish(&operation,flags,EACCDN);
            }
            if (peer->stream_data) {
                if (storage) kfree(storage); /* Another appender installed storage. */
            } else {
                if (!storage) return stream_finish(&operation,flags,ENSMEM);
                peer->stream_data = storage;
            }
        }
    }
    operation->state = STREAM_PENDING;
    for (;;) {
        if (!stream_owned(operation)) return stream_finish(&operation,flags,EACCDN);
        if (stream_ready(operation)) {
            if (write) {
                stream_append(peer,operation->packet->data,(ULONG)length,(UWORD)operation->packet->sender_id,FALSE);
                operation->state = STREAM_COMMITTED;
                return stream_finish(&operation,flags,(LONG)length);
            }
            /* Exclusive READ/PEEK owns the selected head. Appenders cannot
             * overwrite unread bytes; client retention owns the ring lifetime. */
            operation->head = client->stream_head; operation->state = STREAM_COPYING;
            senders = (UWORD *)(client->stream_data+CUIS_STREAM_BYTES);
            origin = senders[operation->head];
            if (receipt_origin)
                source_info = origin == (STREAM_RECEIPT_START | (UWORD)length);
            else
                source_info = (origin & STREAM_RECEIPT_START) ? client->aes_id : origin;
            bytes = CUIS_STREAM_BYTES-operation->head;
            if (bytes > length) bytes = (ULONG)length;
            cuis_input_unlock(flags);
            copied = kproc_copy_to_user_resident(buffer,client->stream_data+operation->head,bytes) &&
                (bytes == length || kproc_copy_to_user_resident(buffer+bytes,client->stream_data,(ULONG)length-bytes)) &&
                (!sender || kproc_copy_to_user_resident(sender,&source_info,sizeof(source_info)));
            flags = cuis_input_lock();
            if (!stream_owned(operation)) return stream_finish(&operation,flags,EACCDN);
            if (!copied) return stream_finish(&operation,flags,EIMBA);
            if (client->stream_head != operation->head || client->stream_bytes < length)
                return stream_finish(&operation,flags,EAGAIN);
            /* Authenticate whole-range reads of opaque requests and results.
             * Prefix messages and partial overlap are ordinary bytes. A
             * result retains its producing token after cohort teardown. */
            client->cohort_read_token = 0; client->cohort_read_result = FALSE;
            if (cohort.owner && cohort.phase == BATCH_SEALED && client->cohort_id == cohort.token &&
                client->cohort_delivered && client->cohort_unread <= client->cohort_bytes &&
                client->cohort_unread >= length) {
                client->cohort_read_token = cohort.token;
                client->cohort_read_offset = client->cohort_bytes-client->cohort_unread;
                client->cohort_read_bytes = (ULONG)length;
            }
            if (client->cohort_result_token && client->cohort_result_unread <= client->cohort_result_bytes &&
                client->cohort_result_unread >= length) {
                client->cohort_read_token = client->cohort_result_token;
                client->cohort_read_offset = client->cohort_result_bytes-client->cohort_result_unread;
                client->cohort_read_bytes = (ULONG)length; client->cohort_read_result = TRUE;
            }
            if (function != CUIS_STREAM_PEEK) {
                client->cohort_result_unread = length >= client->cohort_result_unread ?
                    0 : client->cohort_result_unread-(ULONG)length;
                client->stream_head = (client->stream_head+(ULONG)length)%CUIS_STREAM_BYTES;
                client->stream_bytes -= (ULONG)length;
                if (client->cohort_id && client->cohort_delivered)
                    client->cohort_unread = length >= client->cohort_unread ? 0 : client->cohort_unread-(ULONG)length;
            }
            operation->state = STREAM_COMMITTED;
            return stream_finish(&operation,flags,(LONG)length);
        }
        if (!block) return stream_finish(&operation,flags,EAGAIN);
        /* Ownership-only increment: no cancellation boundary in this frame. */
        if (!ksched_block(stream_ready,operation)) cuis_input_idle();
    }
}

static CUIS_WINDOW *input_window(UQUAD handle)
{
    CUIS_CLIENT *client = *find_owner(run);
    CUIS_WINDOW *window;
    if (!client) return NULL;
    for (window = client->windows; window && window->handle != handle; window = window->next) ;
    return window;
}
#if !CONF_WITH_CUIS_POLL
LONG cuis_event_service(UQUAD handle, UQUAD events, UQUAD timeout)
{
    CUIS_WINDOW *window;
    if (handle > 0x7fffffffULL || !events ||
        (events & ~(UQUAD)(CUIS_EVENT_KEY | CUIS_EVENT_POINTER | CUIS_EVENT_REDRAW | CUIS_EVENT_CONTROL))) return EINVAL;
    window = input_window(handle);
    if (!window) return EACCDN;
    refresh_pointer_bounds();
    return wait_events(*find_owner(run), window, (ULONG)events, timeout);
}
#endif
LONG cuis_control_service(UQUAD handle, UQUAD x, UQUAD y, UQUAD buttons, UQUAD changed)
{
    CUIS_WINDOW *window;
    CUIS_POINTER event, *queue;
    UWORD *head, *count;
    BOOL *overflow;
    UQUAD flags;
    if (handle > 0x7fffffffULL) return EINVAL;
    window = input_window(handle);
    if (!window) return EACCDN;
    if (mouse_owner && !window->control_overflow) return 0;
    queue = window->controls;
    head = &window->control_head;
    count = &window->control_count;
    overflow = &window->control_overflow;
    flags = cuis_input_lock();
    if (!window->visible || window != window_front || window != focus_window) cancel_controls(window);
    if (*overflow) {
        *overflow = FALSE;
        cuis_input_unlock(flags); return ERANGE;
    }
    if (!*count) { cuis_input_unlock(flags); return 0; }
    cuis_input_unlock(flags);
    if (!kproc_validate_user_write(x, sizeof(LONG)) ||
        !kproc_validate_user_write(y, sizeof(LONG)) ||
        !kproc_validate_user_write(buttons, sizeof(ULONG)) ||
        !kproc_validate_user_write(changed, sizeof(ULONG))) return EIMBA;
    flags = cuis_input_lock();
    if (*overflow) {
        *overflow = FALSE;
        cuis_input_unlock(flags); return ERANGE;
    }
    if (!*count) { cuis_input_unlock(flags); return 0; }
    event = queue[*head];
    if (!kproc_copy_to_user(x, &event.x, sizeof(LONG)) ||
        !kproc_copy_to_user(y, &event.y, sizeof(LONG)) ||
        !kproc_copy_to_user(buttons, &event.buttons, sizeof(ULONG)) ||
        !kproc_copy_to_user(changed, &event.state, sizeof(ULONG))) {
        cuis_input_unlock(flags); return EIMBA;
    }
    *head = (*head + 1) % CUIS_POINTER_CAPACITY;
    (*count)--;
    cuis_input_unlock(flags);
    return 1;
}

/* Generic notices are converted by libaes, then atomically appended as opaque
 * bytes to the caller's own application pipe. Kernel code never builds GEM. */
LONG cuis_notice_service(ULONG function, UQUAD session, UQUAD a, UQUAD b, UQUAD c, UQUAD d)
{
    CUIS_CLIENT *client;
    CUIS_WINDOW *window;
    UBYTE data[32], *storage = NULL;
    BOOL need_storage;
    LONG result;
    ULONG kind, native, identifier;
    UQUAD flags;
    if (session > 0x7fffffffULL) return EINVAL;
    if (function == CUIS_NOTICE_PEEK) {
        flags = cuis_input_lock();
        client = *find_owner(run);
        if (!client || client->handle != session) { cuis_input_unlock(flags); return EACCDN; }
        if (!notices_ready(client)) { cuis_input_unlock(flags); return 0; }
        cuis_input_unlock(flags);
        if (!kproc_validate_user_write(a, sizeof(LONG)) || !kproc_validate_user_write(b, sizeof(LONG))) return EIMBA;
        flags = cuis_input_lock();
        client = *find_owner(run);
        if (!client || client->handle != session) { cuis_input_unlock(flags); return EACCDN; }
        for (window = client->windows; window && !window->notices; window = window->next) ;
        if (!window) { cuis_input_unlock(flags); return 0; }
        kind = window->notices & CUIS_NOTICE_ACTIVATE ? CUIS_NOTICE_ACTIVATE : CUIS_NOTICE_REDRAW;
        native = window->handle; identifier = window->identifier;
        if (!kproc_copy_to_user(a, &native, sizeof(LONG)) || !kproc_copy_to_user(b, &identifier, sizeof(LONG))) {
            cuis_input_unlock(flags); return EIMBA;
        }
        cuis_input_unlock(flags); return (LONG)kind;
    }
    if (function != CUIS_NOTICE_PUBLISH) return EINVFN;
    if (a > 0x7fffffffULL || (b != CUIS_NOTICE_REDRAW && b != CUIS_NOTICE_ACTIVATE) || !d || d > sizeof(data)) return EINVAL;
    flags = cuis_input_lock();
    client = *find_owner(run);
    if (!client || client->handle != session) { cuis_input_unlock(flags); return EACCDN; }
    for (window = client->windows; window && window->handle != a; window = window->next) ;
    if (!window || !(window->notices & b)) { cuis_input_unlock(flags); return EACCDN; }
    need_storage = client->stream_data == NULL;
    cuis_input_unlock(flags);
    if (!kproc_copy_from_user(data, c, (ULONG)d)) return EIMBA;
    if (need_storage) {
        storage = kalloc(CUIS_STREAM_BYTES * (1 + sizeof(UWORD)));
        if (!storage) return ENSMEM;
    }
    flags = cuis_input_lock();
    client = *find_owner(run);
    if (!client || client->handle != session) { result = EACCDN; goto publish_done; }
    for (window = client->windows; window && window->handle != a; window = window->next) ;
    if (!window || !(window->notices & b)) { result = EACCDN; goto publish_done; }
    if (CUIS_STREAM_BYTES - client->stream_bytes < d) { result = EAGAIN; goto publish_done; }
    if (!client->stream_data) {
        if (!storage) { result = EACCDN; goto publish_done; }
        client->stream_data = storage; storage = NULL;
    }
    stream_append(client,data,(ULONG)d,client->aes_id,FALSE);
    window->notices &= ~(ULONG)b;
    if (b == CUIS_NOTICE_REDRAW) window->redraw = FALSE;
    result = E_OK;
publish_done:
    cuis_input_unlock(flags);
    if (storage) kfree(storage);
    return result;
}

/* Read the authoritative visible stack without changing focus or input state.
 * Window identifiers, unlike private native handles, are globally queryable. */
LONG cuis_window_at(UQUAD x, UQUAD y)
{
    CUIS_WINDOW *window;
    LONG result;
    UQUAD flags = cuis_input_lock();
    if (!*find_owner(run)) result = EACCDN;
    else if (x != (UQUAD)(QUAD)(LONG)x || y != (UQUAD)(QUAD)(LONG)y) result = EINVAL;
    else {
        window = window_at((LONG)x, (LONG)y);
        result = window ? window->identifier : 0;
    }
    cuis_input_unlock(flags);
    return result;
}
LONG cuis_stack_service(ULONG function, UQUAD a, UQUAD b, UQUAD c, UQUAD d, UQUAD e)
{
    CUIS_CLIENT *client, *owner = NULL;
    CUIS_WINDOW *window = NULL, *scan, *above = NULL;
    LONG values[4] = { 0, 0, 0, 0 };
    UQUAD outputs[4], flags;
    ULONG i, count;
    if (!*find_owner(run)) return EACCDN;
    if (function == CUIS_STACK_QUERY) {
        if (a > 1) return EINVAL;
        outputs[0] = b; outputs[1] = c; outputs[2] = d; count = 3;
    } else if (function == CUIS_WINDOW_INFO) {
        if (!a || a > CUIS_WINDOW_LIMIT) return EINVAL;
        outputs[0] = b; outputs[1] = c; outputs[2] = d; outputs[3] = e; count = 4;
    } else return EINVFN;
    for (i = 0; i < count; i++) if (!kproc_validate_user_write(outputs[i], sizeof(LONG))) return EIMBA;
    if (!*find_owner(run)) return EACCDN;
    flags = cuis_input_lock();
    if (function == CUIS_STACK_QUERY) {
        window = window_front;
        if (a && window) while (window->znext) window = window->znext;
        if (window) {
            for (client = clients; client && !owner; client = client->next)
                for (scan = client->windows; scan; scan = scan->next) if (scan == window) { owner = client; break; }
            values[0] = window->identifier; values[1] = owner ? owner->aes_id : 0;
            values[2] = window->znext ? window->znext->identifier : 0;
        }
    } else {
        for (client = clients; client && !owner; client = client->next)
            for (scan = client->windows; scan; scan = scan->next) if (scan->identifier == a) { owner = client; window = scan; break; }
        if (!window) { cuis_input_unlock(flags); return EACCDN; }
        if (window->visible) for (scan = window_front; scan && scan != window; scan = scan->znext) above = scan;
        values[0] = owner->aes_id; values[1] = window->visible;
        values[2] = window->visible && above ? above->identifier : 0;
        values[3] = window->visible && window->znext ? window->znext->identifier : 0;
    }
    for (i = 0; i < count; i++) if (!kproc_copy_to_user(outputs[i], &values[i], sizeof(LONG))) {
        cuis_input_unlock(flags); return EIMBA;
    }
    cuis_input_unlock(flags); return E_OK;
}

static BOOL console_launch_available(const CUIS_CLIENT *client)
{
    return !console_owner && (!display_owner || display_owner == client) &&
        !mouse_owner && !keyboard_owner;
}

#include "cuis_receipt.c"

static LONG attach_launch_owned(UQUAD session, UQUAD authorization, UQUAD path,
                              UQUAD tail, UQUAD environment, UQUAD directory)
{
    CUIS_CLIENT *client;
    PROCESS_EXEC_REQUEST request = {0};
    PROCESS_OBSERVER *observer = NULL;
    PROCESS_COMPLETION completion;
    CUIS_RECEIPT_TABLE *table_storage = NULL;
    UBYTE *stream_storage = NULL;
    KPROC *owner;
    UQUAD flags, key=0;
    LONG result, right;
    BOOL console, observe, vectors, need_table=FALSE, need_stream=FALSE;
    if (session > 0x7fffffffULL || !(authorization & (CUIS_LAUNCH_CONSOLE | CUIS_LAUNCH_OBSERVE)) ||
        (authorization & ~(CUIS_LAUNCH_CONSOLE | CUIS_LAUNCH_OBSERVE | CUIS_LAUNCH_VECTORS)) ||
        path > 0xffffffffULL || tail > 0xffffffffULL ||
        environment > 0xffffffffULL || directory > 0xffffffffULL) return EINVAL;
    console = (authorization & CUIS_LAUNCH_CONSOLE) != 0;
    observe = (authorization & CUIS_LAUNCH_OBSERVE) != 0;
    vectors = (authorization & CUIS_LAUNCH_VECTORS) != 0;
    if (vectors && (tail != sizeof(request) || environment || directory)) return EINVAL;
    flags = cuis_input_lock();
    client = *find_owner(run);
    if (!client || client->handle != session) { cuis_input_unlock(flags); return EACCDN; }
    if (observe) {
        if (receipt_free_slot(client->receipt_table)==RECEIPT_SLOTS) {
            cuis_input_unlock(flags);
            return EAGAIN;
        }
        need_table=client->receipt_table==NULL;
        need_stream=client->stream_data==NULL;
    }
    if (console) {
        /* Own update nesting is released by the resident desktop after the
         * launch returns. Foreign drawing and all modal grabs must be idle. */
        if (console_launcher || !console_launch_available(client)) {
            cuis_input_unlock(flags);
            return EAGAIN;
        }
        console_launcher = client;
    }
    cuis_input_unlock(flags);
    owner = kproc_retain(run);
    right = E_OK;
    if (vectors) {
        right = proc_exec_copy_request(path,tail,&request);
        if (!right && (request.operation != PROCESS_EXEC_PREPARE || request.policy ||
                       !(request.flags & PROCESS_EXEC_VECTOR_ARGS) ||
                       (console && (request.flags & PROCESS_EXEC_ACCESSORY)))) right = EINVAL;
    } else {
        request.path = (ULONG)path;
        request.tail = (ULONG)tail;
        request.environment = (ULONG)environment;
        request.directory = (ULONG)directory;
    }
    if (!right) right = proc_exec_prepare_user_args(owner,&request);
    result = right;
    if (right > 0) result = proc_exec_retain_observer(owner,(ULONG)right,TRUE,&observer);
    if (!result && observe) {
        if (!process_observer_snapshot(observer,&completion) || completion.state!=PROCESS_UNSTARTED)
            result=EACCDN;
        else key=receipt_pair(completion.number_low,completion.number_high);
        if (!result && need_table) {
            table_storage=kalloc(sizeof(*table_storage));
            if (!table_storage) result=ENSMEM;
            else memset(table_storage,0,sizeof(*table_storage));
        }
        if (!result && need_stream) {
            stream_storage=kalloc(CUIS_STREAM_BYTES*(1+sizeof(UWORD)));
            if (!stream_storage) result=ENSMEM;
        }
    }
    flags = cuis_input_lock();
    client = owned_client(session);
    if (result == E_OK) {
        PD *child = kproc_live_pd(observer);
        if (!client || !child || ksched_cancellation_pending() ||
            (console && console_launcher != client)) result = EACCDN;
        else if (console && !console_launch_available(client)) result = EAGAIN;
        else if (observe) {
            if (!client->stream_data && !stream_storage) result=EAGAIN;
            else {
                result=receipt_bind_locked(client,client->handle,RECEIPT_SLOTS,(ULONG)right,key,&table_storage);
                if (result>=0) {
                    if (!client->stream_data) { client->stream_data=stream_storage; stream_storage=NULL; }
                    result=E_OK;
                }
            }
        }
        if (result == E_OK) {
            if (console) {
                CUIS_CLIENT *peer;
                CUIS_WINDOW *window;
                console_owner = child;
                pointer_capture = pointer_hover = NULL;
                pointer_activation_drag = pointer_control_drag = FALSE;
                surface_capture = background_capture = NULL;
                for (peer = clients; peer; peer = peer->next) {
                    peer->key_head = peer->key_count = 0;
                    button_history_policy(peer);
                    peer->edge_count = peer->recent_count = 0;
                    for (window = peer->windows; window; window = window->next) {
                        window->key_head = window->key_count = 0;
                        window->pointer_head = window->pointer_count = 0;
                        cancel_controls(window);
                    }
                }
                cuis_pointer_sync();
                vdi_cuis_console(TRUE);
            }
            /* The private slot and GUI attachments are both complete.
             * Publication is the only runnable store and cannot yield. */
            result = proc_exec_handle_commit(owner,(ULONG)right);
            if (result <= 0) panic("CUIS launch lost prepared PROCESS");
            if (observe) right=0; /* The endpoint now owns the published right. */
        }
    }
    if (console && console_launcher == client) console_launcher = NULL;
    cuis_input_unlock(flags);
    if (table_storage) kfree(table_storage);
    if (stream_storage) kfree(stream_storage);
    if (right > 0) (void)proc_exec_handle_close(owner,(ULONG)right);
    if (observer) process_observer_release(&observer);
    if (owner) kproc_release(owner);
    return result;
}

LONG cuis_launch_attach(UQUAD session, UQUAD authorization, UQUAD path,
                        UQUAD tail, UQUAD environment, UQUAD directory)
{
    KSCHED_CLEANUP_SCOPE scope = {0};
    LONG result;
    ksched_cleanup_begin(&scope);
    result = attach_launch_owned(session,authorization,path,tail,environment,directory);
    ksched_cleanup_end(&scope);
    return result;
}
