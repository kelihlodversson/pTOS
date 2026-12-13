/* Native GUI session identities; never interpret GEM/AES wire formats. */
#include "emutos.h"
#include "cuis.h"
#include "cuis_region.h"
#include "cuis_input.h"
#include "biosext.h"
#include "../bios/vt52.h"
#include "ksched.h"
#include "screen_mode.h"
#include "cdis_console.h"
#if CONF_WITH_CDIS_SURFACES
#include "../bdos/cdis_compose.h"
#include "../bdos/kaspace.h"
#include "../bios/cdis_cursor.h"
#include "../bios/screen.h"
#endif
#include "gemerror.h"
#include "kheap.h"
#include "string.h"
#include "mform.h"
#if CONF_WITH_USER_CALLBACKS
#include "user_callback.h"
#endif
#include "../bdos/kproc.h"
#include "../bdos/fs.h"
#include "../bdos/proc.h"
#include "../bdos/uaccess.h"
#include "../bdos/process_exec_internal.h"
#include "../bdos/process_fd.h"
#include "../include/cuis_process_receipt.h"
#include "cuis_poll.h"
#include "fpoll_kernel.h"
#include "../bdos/process_files.h"
#include "../bdos/kthread.h"
#include "../fs/xfs.h"
#include "../fs/unix_socket.h"
#include "aes_message_abi.h"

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
#if CONF_WITH_CDIS_SURFACES
    CDIS_IMAGE *image;
    ULONG image_revision;
    LONG image_x, image_y;
    ULONG overlay_tid;
#if CONF_WITH_AES_OPAQUE_MOVES
    BOOL image_drawn;
#endif
#endif
    ULONG references; /* Registry/list reference plus retained event waiters. */
    BOOL retired;
    UWORD identifier; /* Globally unique among live windows; reusable after destruction. */
    LONG x, y, width, height;
    BOOL visible, redraw, managed_activation;
    ULONG notices;
    UQUAD redraw_sequence, activation_sequence;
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
#if CONF_WITH_CDIS_SURFACES
    CDIS_IMAGE *menu_image;
#endif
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
    BOOL explicit_client, library_context, stream_be_words, message_socket;
    LONG message_fd;
    UQUAD message_binding;
    KPROC *process;
    CUIS_STREAM_OPERATION *stream_read, *stream_write;
    UQUAD stream_sequence;
    UQUAD stream_head_token;
    struct cuis_process_receipts *process_receipts;
    UQUAD process_receipt_generation;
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
    UWORD pointer_hidden, pointer_hide_depth;
    MFORM pointer_style;
    CUIS_INPUT_FILTER input_filter;
    CUIS_INPUT_WAIT *input_wait; /* Borrowed sampler in retained client storage. */
    CUIS_INPUT_WAIT active_input;
    UQUAD wait_operation;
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
    XFS_FILE *poll_file; /* Borrowed while the SFT owns this description. */
    PROCESS_FD poll_fd;
    struct cuis_session_wait *poll_wait; /* Owns the published interest. */
    ULONG poll_tid;
} CUIS_CLIENT;
typedef enum { STREAM_ADMITTED, STREAM_PENDING, STREAM_COPYING, STREAM_COMMITTED, STREAM_RETIRED } CUIS_STREAM_OPERATION_STATE;
struct cuis_stream_operation {
    CUIS_CLIENT *source, *receiver; /* Source retained; extra receiver ref for WRITE. */
    UQUAD token;
    ULONG session, destination, kind, length, head;
    CUIS_STREAM_OPERATION_STATE state;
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
    BOOL words;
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
static UQUAD poll_generation;   /* Unique across endpoints and descriptor reuse. */
static UWORD last_aes_id; /* Never recycled: unread sender metadata must not alias a new client. */
static ULONG next_window_handle;
/* Front to back, containing only visible windows from all sessions. */
static CUIS_WINDOW *window_front;
#if CONF_WITH_CDIS_SURFACES
static CUIS_WINDOW *overlay_front;
#endif
static CUIS_WINDOW *focus_window;
static ULONG window_total;
static CUIS_WINDOW *pointer_hover, *pointer_capture;
static LONG pointer_x, pointer_y, pointer_width, pointer_height;
static ULONG pointer_buttons;
static BOOL pointer_activation_drag, pointer_control_drag;
static BOOL pointer_initialized, pointer_suppressed, pointer_legacy_drag;
#if CONF_WITH_USER_CALLBACKS
static UQUAD pointer_packet_generation;
#endif
static CUIS_CLIENT *mouse_owner;
static CUIS_CLIENT *keyboard_owner;
static ULONG keyboard_depth;
static void end_keyboard(void);
static ULONG mouse_depth;
static CUIS_CLIENT *display_owner;
static ULONG display_depth, display_tid;
static CUIS_RECT display_clip;

static BOOL owns_display(const CUIS_CLIENT *client)
{
    return client && display_owner == client && display_tid == kthread_tid(ksched_exit_thread(run));
}
/* One process owns the physical text console. The launcher remains an
 * ordinary GUI client; this lease survives its deregistration or exit. */
static PD *console_owner;
static PROCESS_FD_BINDING console_process;


/* A process-owned top strip is generic display coordination, not a GEM
 * tree/message protocol. Focus chooses among registered surfaces. */
static CUIS_CLIENT *surface_owner, *surface_capture, *surface_front;
static CUIS_CLIENT *background_front, *background_capture;
static CUIS_CLIENT *windowless_focus;
static CUIS_WINDOW *window_at(LONG x, LONG y);
static BOOL surface_focus_pending;
static UWORD surface_height, surface_paint_height;
static CUIS_CLIENT *surface_painter;
#if CONF_WITH_CDIS_SURFACES
static CDIS_IMAGE *surface_paint_image;
static BOOL menu_damage;
#endif
static ULONG surface_paint_tid, surface_ticket;
static struct {
    CUIS_CLIENT *client;
    ULONG tid;
    UWORD events;
} surface_work;

static void discard_surface_paint(void)
{
#if CONF_WITH_CDIS_SURFACES
    cdis_image_release(surface_paint_image);
    surface_paint_image = NULL;
#endif
    surface_painter = NULL;
    surface_paint_height = 0;
    surface_paint_tid = 0;
}

static void settle_surface_work(BOOL success)
{
    if (!success && surface_work.client && surface_owner == surface_work.client)
        surface_work.client->surface_events |= surface_work.events;
    surface_work.client = NULL;
    surface_work.tid = 0;
    surface_work.events = 0;
}

static void discard_surface_activity(CUIS_CLIENT *client)
{
    if (surface_painter == client) discard_surface_paint();
    if (surface_work.client == client) settle_surface_work(FALSE);
}

static void raise_notice(CUIS_WINDOW *window, ULONG kind)
{
    UQUAD *sequence = kind == CUIS_NOTICE_REDRAW ? &window->redraw_sequence : &window->activation_sequence;

    if (!++*sequence) ++*sequence;
    window->notices |= kind;
}

static UQUAD notice_sequence(const CUIS_WINDOW *window, ULONG kind)
{
    return kind == CUIS_NOTICE_REDRAW ? window->redraw_sequence : window->activation_sequence;
}

static void request_window_redraw(CUIS_WINDOW *window)
{
    window->redraw = TRUE;
    if (window->managed_activation) raise_notice(window,CUIS_NOTICE_REDRAW);
}

static BOOL window_intersects(const CUIS_WINDOW *window, LONG x, LONG y, LONG width, LONG height)
{
    return window->x < (QUAD)x + width && (QUAD)window->x + window->width + window->outset_right > x &&
           window->y < (QUAD)y + height && (QUAD)window->y + window->height + window->outset_bottom > y;
}

static void damage_windows(void);
static void cancel_controls(CUIS_WINDOW *window);
static void surface_remove(CUIS_CLIENT *client)
{
    CUIS_CLIENT **link;
    for (link = &surface_front; *link && *link != client; link = &(*link)->surface_next) ;
    if (*link) *link = client->surface_next;
    client->surface_next = NULL;
}
static CUIS_CLIENT *pointer_fallback;
#if CONF_WITH_CDIS_SURFACES
static BOOL mapped_display(void)
{
    if ((background_front && background_front->background && background_front->background->image) ||
        (surface_owner && surface_owner->menu_image))
        return TRUE;
    {
        const CUIS_WINDOW *window;
        for (window = overlay_front; window; window = window->znext)
            if (window->image) return TRUE;
        for (window = window_front; window; window = window->znext)
            if (window->image) return TRUE;
    }
    return FALSE;
}
#endif

/* Resolve the current pointer form independently of scanout availability. */
static const MFORM *pointer_presentation(BOOL *hidden)
{
    CUIS_CLIENT *owner = mouse_owner ? mouse_owner :
        pointer_capture ? pointer_capture->client : surface_capture ? surface_capture :
        background_capture ? background_capture :
        surface_owner && pointer_initialized && pointer_y < surface_height ? surface_owner :
        background_front && pointer_initialized && !window_at(pointer_x,pointer_y) ? background_front :
        focus_window ? focus_window->client : surface_owner;

    if (!pointer_fallback || (!pointer_fallback->pointer_style_set && !pointer_fallback->pointer_hide_depth)) {
        for (pointer_fallback = clients; pointer_fallback &&
             !pointer_fallback->pointer_style_set && !pointer_fallback->pointer_hide_depth;
             pointer_fallback = pointer_fallback->next) ;
    }
    if (!owner) owner = pointer_fallback;
    *hidden = (owner && (owner->pointer_hidden || owner->pointer_hide_depth)) || console_owner;
    return owner && owner->pointer_style_set && !console_owner ? &owner->pointer_style : NULL;
}

void cuis_pointer_sync(void)
{
    UQUAD flags = cuis_input_lock();
    BOOL hidden;
    const MFORM *form = pointer_presentation(&hidden);
#if CONF_WITH_CDIS_SURFACES
    if (mapped_display()) {
        cdis_cursor_set(pointer_x,pointer_y,form,hidden || !pointer_initialized);
        cuis_input_unlock(flags);
        return;
    }
    cdis_cursor_set(0,0,NULL,TRUE);
#endif
    (void)form; (void)hidden;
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
#if CONF_WITH_CDIS_SURFACES
    if (changed) menu_damage = TRUE;
#endif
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

#if CONF_WITH_CDIS_SURFACES
static BOOL scene_changed = TRUE;
/* The virtio desktop may finish a scene in private memory while the
 * completed scanout remains available for cursor updates. */
static UBYTE *composition_buffer;
static ULONG composition_bytes;
static CDIS_RECT pending_damage;
static struct {
    CDIS_RECT area;
    SCREEN_MODE_DESC mode;
    const UBYTE *base;
    UBYTE *target;
    LONG row, copy_row, menu;
    BOOL backdrop;
    ULONG count;
    CDIS_LAYER layers[CUIS_WINDOW_LIMIT + 1];
} frame;

void cuis_set_composition_buffer(UBYTE *buffer, ULONG bytes)
{
    composition_buffer = buffer;
    composition_bytes = bytes;
}

static void damage_layer(const CDIS_LAYER *layer, const SCREEN_MODE_DESC *mode, LONG menu)
{
    LONG left = layer->x, right = left + layer->width;
    LONG top = layer->y, bottom = top + layer->height;
    if (left < 0) left = 0;
    if (top < menu) top = menu;
    if (right > mode->width) right = mode->width;
    if (bottom > mode->height) bottom = mode->height;
    if (left >= right || top >= bottom) return;
    if (pending_damage.top >= pending_damage.bottom) {
        pending_damage = (CDIS_RECT){left, top, right, bottom};
        return;
    }
    if (left < pending_damage.left) pending_damage.left = left;
    if (right > pending_damage.right) pending_damage.right = right;
    if (top < pending_damage.top) pending_damage.top = top;
    if (bottom > pending_damage.bottom) pending_damage.bottom = bottom;
}

static BOOL has_window_layer(const CUIS_WINDOW *window)
{
    return window->image && window->image_x < window->width + window->outset_right &&
           window->image_y < window->height + window->outset_bottom;
}

#if CONF_WITH_AES_OPAQUE_MOVES
/* One title-bar gesture can own the pointer capture at a time. This
 * geometry is only used by the compositor, never by hit testing. */
static CUIS_WINDOW *move_preview;
static LONG move_preview_x, move_preview_y;
static ULONG move_preview_released_at;
static BOOL move_preview_released;
#define MOVE_PREVIEW_GRACE_TICKS 200 /* One second on the 200 Hz clock. */

/* Damage can span any part of the scene. The console has its own retained
 * backdrop, but a registered desktop may be drawing directly to scanout. */
static BOOL can_repaint_move_preview(const SCREEN_MODE_DESC *mode)
{
    const CUIS_WINDOW *window;

    if (background_front && (!background_front->background || !background_front->background->image_drawn ||
        !cdis_image_covers(background_front->background->image, mode->width, mode->height)))
        return FALSE;
    for (window = window_front; window; window = window->znext)
        if (!window->image_drawn || window->image_x || window->image_y ||
            !cdis_image_covers(window->image, window->width + window->outset_right,
                              window->height + window->outset_bottom))
            return FALSE;
    return TRUE;
}
#endif

static void sample_layer(CUIS_WINDOW *window, const CDIS_LAYER *layer,
                         const SCREEN_MODE_DESC *mode, LONG menu)
{
    if (window->image) {
        ULONG revision = cdis_image_revision(window->image);
        if (revision != window->image_revision)
            damage_layer(layer, mode, menu);
        window->image_revision = revision;
    }
}

static void damage_overlay(CUIS_WINDOW *window)
{
    SCREEN_MODE_DESC mode;
    CDIS_LAYER layer = {window->image, window->x, window->y, window->width, window->height, FALSE};
    screen_get_current_mode_desc(&mode);
    damage_layer(&layer,&mode,surface_owner ? surface_owner->surface_height : 0);
}

/* A retained move affects only the old and new footprints. Keep redraw
 * notices for windows whose visible regions may have changed. */
static void damage_window_move(const CUIS_WINDOW *window, LONG old_x, LONG old_y)
{
    SCREEN_MODE_DESC mode;
    LONG menu = surface_owner ? surface_owner->surface_height : 0;
    CDIS_LAYER layer = {window->image, window->x, window->y,
                        window->width + window->outset_right, window->height + window->outset_bottom, FALSE};
    CUIS_WINDOW *other;

    screen_get_current_mode_desc(&mode);
    damage_layer(&layer,&mode,menu);
    layer.x = old_x;
    layer.y = old_y;
    damage_layer(&layer,&mode,menu);
    if (background_front && (!background_front->background || !background_front->background->image))
        background_front->background_dirty = TRUE;
    for (other = window_front; other; other = other->znext)
        if (window_intersects(other,old_x,old_y,layer.width,layer.height) ||
            window_intersects(other,window->x,window->y,layer.width,layer.height))
            request_window_redraw(other);
}

static BOOL pause_pointer_in_area(const CDIS_RECT *area)
{
    if (!cdis_cursor_intersects(area->left, area->top, area->right, area->bottom))
        return FALSE;
    cdis_cursor_pause(TRUE);
    return TRUE;
}

static void compose_menu_strip(CDIS_IMAGE *image, const SCREEN_MODE_DESC *mode, LONG height)
{
    static ULONG presented_revision;
    ULONG revision = cdis_image_revision(image);
    CDIS_LAYER layer = {image,0,0,mode->width,height, FALSE};
    CDIS_RECT bounds = {0,0,mode->width,height};
    BOOL pointer_paused;

    if (!menu_damage && revision == presented_revision) return;
    pointer_paused = pause_pointer_in_area(&bounds);
    if (!cdis_image_is_opaque(image))
        cdis_console_copy_area((UBYTE *)physbase(),0,0,mode->width,height);
    cdis_compose_rows(mode,(UBYTE *)physbase(),&layer,1,&bounds);
    if (pointer_paused) cdis_cursor_pause(FALSE);
#if CONF_WITH_VIRTIO_GPU
    virtio_gpu_damage(0, 0, mode->width, height);
#endif
    presented_revision = revision;
    menu_damage = FALSE;
}

static BOOL frame_active(void)
{
    return frame.area.top < frame.area.bottom;
}

BOOL cuis_scanout_publishing(void)
{
    return frame_active() && frame.target != frame.base && frame.copy_row > frame.area.top;
}

static void release_frame(BOOL notify)
{
    notify |= cuis_scanout_publishing();
    while (frame.count)
        cdis_image_unpin(frame.layers[--frame.count].image);
    frame.area = (CDIS_RECT){0};
    frame.row = frame.copy_row = 0;
    if (notify) fpoll_notify();
}

static void invalidate_frame(void)
{
    release_frame(FALSE);
    pending_damage = (CDIS_RECT){0};
    scene_changed = TRUE;
}

#if CONF_WITH_AES_OPAQUE_MOVES
static void set_move_preview(CUIS_WINDOW *window, LONG x, LONG y, ULONG state)
{
    BOOL enabled = state != CUIS_MOVE_CANCEL;
    BOOL released = state == CUIS_MOVE_RELEASE;
    SCREEN_MODE_DESC mode;
    LONG menu = surface_owner ? surface_owner->surface_height : 0;
    CDIS_LAYER layer = {window->image, window->x, window->y,
                        window->width + window->outset_right, window->height + window->outset_bottom, FALSE};

    if (!enabled && move_preview != window) return;
    if (enabled && move_preview == window && x == move_preview_x && y == move_preview_y &&
        released == move_preview_released) return;
    screen_get_current_mode_desc(&mode);
    if (move_preview == window) {
        layer.x = move_preview_x;
        layer.y = move_preview_y;
    }
    damage_layer(&layer,&mode,menu);
    layer.x = enabled ? x : window->x;
    layer.y = enabled ? y : window->y;
    damage_layer(&layer,&mode,menu);
    /* Discard stale preview geometry without losing damage already captured
     * by an unfinished frame. During a scanout IRQ checkpoint the painter
     * still owns the frame; leave its snapshot intact and repaint afterward. */
    if ((!enabled || released) && frame_active() && !cdis_scanout_running())
        invalidate_frame();
    move_preview = enabled ? window : NULL;
    move_preview_released = released;
    if (released) move_preview_released_at = cuis_input_ticks();
    move_preview_x = x;
    move_preview_y = y;
}
#endif

static BOOL capture_frame(const SCREEN_MODE_DESC *mode, LONG menu, CUIS_WINDOW *root, BOOL backdrop)
{
    CUIS_WINDOW *window;
    CDIS_LAYER *layer;
    ULONG count = 0;

    if (scene_changed) pending_damage = (CDIS_RECT){0, menu, mode->width, mode->height};
    for (window = overlay_front; window; window = window->znext) {
        layer = &frame.layers[count++];
        *layer = (CDIS_LAYER){window->image, window->x, window->y, window->width, window->height, FALSE};
        sample_layer(window, layer, mode, menu);
    }
    for (window = window_front; window; window = window->znext) {
        if (!has_window_layer(window)) continue;
        layer = &frame.layers[count++];
        *layer = (CDIS_LAYER){window->image, window->x + window->image_x, window->y + window->image_y,
                    window->width + window->outset_right - window->image_x,
                    window->height + window->outset_bottom - window->image_y, FALSE};
#if CONF_WITH_AES_OPAQUE_MOVES
        if (window == move_preview) {
            layer->x = move_preview_x + window->image_x;
            layer->y = move_preview_y + window->image_y;
            layer->move_preview = !move_preview_released;
        }
#endif
        sample_layer(window, layer, mode, menu);
    }
    if (root && root->image) {
        layer = &frame.layers[count++];
        *layer = (CDIS_LAYER){root->image, 0, 0, mode->width, mode->height, FALSE};
        sample_layer(root, layer, mode, menu);
    }
    if (pending_damage.top < menu) pending_damage.top = menu;
    if (pending_damage.top >= pending_damage.bottom) {
        scene_changed = FALSE;
        return FALSE;
    }

    /* Only the geometry and image lifetimes are captured. Dirty revisions
     * from client writes during this pass will be sampled for the next one. */
    for (frame.count = 0; frame.count < count; frame.count++)
        cdis_image_pin(frame.layers[frame.count].image);
    frame.area = pending_damage;
    frame.mode = *mode;
    frame.base = physbase();
    frame.target = (UBYTE *)frame.base;
    if (mode->height <= composition_bytes / mode->pitch)
        frame.target = composition_buffer;
    frame.row = frame.area.top;
    frame.copy_row = frame.area.top;
    frame.menu = menu;
    frame.backdrop = backdrop;
    pending_damage = (CDIS_RECT){0};
    scene_changed = FALSE;
    return TRUE;
}

static void finish_frame(void)
{
    CUIS_WINDOW *window;
    const CDIS_RECT *area = &frame.area;
    BOOL redraw = FALSE;

#if CONF_WITH_VIRTIO_GPU
    if (frame.target != frame.base)
        virtio_gpu_damage(area->left, area->top, area->right, area->bottom);
    virtio_gpu_frame_ready();
#endif

    /* Backdrop pixels can overwrite unbacked windows anywhere in the
     * coalesced rectangle, even between two disjoint move footprints. */
    for (window = window_front; window; window = window->znext)
        if (!window->image &&
            window_intersects(window, area->left, area->top,
                              area->right - area->left, area->bottom - area->top)) {
            request_window_redraw(window);
            redraw = TRUE;
        }
    release_frame(redraw);
}

/* A row publishes with IRQs masked. The scheduler can service IRQs and
 * give another task a turn between rows, with every backing still pinned. */
static BOOL paint_frame(CDIS_SLICE *slice)
{
    CDIS_RECT row = frame.area;
    ULONG unit = frame.mode.pixel_format == SCREEN_PIXEL_RGB565 ? 2 : 4;
    ULONG bytes = (row.right - row.left) * unit;

    while (frame.row < frame.area.bottom) {
        BOOL paused;

        row.top = frame.row;
        row.bottom = frame.row + 1;
        paused = frame.target == frame.base && pause_pointer_in_area(&row);
        if (frame.backdrop)
            cdis_console_copy_area(frame.target, row.left, row.top, row.right - row.left, 1);
        cdis_compose_rows(&frame.mode, frame.target, frame.layers, frame.count, &row);
        if (paused) cdis_cursor_pause(FALSE);
        frame.row++;
#if CONF_WITH_VIRTIO_GPU
        if (frame.target == frame.base)
            virtio_gpu_damage(row.left, row.top, row.right, row.bottom);
#endif
        if ((frame.row < frame.area.bottom || frame.target != frame.base) &&
            !cdis_slice_continue(slice, bytes)) return FALSE;
        if (frame.base != physbase()) return FALSE;
#if CONF_WITH_VIRTIO_GPU
        if (frame.target == frame.base && !virtio_gpu_transfer_idle()) return FALSE;
#endif
    }
    if (frame.target == frame.base) return TRUE;

#if CONF_WITH_VIRTIO_GPU
    /* A cursor transfer can have started while we painted private memory. */
    if (!virtio_gpu_transfer_idle()) return FALSE;
#endif
    do {
        ULONG offset = frame.copy_row * frame.mode.pitch + row.left * unit;
        BOOL paused;

        row.top = frame.copy_row;
        row.bottom = frame.copy_row + 1;
        paused = pause_pointer_in_area(&row);
        memcpy((UBYTE *)frame.base + offset, frame.target + offset, bytes);
        if (paused) cdis_cursor_pause(FALSE);
        if (++frame.copy_row == frame.area.bottom) return TRUE;
    } while (cdis_slice_continue(slice, bytes) && frame.base == physbase());
    return FALSE;
}

static void compose_scanout(BOOL scheduled)
{
    static ULONG last_tick, last_sample;
    static BOOL standalone;
    BOOL need_backdrop;
    CDIS_SLICE slice;
    SCREEN_MODE_DESC mode;
    CUIS_WINDOW *root;
    LONG menu;
    ULONG tick;
    UQUAD flags = cuis_input_lock();

    if (!cdis_console_ready() || console_owner || console_process.file.owned) goto inactive;
    if (!mapped_display()) {
        if (standalone) {
            standalone = FALSE;
            cdis_console_visible(TRUE);
        }
        goto inactive;
    }
#if CONF_WITH_VIRTIO_GPU
    if (!virtio_gpu_can_compose()) goto done;
#endif
    tick = cuis_input_ticks();
#if CONF_WITH_AES_OPAQUE_MOVES
    if (move_preview && move_preview_released &&
        tick - move_preview_released_at >= MOVE_PREVIEW_GRACE_TICKS)
        set_move_preview(move_preview,0,0,CUIS_MOVE_CANCEL);
#endif
    if (tick != last_tick) {
        last_tick = tick;
        kaspace_sample_shared(128);
    } else if (!scheduled) goto done;
    screen_get_current_mode_desc(&mode);
    if (!screen_mode_desc_valid(&mode) || mode.color_model != SCREEN_COLOR_TRUECOLOR) goto inactive;
    menu = surface_owner ? surface_owner->surface_height : 0;
    if (frame.base && (frame.base != physbase() || frame.mode.width != mode.width ||
        frame.mode.height != mode.height || frame.mode.pitch != mode.pitch ||
        frame.mode.pixel_format != mode.pixel_format || frame.menu != menu)) {
        release_frame(FALSE);
        scene_changed = menu_damage = TRUE;
    }
    root = background_front ? background_front->background : NULL;
    /* A masked desktop can expose the console where a window used to be. */
    need_backdrop = !root || !root->image || !cdis_image_is_opaque(root->image);
    if (need_backdrop != standalone) {
        standalone = need_backdrop;
        scene_changed = TRUE;
    }
    if (need_backdrop) cdis_console_visible(FALSE);
    if (menu && surface_owner->menu_image) compose_menu_strip(surface_owner->menu_image,&mode,menu);
#if CONF_WITH_AES_OPAQUE_MOVES
    /* A client can detach its surface while another client owns the display. */
    if (display_owner && move_preview && !move_preview_released && !can_repaint_move_preview(&mode))
        goto done;
#endif
    if (display_owner && (!overlay_front || overlay_front->client != display_owner)
#if CONF_WITH_AES_OPAQUE_MOVES
        && (!move_preview || move_preview_released || move_preview->client != display_owner)
#endif
       ) goto done;
    if (!frame_active()) {
        if (!scene_changed && pending_damage.top >= pending_damage.bottom && tick - last_sample < 4)
            goto done;
        last_sample = tick;
        if (!capture_frame(&mode, menu, root, need_backdrop)) goto done;
    }

    cdis_slice_start(&slice, scheduled);
    if (paint_frame(&slice)) finish_frame();
    goto done;
inactive:
    invalidate_frame();
done:
    cuis_input_unlock(flags);
}

void cuis_compose_tick(void)
{
    if (cdis_scanout_running()) return;
    compose_scanout(FALSE);
}

void cuis_compose_run(void)
{
    compose_scanout(TRUE);
}

BOOL cuis_scanout_tracks_damage(void)
{
    return cdis_console_ready() && !console_owner && !console_process.file.owned && mapped_display();
}

static LONG bind_surface(CUIS_CLIENT *client, UQUAD handle, UQUAD fd,
                         UQUAD x, UQUAD y, UQUAD options)
{
    CDIS_IMAGE *image = NULL, *old;
    CUIS_WINDOW *window;
    UQUAD flags;
    LONG result;

    if (fd > UINT32_MAX || options > CUIS_SURFACE_PARTIAL) return EINVAL;
    if ((handle == CUIS_REGION_MENU_BAR || handle == CUIS_REGION_BACKGROUND ||
         fd == CUIS_SURFACE_DETACH) && (x || y)) return EINVAL;
    if (handle == CUIS_REGION_MENU_BAR) {
        flags = cuis_input_lock();
        if (!owns_display(client) || surface_painter != client || !surface_paint_height ||
            surface_paint_tid != kthread_tid(ksched_exit_thread(run))) result = EACCDN;
        else {
            result = cdis_image_acquire(fd,&image);
            if (result == E_OK && cdis_image_is_invert(image)) {
                cdis_image_release(image);
                result = EINVAL;
            }
            if (result == E_OK) {
                cdis_image_release(surface_paint_image);
                surface_paint_image = image;
            }
        }
        cuis_input_unlock(flags);
        return result;
    }
    if (handle == CUIS_REGION_BACKGROUND) {
        if (!client->background_registered) return EACCDN;
        if (fd != CUIS_SURFACE_DETACH && !cdis_console_ready()) return ENSMEM;
        if (!client->background) {
            client->background = kalloc(sizeof(*window));
            if (!client->background) return ENSMEM;
            memset(client->background, 0, sizeof(*window));
        }
        window = client->background;
    } else {
        for (window = client->windows; window && window->handle != handle; window = window->next) ;
        if (!window) return EACCDN;
        if (x >= (UQUAD)window->width + window->outset_right ||
            y >= (UQUAD)window->height + window->outset_bottom ||
            (window->overlay_tid && (x || y))) return EINVAL;
        if (window->overlay_tid && (window->overlay_tid != kthread_tid(ksched_exit_thread(run)) ||
            !owns_display(client) || (window->visible && fd == CUIS_SURFACE_DETACH))) return EACCDN;
    }
    if (fd != CUIS_SURFACE_DETACH) {
        result = cdis_image_acquire(fd, &image);
        if (result < 0) return result;
        if (!window->overlay_tid && cdis_image_is_invert(image)) {
            cdis_image_release(image);
            return EINVAL;
        }
    }
    flags = cuis_input_lock();
    old = window->image;
#if CONF_WITH_AES_OPAQUE_MOVES
    if (options && old == image && image &&
        window->image_x == (LONG)x && window->image_y == (LONG)y) {
        window->image_drawn = options == CUIS_SURFACE_DRAWN;
        cuis_input_unlock(flags);
        cdis_image_release(image);
        return E_OK;
    }
    window->image_drawn = image && options == CUIS_SURFACE_DRAWN;
#endif
    window->image = image;
    window->image_x = x;
    window->image_y = y;
    if (!window->overlay_tid) scene_changed = TRUE;
    else if (window->visible) damage_overlay(window);
    if (handle == CUIS_REGION_BACKGROUND || window->visible) cuis_pointer_sync();
    cuis_input_unlock(flags);
    cdis_image_release(old);
    return E_OK;
}
#endif

static void repaint_windows(BOOL exposed_console)
{
    CUIS_WINDOW *window;
    BOOL retained = FALSE;
    UQUAD flags = cuis_input_lock();
#if CONF_WITH_CDIS_SURFACES
    scene_changed = TRUE;
    if (exposed_console) {
        release_frame(FALSE);
        menu_damage = TRUE;
    }
    retained = exposed_console && background_front && background_front->background &&
               background_front->background->image;
#else
    (void)exposed_console;
#endif
    if (background_front && !retained) background_front->background_dirty = TRUE;
    for (window = window_front; window; window = window->znext) {
#if CONF_WITH_CDIS_SURFACES
        if (retained && window->image) continue;
#endif
        request_window_redraw(window);
    }
    cuis_input_unlock(flags);
}

static void damage_windows(void) { repaint_windows(FALSE); }

/* Invalidate queued border gestures whenever their target changes. */
static void cancel_controls(CUIS_WINDOW *window)
{
    if (!window) return;
#if CONF_WITH_AES_OPAQUE_MOVES
    if (move_preview == window) set_move_preview(window,0,0,CUIS_MOVE_CANCEL);
#endif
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
static BOOL content_contains_at(const CUIS_WINDOW *window, LONG x, LONG y)
{
    if (window->corner_width && window->corner_height &&
        (QUAD)x >= (QUAD)window->x+window->width-window->corner_width &&
        (QUAD)y >= (QUAD)window->y+window->height-window->corner_height) return FALSE;
    return (QUAD)x >= (QUAD)window->x+window->content_left &&
        (QUAD)y >= (QUAD)window->y+window->content_top &&
        (QUAD)x < (QUAD)window->x+window->width-window->content_right &&
        (QUAD)y < (QUAD)window->y+window->height-window->content_bottom;
}

static BOOL content_contains(CUIS_WINDOW *window)
{
    return content_contains_at(window,pointer_x,pointer_y);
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
    if (client || window) fpoll_notify();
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
    CUIS_INPUT_WAIT *wait = client->input_wait && (client->input_wait->events & CUIS_READY_BUTTON) ?
        client->input_wait : client->button_resume_active ? &client->button_resume : NULL;
    if (changed) {
        snapshot.x = pointer_x; snapshot.y = pointer_y;
        snapshot.buttons = pointer_buttons; snapshot.state = cuis_input_modifiers();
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
static BOOL route_pointer_to(ULONG changed, CUIS_CLIENT **routed)
{
    CUIS_WINDOW *hit, *target;
    BOOL consumed;
    if (console_owner) return TRUE;
    if (!pointer_initialized || pointer_suppressed || pointer_legacy_drag) return FALSE;
#if CONF_WITH_AES_OPAQUE_MOVES
    if (move_preview && move_preview_released && (changed & pointer_buttons))
        set_move_preview(move_preview,0,0,CUIS_MOVE_CANCEL);
#endif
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
        if (routed) *routed = mouse_owner;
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
        if (routed) *routed = client;
        if (!pointer_buttons && background_capture) {
            sample_input_waits(); background_capture = NULL; surface_focus();
        }
        return TRUE;
    }
    if (!pointer_capture && (changed & pointer_buttons)) {
        if (hit) {
            pointer_capture = hit;
            if (hit->managed_activation && hit != window_front) {
                raise_notice(hit,CUIS_NOTICE_ACTIVATE);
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
    if (routed && target) *routed = target->client;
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

static BOOL route_pointer(ULONG changed)
{
#if CONF_WITH_USER_CALLBACKS
    pointer_packet_generation++;
#endif
    return route_pointer_to(changed,NULL);
}

#if CONF_WITH_USER_CALLBACKS
/* The hardware packet already routed button and motion ownership. A
 * coordinate adjustment cannot move the pointer into another window,
 * change grab/focus ownership or overwrite a later packet. */
void cuis_pointer_callback_result(PD *owner, UQUAD packet, LONG *x, LONG *y)
{
    CUIS_WINDOW *current, *destination;
    CUIS_CLIENT *client;
    if (packet != pointer_packet_generation || console_owner || pointer_suppressed ||
        pointer_legacy_drag || surface_capture || pointer_activation_drag || pointer_control_drag) {
        *x = *y = -1;
        return;
    }
    current = window_at(pointer_x,pointer_y);
    client = mouse_owner ? mouse_owner :
        pointer_capture ? pointer_capture->client : current ? current->client : background_front;
    if (!client || client->owner != owner) {
        *x = *y = -1;
        return;
    }
    destination = window_at(*x,*y);
    if (*x >= 0 && *x < pointer_width && *y >= 0 && *y < pointer_height &&
        current == destination &&
        (current ? (current->client == client && content_contains_at(current,*x,*y)) :
         (!surface_owner || *y >= surface_height))) {
        if (pointer_x != *x || pointer_y != *y) {
            pointer_x = *x;
            pointer_y = *y;
            route_pointer_to(0,NULL);
            cuis_pointer_sync();
            sample_input_waits();
        }
    }
    *x = pointer_x;
    *y = pointer_y;
}
#endif

static void refresh_pointer_bounds(void)
{
    SCREEN_MODE_DESC mode;
    LONG old_x, old_y;
    UQUAD flags;
    screen_get_current_mode_desc(&mode);
    if (!mode.width || !mode.height) return;
    flags = cuis_input_lock();
    pointer_width = mode.width > 32768U ? 32768L : mode.width;
    pointer_height = mode.height > 32768U ? 32768L : mode.height;
    old_x = pointer_x; old_y = pointer_y;
    if (!pointer_initialized) {
        pointer_x = pointer_width / 2;
        pointer_y = pointer_height / 2;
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
static BOOL pointer_packet(WORD dx, WORD dy, ULONG buttons, WORD wheel, LONG *out_x, LONG *out_y)
{
    UQUAD flags = cuis_input_lock();
    LONG x, y;
    ULONG old = pointer_buttons;
    BOOL consumed;
#if CONF_WITH_USER_CALLBACKS
    CUIS_CLIENT *routed = NULL;
    UQUAD packet = ++pointer_packet_generation;
#endif
    pointer_buttons = buttons & 3;
    if (!pointer_initialized) {
        cuis_input_unlock(flags);
        return FALSE;
    }
    x = pointer_x + dx;
    y = pointer_y + dy;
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
    } else {
#if CONF_WITH_USER_CALLBACKS
        consumed = route_pointer_to(old ^ pointer_buttons,&routed);
        if (routed) {
            if (old != pointer_buttons)
                cuis_input_pointer_callback(routed->owner,USER_POINTER_BUTTON,pointer_buttons,0,packet);
            if (dx || dy)
                cuis_input_pointer_callback(routed->owner,USER_POINTER_MOTION,pointer_x,pointer_y,packet);
            if (wheel)
                cuis_input_pointer_callback(routed->owner,USER_POINTER_WHEEL,0,wheel,packet);
        }
#else
        (void)wheel;
        consumed = route_pointer(old ^ pointer_buttons);
#endif
    }
    cuis_pointer_sync();
    sample_input_waits();
    if (!pointer_buttons) pointer_control_drag = FALSE;
    cuis_input_unlock(flags);
    return consumed;
}
BOOL cuis_pointer_packet(WORD dx, WORD dy, ULONG buttons, LONG *out_x, LONG *out_y)
{
    return pointer_packet(dx,dy,buttons,0,out_x,out_y);
}

void cuis_mouse_packet_wheel(SBYTE *packet, WORD wheel)
{
    if (((UBYTE)packet[0] & 0xf8) == 0xf8 &&
        pointer_packet(packet[1],packet[2],((packet[0] & 2) >> 1) | ((packet[0] & 1) << 1),
                       wheel,NULL,NULL)) return;
    cuis_input_call_pointer(packet);
}

void cuis_mouse_packet(SBYTE *packet) { cuis_mouse_packet_wheel(packet,0); }

static void unlink_visible(CUIS_WINDOW *window)
{
    CUIS_WINDOW **link = &window_front;
#if CONF_WITH_CDIS_SURFACES
    if (window->overlay_tid) link = &overlay_front;
#endif
    while (*link && *link != window) link = &(*link)->znext;
    if (*link) *link = window->znext;
    window->znext = NULL;
}

static void hide_window(CUIS_WINDOW *window)
{
    UQUAD flags = cuis_input_lock();
    if (!window->visible) { cuis_input_unlock(flags); return; }
    unlink_visible(window);
    window->visible = FALSE;
#if CONF_WITH_CDIS_SURFACES
    if (window->overlay_tid) {
        damage_overlay(window);
        cuis_input_unlock(flags);
        return;
    }
#endif
    cancel_background_controls();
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
#if CONF_WITH_CDIS_SURFACES
    scene_changed = TRUE;
#endif
    if (background_capture == client) {
        background_capture = NULL; pointer_suppressed = pointer_buttons != 0;
    }
    if (active) {
        if (keyboard_owner != client) client->key_head = client->key_count = 0;
        if (background_front) background_front->background_dirty = TRUE;
        else if (!console_owner) cdis_console_visible(TRUE);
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
    for (link=&clients; *link && ((*link)->owner!=owner || (*link)->explicit_client || (*link)->retired);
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
        if (client->owner==run && client->handle==handle && !client->retired) return client;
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

static BOOL display_unowned(void)
{
    return !console_owner && !console_process.file.owned && !display_owner;
}

static BOOL display_available(void *argument)
{
    (void)argument;
#if CONF_WITH_CDIS_SURFACES
    /* A staged frame can yield after changing scanout. Wait for its
     * publication to finish or be abandoned before handing out a grant. */
    if (cuis_scanout_publishing()) return FALSE;
#endif
    return display_unowned();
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

LONG cuis_pointer_update(UQUAD handle, UQUAD operation, UQUAD address)
{
    CUIS_CLIENT *client = *find_owner(run);
    MFORM form;
    UQUAD flags;
    LONG result = E_OK;

    if (handle > 0x7fffffffULL || operation > CUIS_POINTER_SHOW_RESET ||
        (operation != CUIS_POINTER_FORM && address)) return EINVAL;
    if (!client || handle != client->handle) return EACCDN;
    if (operation == CUIS_POINTER_FORM &&
        (!address || !kproc_copy_from_user(&form,address,sizeof(form)))) return EIMBA;
    flags = cuis_input_lock();
    switch (operation) {
    case CUIS_POINTER_FORM:
        client->pointer_style = form;
        client->pointer_style_set = TRUE;
        break;
    case CUIS_POINTER_HIDE:
        if (client->pointer_hide_depth == 32767) result = ERANGE;
        else client->pointer_hide_depth++;
        break;
    case CUIS_POINTER_SHOW:
        if (client->pointer_hide_depth) client->pointer_hide_depth--;
        break;
    case CUIS_POINTER_SHOW_RESET:
        client->pointer_hide_depth = 0;
        break;
    }
    if (result == E_OK) cuis_pointer_sync();
    cuis_input_unlock(flags);
    return result;
}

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
    else if (!owns_display(client)) result = EACCDN;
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
    /* Legacy desktops can draw through a typed VDI workstation before
     * they have a CDIS surface. Registration transfers background
     * ownership, so stop copying terminal pixels to physical scanout. */
    if (action == 1 && result == E_OK && !console_owner)
        cdis_console_visible(FALSE);
    cuis_input_unlock(flags); return result;
}

LONG cuis_display_info(UQUAD output)
{
    CUIS_DISPLAY_STATE state = {0};
    SCREEN_MODE_DESC mode;
    CUIS_WINDOW *back;
    UQUAD flags;

    if (!output || (output & 3) || output > 0x100000000ULL - sizeof(state)) return EINVAL;
    flags = cuis_input_lock();
    if (!*find_owner(run)) { cuis_input_unlock(flags); return EACCDN; }
    screen_get_current_mode_desc(&mode);
    state.width = mode.width;
    state.height = mode.height;
    state.menu_height = surface_height;
    if (background_front) state.background = background_front->aes_id;
    if (window_front) {
        state.first_window = window_front->identifier;
        state.first_owner = window_front->client->aes_id;
        if (window_front->znext) state.next_window = window_front->znext->identifier;
        for (back = window_front; back->znext; back = back->znext) { }
        state.last_window = back->identifier;
    }
    cuis_input_unlock(flags);
    return kproc_copy_to_user_checked(output, &state, sizeof(state));
}

static LONG surface_status(CUIS_CLIENT *client, UQUAD action, UQUAD detail, ULONG tid)
{
    LONG flags;

    if (action > CUIS_SURFACE_SETTLE || detail > 1 || (action != CUIS_SURFACE_SETTLE && detail))
        return EINVAL;
    if (action != CUIS_SURFACE_PEEK && !owns_display(client)) return EACCDN;
    if (action == CUIS_SURFACE_SETTLE) {
        if (surface_work.client != client || surface_work.tid != tid) return EACCDN;
        settle_surface_work(detail != 0);
        return E_OK;
    }

    flags = surface_owner == client ? CUIS_SURFACE_OWNED | (mouse_owner ? 0 : client->surface_events) : 0;
    if (action == CUIS_SURFACE_CLAIM && (flags & (CUIS_SURFACE_DIRTY | CUIS_SURFACE_POINTER))) {
        if (surface_painter || surface_work.client) return EAGAIN;
        surface_work.client = client;
        surface_work.tid = tid;
        surface_work.events = client->surface_events;
        client->surface_events = 0;
    }
    return flags;
}

LONG cuis_surface_service(ULONG function, UQUAD handle, UQUAD argument, UQUAD detail)
{
    CUIS_CLIENT *client;
    SCREEN_MODE_DESC mode;
    ULONG tid = kthread_tid(ksched_exit_thread(run));
    UQUAD flags;
    LONG result;

    if (handle > 0x7fffffffULL) return EINVAL;
    flags = cuis_input_lock();
    client = *find_owner(run);
    if (!client || client->handle != handle) { cuis_input_unlock(flags); return EACCDN; }
    if (function == CUIS_SURFACE_STATUS) {
        result = surface_status(client,argument,detail,tid);
    } else if (function == CUIS_SURFACE_BEGIN) {
        screen_get_current_mode_desc(&mode);
        if (detail || argument > 32767 || (argument && (argument >= mode.height || !mode.width))) result = EINVAL;
        else if (!owns_display(client) || surface_painter || surface_work.client) result = EACCDN;
        else if ((surface_capture && surface_capture != client) || (argument && mouse_owner && mouse_owner != client)) result = EAGAIN;
        else if (surface_ticket == 0x7fffffffUL) result = ENSMEM;
        else {
            surface_painter = client;
            surface_paint_height = argument;
            surface_paint_tid = tid;
            result = (LONG)++surface_ticket;
        }
    } else if (function == CUIS_SURFACE_END) {
        if (!argument || argument > 0x7fffffffULL || detail > 1) result = EINVAL;
        else if (!owns_display(client) || surface_painter != client || surface_paint_tid != tid ||
                 surface_ticket != argument) result = EACCDN;
        else if (detail && surface_capture && surface_capture != client) result = EAGAIN;
        else {
            if (detail) {
#if CONF_WITH_CDIS_SURFACES
                cdis_image_release(client->menu_image);
                client->menu_image = surface_paint_image;
                surface_paint_image = NULL;
                menu_damage = TRUE;
#endif
                surface_register(client,surface_paint_height);
            }
            discard_surface_paint();
            result = E_OK;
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
    } else if (command == CUIS_FD_ARM64) {
        spec->kind = XFS_IOCTL_INOUT;
        spec->size = sizeof(CUIS_POLL_REQUEST64);
    } else if (command == CUIS_FD_DISARM) {
        spec->kind = XFS_IOCTL_IN;
        spec->size = sizeof(UQUAD);
    } else if (command == CUIS_FD_CLOCK) {
        spec->kind = XFS_IOCTL_OUT;
        spec->size = sizeof(ULONG);
    } else if (command == CUIS_FD_CLOCK64) {
        spec->kind = XFS_IOCTL_OUT;
        spec->size = sizeof(UQUAD);
    } else if (command == CUIS_FD_COMMIT) {
        spec->kind = XFS_IOCTL_IN;
        spec->size = sizeof(CUIS_POLL_COMMIT);
    } else if (command == CUIS_FD_STREAM) {
        spec->kind = XFS_IOCTL_IN;
        spec->size = sizeof(CUIS_STREAM_REQUEST);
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

static LONG prepare_message_socket(ULONG endpoint);
static void consume_batch_record(ULONG endpoint, UWORD provenance, ULONG tag, ULONG part, ULONG bytes);

/* Caller holds the input lock across descriptor and registry publication. */
static LONG open_endpoint(CUIS_CLIENT *client)
{
    XFS_FILE *description;
    LONG result;

    if (client->poll_file)
        return endpoint_binding_live(client,&client->poll_file->fp) ? client->poll_fd : EIHNDL;
    description = ptos_xfs_alloc(sizeof(*description));
    if (!description) return ENSMEM;
    memset(description, 0, sizeof(*description));
    if (!client_get(client)) {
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
        client->poll_fd = result;
    } else {
        client_put(client);
        ptos_xfs_free(description);
    }
    return result;
}

LONG cuis_endpoint_fd(UQUAD session, UQUAD action)
{
    CUIS_CLIENT *client;
    FS_CLOSE_REPORT close;
    UQUAD flags;
    LONG result;

    if (session > 0x7fffffffULL || action > CUIS_FD_MESSAGE) return EINVAL;
    flags = cuis_input_lock();
    client = owned_client(session);
    if (!client) result = EACCDN;
    else if (action == CUIS_FD_ACQUIRE) result = open_endpoint(client);
    else if (action == CUIS_FD_MESSAGE) {
        if (client->message_socket) {
            result = process_files_binding_generation(run,client->message_fd) == client->message_binding ?
                client->message_fd : EIHNDL;
        } else if (client->explicit_client || client->library_context) {
            result = unix_socket_mailbox_open(client->handle,client->aes_id,prepare_message_socket,consume_batch_record);
        } else {
            result = EACCDN;
        }
        if (result >= 0 && !client->message_socket) {
            client->message_socket = TRUE;
            client->message_fd = result;
            client->message_binding = process_files_binding_generation(run,result);
        }
    }
    else if (!client->poll_file) result = E_OK;
    else if (!endpoint_binding_live(client,&client->poll_file->fp)) result = EIHNDL;
    else {
        PROCESS_FD fd = client->poll_fd;

        cuis_input_unlock(flags);
        return process_files_close(run,fd,TRUE,&close);
    }
    cuis_input_unlock(flags);
    return result;
}
static void window_put(CUIS_WINDOW *window)
{
    if (!--window->references) kfree(window);
}
static void window_retire(CUIS_WINDOW *window)
{
    UQUAD flags = cuis_input_lock();
#if CONF_WITH_CDIS_SURFACES
    cdis_image_release(window->image);
    window->image = NULL;
#endif
    window->retired = TRUE;
    window_put(window);
    cuis_input_unlock(flags);
}

static void destroy_window(CUIS_CLIENT *client, CUIS_WINDOW **link)
{
    CUIS_WINDOW *window = *link;
    if (window->pending_regions) kfree(window->pending_regions);
    if (window->display_regions) kfree(window->display_regions);
    hide_window(window);
    *link = window->next;
    client->window_count--;
    window_total--;
    window_retire(window);
}

#if CONF_WITH_CDIS_SURFACES
static void discard_overlays(CUIS_CLIENT *client, ULONG tid)
{
    CUIS_WINDOW **link = &client->windows;
    while (*link) {
        ULONG owner = (*link)->overlay_tid;
        if (owner && (!tid || owner == tid)) destroy_window(client,link);
        else link = &(*link)->next;
    }
}
#endif

/* IRQs are masked. Release the redraw grant before waking contenders. */
static void release_display(CUIS_CLIENT *client)
{
#if CONF_WITH_AES_OPAQUE_MOVES
    if (move_preview && !move_preview_released && move_preview->client == client)
        set_move_preview(move_preview,0,0,CUIS_MOVE_CANCEL);
#endif
#if CONF_WITH_CDIS_SURFACES
    discard_overlays(client,0);
#endif
    discard_surface_activity(client);
    end_keyboard();
    clear_display_regions(client);
    display_owner = NULL;
    display_tid = display_depth = 0;
    surface_focus();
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
    ksched_cancel_point();
    return EACCDN; /* defensive fallback; managed cancellation does not return */
}

LONG cuis_display_lock(UQUAD handle, UQUAD acquire, UQUAD block)
{
    CUIS_CLIENT *client;
    SCREEN_MODE_DESC mode;
    UQUAD flags;
    if (handle > 0x7fffffffULL || acquire > 1 || block > CUIS_DISPLAY_TRY_REDRAW || (!acquire && block)) return EINVAL;
    flags = cuis_input_lock();
    for (;;) {
        if (ksched_cancellation_pending()) return cancel_after_unlock(flags);
        client = *find_owner(run);
        if (!client || client->handle != handle) { cuis_input_unlock(flags); return EACCDN; }
        if (!acquire) {
            if (!owns_display(client)) { cuis_input_unlock(flags); return EACCDN; }
            if (!--display_depth) release_display(client);
            cuis_input_unlock(flags); return E_OK;
        }
        if (owns_display(client)) {
            if (display_depth == 0xffffffffUL) { cuis_input_unlock(flags); return ERANGE; }
            display_depth++;
            cuis_input_unlock(flags); return E_OK;
        }
        if (display_available(NULL)) {
            screen_get_current_mode_desc(&mode);
            if (!mode.width || !mode.height) { cuis_input_unlock(flags); return EINVFN; }
            display_clip.x = display_clip.y = 0;
            display_clip.width = mode.width; display_clip.height = mode.height;
            display_depth = 1; display_owner = client;
            display_tid = kthread_tid(ksched_exit_thread(run));
            cuis_input_unlock(flags); return E_OK;
        }
        /* A mouse owner must never sleep behind a foreign display owner:
         * that owner can be waiting for this gesture's mouse control. An
         * in-progress compositor copyout does not depend on mouse control.
         * EACCDN distinguishes contention from the EAGAIN borrow case below;
         * ordinary nonblocking callers retain their existing EAGAIN result,
         * while redraw-specific probes also report the lock-order conflict. */
        if (block && mouse_owner == client && !display_unowned()) {
            cuis_input_unlock(flags); return EACCDN;
        }
        if (block != 1) { cuis_input_unlock(flags); return EAGAIN; }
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
    return client->retired || (!console_owner && !console_process.file.owned && !mouse_owner && (!pointer_buttons ||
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
    if (!client || client->handle != handle || !owns_display(client) || mouse_owner != client) {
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
    if (!client || client->handle != handle || !owns_display(client)) {
        cuis_input_unlock(flags); return EACCDN;
    }
    if (width && height && background_front) background_front->background_dirty = TRUE;
    if (width && height && surface_owner == client && (LONG)y < surface_height &&
        (QUAD)(LONG)y + (LONG)height > 0 && (LONG)x < display_clip.width && (QUAD)(LONG)x + (LONG)width > 0)
        client->surface_events |= CUIS_SURFACE_DIRTY;
    if (width && height) for (window = window_front; window; window = window->znext)
        if (window_intersects(window,(LONG)x,(LONG)y,(LONG)width,(LONG)height))
            request_window_redraw(window);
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

static void release_process_receipts(struct cuis_process_receipts *, PD *);
static void retire_process_receipts_for_thread(ULONG);
static BOOL process_receipt_ready(const CUIS_CLIENT *);
static void session_exit_client(CUIS_CLIENT *client)
{
    CUIS_CLIENT **link=&clients;
    while (*link && *link!=client) link=&(*link)->next;
    if (*link) {
        CUIS_WINDOW *window;
        struct cuis_process_receipts *process_receipts;
        PD *owner = client->owner;
        ULONG i;
        UQUAD flags = cuis_input_lock();
        client->retired = TRUE; /* Predicates wake without targeting a replacement session. */
        if (client->poll_file) fpoll_notify();
        process_receipts = client->process_receipts;
        client->process_receipts = NULL;
        if (client->stream_read) client->stream_read->state = STREAM_RETIRED;
        if (client->stream_write) client->stream_write->state = STREAM_RETIRED;
        cohort_leave(client);
        for (i = 0; i < CUIS_ENTRY_LIMIT; i++)
            if (directory_entries[i].owner == client) directory_entries[i].owner = NULL;
        client->input_wait = NULL;
        if (windowless_focus == client) windowless_focus = NULL;
        background_remove(client);
        client->pointer_style_set = FALSE; client->pointer_hidden = client->pointer_hide_depth = 0;
        if (pointer_fallback == client) pointer_fallback = NULL;
        discard_surface_activity(client);
        client->surface_height = 0; surface_remove(client);
#if CONF_WITH_CDIS_SURFACES
        cdis_image_release(client->menu_image);
        client->menu_image = NULL;
#endif
        if (surface_capture == client) { surface_capture = NULL; pointer_suppressed = pointer_buttons != 0; }
        if (surface_owner == client) surface_fallback(client);
        if (mouse_owner == client) end_mouse();
        if (display_owner == client) release_display(client);
        cuis_input_unlock(flags);
        if (client->message_socket) {
            unix_socket_mailbox_retire(client->handle);
            process_files_close_exact(owner,client->message_fd,client->message_binding);
        }
        while ((window = client->windows) != NULL) {
            client->windows = window->next;
            hide_window(window);
            window_total--;
            window_retire(window);
        }
        if (client->background) {
            clear_display_regions(client);
#if CONF_WITH_CDIS_SURFACES
            cdis_image_release(client->background->image);
#endif
            kfree(client->background);
        }
        flags = cuis_input_lock();
        surface_focus();
#if CONF_WITH_CDIS_SURFACES
        /* No mapped scene remains to display. Release its pins here so
         * final closes need not wait for another composition tick. */
        if (!mapped_display()) invalidate_frame();
#endif
        cuis_pointer_sync();
        *link = client->next;
        client->owner = NULL;
        cuis_input_unlock(flags);
        endpoint_abort(client,0);
        release_process_receipts(process_receipts, owner);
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

static void enter_console(PD *owner)
{
    CUIS_CLIENT *peer;
    CUIS_WINDOW *window;

    console_owner = owner;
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
    vt52_console_mode(TRUE);
}

void cuis_process_started(PD *pd)
{
    if (console_process.file.owned) {
        KPROC *process = kproc_retain(pd);
        UQUAD flags = cuis_input_lock();

        if (process && process_fd_observer(&console_process) == process)
            enter_console(pd);
        cuis_input_unlock(flags);
        if (process) kproc_release(process);
    }
}

void cuis_process_exit(PD *owner)
{
    CUIS_CLIENT *client;
    if (console_process.file.owned) {
        PROCESS_FD_BINDING release = {0};
        KPROC *process = kproc_retain(owner);
        UQUAD flags = cuis_input_lock();

        if (process && process_fd_observer(&console_process) == process) {
            release = console_process;
            memset(&console_process, 0, sizeof(console_process));
        }
        cuis_input_unlock(flags);
        process_fd_unpin(&release);
        if (process) kproc_release(process);
    }
    if (console_owner && console_owner == owner) {
        UQUAD flags = cuis_input_lock();
        console_owner = NULL;
        vt52_console_mode(FALSE);
        if (!background_front) cdis_console_visible(TRUE);
        pointer_suppressed = pointer_buttons != 0;
        if (surface_owner) surface_owner->surface_events |= CUIS_SURFACE_DIRTY;
        repaint_windows(TRUE); cuis_pointer_sync();
        cuis_input_unlock(flags);
    }
    while ((client=*find_any_owner(owner))!=NULL) session_exit_client(client);
#if CONF_WITH_CDIS_SURFACES
    cdis_reap_images();
#endif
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

static LONG copy_endpoint_metadata(UQUAD address, CUIS_ENDPOINT_METADATA *metadata)
{
    LONG result;

    if (!address || (address & 3) || address > 0x100000000ULL - sizeof(*metadata)) return EINVAL;
    result = kproc_copy_from_user_checked(metadata,address,sizeof(*metadata));
    if (result != E_OK) return result;
    if (!metadata->fields || (metadata->fields & ~(CUIS_META_LABEL | CUIS_META_TAG)) ||
        metadata->label_length > sizeof(metadata->label) || metadata->tag > 0x7fffffffUL ||
        (!(metadata->fields & CUIS_META_LABEL) && metadata->label_length) ||
        (!(metadata->fields & CUIS_META_TAG) && metadata->tag)) return EINVAL;
    return E_OK;
}

static void publish_endpoint_metadata(CUIS_CLIENT *client, const CUIS_ENDPOINT_METADATA *metadata)
{
    if (metadata->fields & CUIS_META_LABEL) {
        memcpy(client->label,metadata->label,metadata->label_length);
        client->label_length = metadata->label_length;
    }
    if (metadata->fields & CUIS_META_TAG) client->tag = metadata->tag;
}

LONG cuis_endpoint_start(UQUAD mode, UQUAD address)
{
    CUIS_ENDPOINT_METADATA metadata;
    CUIS_CLIENT *client;
    KPROC *process;
    UQUAD flags;
    LONG result;

    if ((mode & ~(UQUAD)(CUIS_SESSION_NEW | CUIS_SESSION_BE_WORDS | CUIS_SESSION_CONTEXT)) ||
        ((mode & CUIS_SESSION_CONTEXT) && !address)) return EINVAL;
    if (address) {
        result = copy_endpoint_metadata(address,&metadata);
        if (result != E_OK) return result;
        if (metadata.fields != (CUIS_META_LABEL | CUIS_META_TAG)) return EINVAL;
    }

    refresh_pointer_bounds();
    flags = cuis_input_lock();
    if (ksched_cancellation_pending()) {
        cuis_input_unlock(flags);
        return EACCDN;
    }
    client = mode & CUIS_SESSION_NEW ? NULL : *find_owner(run);
    if (client && client->library_context && (mode & CUIS_SESSION_CONTEXT)) {
        client = NULL;
        mode |= CUIS_SESSION_NEW;
    }
    if (client) {
        if ((address || mode) && client->stream_be_words != !!(mode & CUIS_SESSION_BE_WORDS)) {
            cuis_input_unlock(flags);
            return EINVAL;
        }
        result = address ? open_endpoint(client) : E_OK;
        if (result >= 0) {
            if (address) publish_endpoint_metadata(client,&metadata);
            if (mode & CUIS_SESSION_CONTEXT) client->library_context = TRUE;
            result = (LONG)client->handle;
        }
        cuis_input_unlock(flags);
        return result;
    }
    if (cohort.owner) {
        cuis_input_unlock(flags);
        return EAGAIN;
    }
    if (next_handle > 0x7fffffffUL || last_aes_id == 32767) {
        cuis_input_unlock(flags);
        return ENSMEM;
    }
    process = kproc_retain(run);
    if (!process) {
        cuis_input_unlock(flags);
        return EACCDN;
    }
    client = kalloc(sizeof(*client));
    if (!client) {
        cuis_input_unlock(flags);
        kproc_release(process);
        return ENSMEM;
    }
    client->process = process;
    client->references = 1; client->retired = FALSE;
    client->explicit_client = (mode & CUIS_SESSION_NEW) != 0;
    client->library_context = (mode & CUIS_SESSION_CONTEXT) != 0;
    client->stream_be_words = (mode & CUIS_SESSION_BE_WORDS) != 0;
    client->windows = client->background = NULL;
#if CONF_WITH_CDIS_SURFACES
    client->menu_image = NULL;
#endif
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
    client->message_socket = FALSE;
    client->message_fd = -1;
    client->message_binding = 0;
    client->process_receipts = NULL;
    client->process_receipt_generation = 0;
    client->stream_head = client->stream_bytes = 0;
    client->stream_head_token = 1;
    client->button_sequence = 0; client->button_policy = 1;
    client->history_head = client->history_count = 0; client->history_exhausted = FALSE;
    client->edge_head = client->edge_count = client->recent_count = client->recent_buttons = 0;
    client->input_wait = NULL;
    client->wait_operation = 0;
    client->poll_file = NULL;
    client->poll_wait = NULL;
    client->poll_tid = 0;
    client->poll_fd = -1;
    client->button_resume_active = FALSE; client->resume_operation = 0;
    client->button_resume_head = client->button_resume_count = 0;
    client->isolated_mouse = FALSE;
    client->pointer_style_set = FALSE; client->pointer_hidden = client->pointer_hide_depth = 0;
    client->surface_height = client->surface_events = 0; client->surface_next = NULL;
    client->key_head = client->key_count = 0;
    memset(&client->input_filter, 0, sizeof(client->input_filter));
    client->owner = run;

    if (address) {
        result = open_endpoint(client);
        if (result < 0) {
            cuis_input_unlock(flags);
            client_put(client);
            return result;
        }
        publish_endpoint_metadata(client,&metadata);
    }
    client->aes_id = ++last_aes_id;
    client->handle = next_handle++;
    if (client->explicit_client) {
        CUIS_CLIENT **tail = &clients;

        while (*tail) tail = &(*tail)->next;
        client->next = NULL;
        *tail = client;
    } else {
        client->next = clients;
        clients = client;
    }
    cuis_input_unlock(flags);
    return (LONG)client->handle;
}

LONG cuis_service(ULONG function, UQUAD handle)
{
    CUIS_CLIENT *client;

    if (function == CUIS_SESSION_START) return cuis_endpoint_start(handle,0);
    if (function != CUIS_SESSION_QUERY && function != CUIS_SESSION_END) return EINVFN;
    if (handle > 0x7fffffffULL) return EINVAL;
    client = owned_client(handle);
    if (!client) return EACCDN;
    if (function == CUIS_SESSION_END) session_exit_client(client);
    return E_OK;
}

static CUIS_CLIENT *find_handle(UQUAD handle)
{
    CUIS_CLIENT *client;
    for (client = clients; client && client->handle != handle; client = client->next) ;
    return client && !client->retired ? client : NULL;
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

static void consume_batch_record(ULONG endpoint, UWORD provenance, ULONG tag, ULONG part, ULONG bytes)
{
    UQUAD flags = cuis_input_lock();
    CUIS_CLIENT *client = find_handle(endpoint);
    if (client) {
        BOOL result = provenance != PTOS_RECORD_BATCH_REQUEST;
        ULONG *unread = result ? &client->cohort_result_unread : &client->cohort_unread;
        ULONG token = result ? client->cohort_result_token : client->cohort_id;
        if (token == tag && bytes <= *unread) *unread -= bytes;
        client->cohort_read_token = tag;
        client->cohort_read_result = result;
        client->cohort_read_offset = part;
        client->cohort_read_bytes = bytes;
    }
    cuis_input_unlock(flags);
}

static BOOL cohort_space(CUIS_CLIENT *client, ULONG bytes)
{
    if (!client->message_socket) return CUIS_STREAM_BYTES - client->stream_bytes >= bytes;
    /* A pending child completion is published before this control record. */
    return !process_receipt_ready(client) &&
        unix_socket_mailbox_space(client->handle,bytes,cohort.words && !(bytes % 16) ? bytes / 16 : 1);
}

static ULONG cohort_work(CUIS_CLIENT *client)
{
    if (!cohort.owner) return 0;
    if (client == cohort.owner) {
        if (cohort.phase == BATCH_REPLIED) {
            ULONG bytes=cohort.reply_publish_bytes ? cohort.reply_publish_bytes:cohort.bytes;
            if (cohort_space(client,bytes)) return CUIS_BATCH_REPLY;
        } else if (cohort.phase == BATCH_SEALED && !cohort.remaining && cohort_space(client,cohort.bytes))
            return CUIS_BATCH_DRAINED;
    } else if (cohort.phase == BATCH_SEALED && client->cohort_id == cohort.token) {
        if (!client->cohort_delivered && client->cohort_bytes && cohort_space(client,client->cohort_bytes))
            return CUIS_BATCH_REQUEST;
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
                          BOOL own_receipt, BOOL words)
{
    ULONG at = (client->stream_head+client->stream_bytes)%CUIS_STREAM_BYTES;
    ULONG first = CUIS_STREAM_BYTES-at, i;
    UWORD *senders = (UWORD *)(client->stream_data+CUIS_STREAM_BYTES);
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    if (client->stream_be_words && words) {
        for (i = 0; i < bytes; i++)
            client->stream_data[(at+i)%CUIS_STREAM_BYTES] = data[i^1];
    } else
#endif
    {
        (void)words;
        if (first > bytes) first = bytes;
        memcpy(client->stream_data+at,data,first);
        if (first < bytes) memcpy(client->stream_data,data+first,bytes-first);
    }
    for (i = 0; i < bytes; i++) senders[(at+i)%CUIS_STREAM_BYTES] = (UWORD)sender;
    if (own_receipt) senders[at] = STREAM_RECEIPT_START | (UWORD)bytes;
    client->stream_bytes += bytes;
}

static LONG publish_cohort(CUIS_CLIENT *client, const UBYTE *data, ULONG bytes,
                           UWORD sender, UWORD provenance, BOOL words)
{
    UBYTE frames[CUIS_BATCH_BYTES + (CUIS_BATCH_BYTES / 16) * PTOS_AES_HEADER_SIZE];
    unsigned i;

    if (!client->message_socket) {
        stream_append(client,data,bytes,sender,FALSE,words);
        return E_OK;
    }
    if (!words || bytes % 16) {
        ptos_aes_message_header(frames,0x10000UL);
        frames[1] = PTOS_AES_FRAME_LEGACY;
        memcpy(frames + PTOS_AES_HEADER_SIZE,data,bytes);
        return unix_socket_mailbox_batch(client->handle,sender,provenance,cohort.token,
                                         frames,bytes + PTOS_AES_HEADER_SIZE,1);
    }
    for (i = 0; i < bytes / 16; i++) {
        WORD message[8];
        memcpy(message,data + 16 * i,sizeof(message));
        ptos_aes_words_frame(frames + i * (PTOS_AES_HEADER_SIZE + 16),message);
    }
    return unix_socket_mailbox_batch(client->handle,sender,provenance,cohort.token,
                                     frames,PTOS_AES_HEADER_SIZE + 16,bytes / 16);
}
LONG cuis_endpoint_barrier(UQUAD session, UQUAD action, UQUAD token)
{
    CUIS_CLIENT *client, *peer;
    UQUAD flags;
    LONG result=E_OK;
    if (session>0x7fffffffULL || token>0x7fffffffULL || action>CUIS_BARRIER_ACQUIRE_WORDS)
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
    if (!client->message_socket && !client->stream_data) {
        client->stream_data=kalloc(CUIS_STREAM_BYTES*(1+sizeof(UWORD)));
        if (!client->stream_data) { result=ENSMEM; goto out; }
    }
    cohort.owner=client;
    cohort.token=++next_cohort;
    cohort.phase=BATCH_STAGING;
    cohort.sender=client->aes_id;
    cohort.words=action == CUIS_BARRIER_ACQUIRE_WORDS;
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

static LONG snapshot_batch(CUIS_CLIENT *client, UQUAD address, UQUAD flags)
{
    CUIS_BATCH_STATUS status = {0};
    BOOL owner = cohort.owner == client;

    if (cohort.owner && (owner || client->cohort_id == cohort.token)) {
        status.token = cohort.token;
        status.work = cohort_work(client);
        if (owner) status.phase = cohort.phase;
        else if (cohort.phase == BATCH_SEALED && !client->cohort_read_result &&
                 client->cohort_read_token == cohort.token) {
            status.request_offset = client->cohort_read_offset;
            status.request_bytes = client->cohort_read_bytes;
        }
    }
    /* A refusal remains attributable to its original batch after release. */
    if (client->cohort_read_result) {
        status.result_token = client->cohort_read_token;
        status.result_offset = client->cohort_read_offset;
        status.result_bytes = client->cohort_read_bytes;
    }
    cuis_input_unlock(flags);
    return kproc_copy_to_user_checked(address,&status,sizeof(status));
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
        if (token || !a || (a & 3) || a > 0x100000000ULL - sizeof(CUIS_BATCH_STATUS) || b || c || d) {
            result = EINVAL;
            goto out;
        }
        return snapshot_batch(client,a,flags);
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
            result=publish_cohort(client,client->cohort_data,client->cohort_bytes,cohort.owner->aes_id,
                                  PTOS_RECORD_BATCH_REQUEST,cohort.words);
            if (result < 0) goto out;
            client->cohort_unread=client->message_socket ? client->cohort_bytes : client->stream_bytes;
            client->cohort_delivered=TRUE;
            goto out;
        }
        if (c>1 || (d!=CUIS_BATCH_DRAINED && d!=CUIS_BATCH_REPLY)) { result=EINVAL; goto out; }
        /* The bytes were chosen for the caller's observed work state. A
         * refusal may arrive between QUERY and PUBLISH or during copyin. */
        if (work!=d) { result=EAGAIN; goto out; }
        if ((!a && (b || work==CUIS_BATCH_DRAINED)) ||
            (cohort.words && (b & 1)) ||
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
        if (!cohort_space(client,length)) { result=EAGAIN; goto out; }
        sender=cohort.sender;
        /* An unmodified participant refusal is an opaque byte payload. */
        result=publish_cohort(client,a ? data:cohort.data,length,sender,
                              work==CUIS_BATCH_DRAINED ? PTOS_RECORD_BATCH_COMPLETE : PTOS_RECORD_BATCH_REFUSAL,
                              cohort.words && a);
        if (result < 0) goto out;
        client->cohort_result_token=cohort.token;
        client->cohort_result_bytes=length;
        client->cohort_result_unread=client->message_socket ? length : client->stream_bytes;
        if (c) cohort_clear(); /* Generic barrier disposition selected by the owner. */
        else cohort.phase=CUIS_BATCH_FINISHED;
        goto out;
    }
    if (function==CUIS_BATCH_SEAL) {
        if (!owner || cohort.phase!=BATCH_STAGING || !a || a>CUIS_BATCH_BYTES || b>CUIS_BATCH_BYTES || c || d ||
            (cohort.words && ((a | b) & 1))) {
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
        if (!owner || cohort.phase != BATCH_STAGING || a > 0x7fffffffULL || !c || c > CUIS_BATCH_BYTES || d > 1 ||
            (cohort.words && (c & 1))) {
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
            if (!peer->message_socket && !peer->stream_data)
                peer->stream_data = kalloc(CUIS_STREAM_BYTES*(1+sizeof(UWORD)));
            if (!peer->message_socket && !peer->stream_data) result = ENSMEM;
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
LONG cuis_entry_service(ULONG function, UQUAD session, UQUAD slot, UQUAD reserved, UQUAD address, UQUAD bytes)
{
    CUIS_CLIENT *client, *owner;
    CUIS_ENTRY_STATE state = {0};
    UQUAD flags;
    LONG result;

    if (session > 0x7fffffffULL || reserved) return EINVAL;
    if (function != CUIS_ENTRY_PUBLISH && function != CUIS_ENTRY_INFO) return EINVFN;
    if (!owned_client(session)) return EACCDN;
    if (function == CUIS_ENTRY_PUBLISH) {
        if (!slot || slot > CUIS_ENTRY_LIMIT || !bytes || bytes > CUIS_ENTRY_BYTES) return EINVAL;
        result = kproc_copy_from_user_checked(state.data,address,(ULONG)bytes);
        if (result) return result;
    } else if (slot >= CUIS_ENTRY_LIMIT || bytes || !address || (address & 3) || address > 0x100000000ULL - sizeof(state)) return EINVAL;
    flags = cuis_input_lock();
    client = owned_client(session);
    if (!client || ksched_cancellation_pending()) { cuis_input_unlock(flags); return EACCDN; }
    if (function == CUIS_ENTRY_PUBLISH) {
        UQUAD limit = slot;

        for (slot = 0; slot < limit && directory_entries[slot].owner; slot++) ;
        if (slot == limit) result = EAGAIN;
        else {
            memcpy(directory_entries[slot].data,state.data,(ULONG)bytes);
            directory_entries[slot].bytes = (ULONG)bytes;
            directory_entries[slot].owner = client;
            result = (LONG)slot;
        }
    } else if (!(owner = directory_entries[slot].owner) || owner->retired) result = EFILNF;
    else {
        state.owner = owner->handle;
        state.bytes = directory_entries[slot].bytes;
        memcpy(state.data,directory_entries[slot].data,state.bytes);
        result = E_OK;
    }
    cuis_input_unlock(flags);
    if (function == CUIS_ENTRY_INFO && result == E_OK)
        result = kproc_copy_to_user_checked(address,&state,sizeof(state));
    return result;
}

LONG cuis_endpoint_publish(UQUAD session, UQUAD address)
{
    CUIS_ENDPOINT_METADATA metadata;
    CUIS_CLIENT *client;
    UQUAD flags;
    LONG result;

    if (session > 0x7fffffffULL) return EINVAL;
    if (!owned_client(session)) return EACCDN;
    result = copy_endpoint_metadata(address,&metadata);
    if (result != E_OK) return result;
    flags = cuis_input_lock();
    client = owned_client(session);
    if (!client || ksched_cancellation_pending()) result = EACCDN;
    else publish_endpoint_metadata(client,&metadata);
    cuis_input_unlock(flags);
    return result;
}

static LONG peer_raise(CUIS_CLIENT *client, UQUAD handle)
{
    CUIS_WINDOW **link, *window, *selected_windows = NULL, **tail = &selected_windows;
    CUIS_CLIENT *peer;
    LONG result;

    if (handle > 0x7fffffffULL) result = EINVAL;
    else if (!(peer = find_handle(handle))) result = EFILNF;
    else if (console_owner || (display_owner && !owns_display(client)) || mouse_owner || keyboard_owner ||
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
    return result;
}

static CUIS_CLIENT *peer_lookup(UQUAD key, UQUAD handle, const char *label, ULONG length)
{
    CUIS_CLIENT *peer, *selected = NULL;

    switch (key) {
    case CUIS_PEER_BY_ENDPOINT:
        return find_handle(handle);
    case CUIS_PEER_BACKGROUND:
        return background_front;
    case CUIS_PEER_ACTIVE:
        if (console_owner) return NULL;
        if (focus_window) return focus_window->client;
        if (windowless_focus) return windowless_focus;
        return background_front ? background_front : surface_owner;
    }

    for (peer = clients; peer; peer = peer->next) {
        if (peer->retired) continue;
        if (key == CUIS_PEER_BY_ID) {
            if (peer->aes_id == handle) return peer;
            continue;
        }
        if (key == CUIS_PEER_LATEST) {
            if (!selected || peer->handle > selected->handle) selected = peer;
            continue;
        }
        if (key == CUIS_PEER_BY_LABEL) {
            if (peer->label_length != length || memcmp(peer->label,label,length)) continue;
        } else if (handle != ~0ULL && peer->handle <= handle) continue;
        if (!selected || peer->handle < selected->handle) selected = peer;
    }
    return selected;
}

/* Return one coherent record, including for label lookup and enumeration.
 * No peer pointer survives a user copy. */
LONG cuis_peer_service(ULONG function, UQUAD session, UQUAD handle, UQUAD key, UQUAD address, UQUAD length)
{
    CUIS_CLIENT *client, *selected;
    CUIS_PEER_STATE state = {0};
    char label[CUIS_LABEL_MAX];
    UQUAD flags, number;
    LONG result;

    if (session > 0x7fffffffULL) return EINVAL;
    if (function == CUIS_PEER_RAISE) {
        if (key || address || length) return EINVAL;
        flags = cuis_input_lock();
        client = owned_client(session);
        result = client ? peer_raise(client,handle) : EACCDN;
        cuis_input_unlock(flags);
        return result;
    }
    if (function != CUIS_PEER_QUERY) return EINVFN;
    if (key > CUIS_PEER_LATEST || !address || (address & 3) ||
        address > 0x100000000ULL - sizeof(state)) return EINVAL;
    if (!owned_client(session)) return EACCDN;
    if (key == CUIS_PEER_BY_LABEL) {
        if (!length || length > sizeof(label)) return EINVAL;
        result = kproc_copy_from_user_checked(label,handle,(ULONG)length);
        if (result != E_OK) return result;
    } else if (length || (handle > 0x7fffffffULL && !(key == CUIS_PEER_AFTER && handle == ~0ULL)) ||
               (key == CUIS_PEER_BY_ID && (!handle || handle > 32767)) ||
               ((key == CUIS_PEER_BACKGROUND || key == CUIS_PEER_ACTIVE || key == CUIS_PEER_LATEST) && handle)) return EINVAL;
    flags = cuis_input_lock();
    if (!owned_client(session) || ksched_cancellation_pending()) {
        cuis_input_unlock(flags);
        return EACCDN;
    }
    selected = peer_lookup(key,handle,label,(ULONG)length);
    if (!selected || selected->retired) {
        cuis_input_unlock(flags);
        return EFILNF;
    }
    number = kproc_ref_number(selected->process);
    state.endpoint = selected->handle;
    state.client_id = selected->aes_id;
    state.process_low = (ULONG)number;
    state.process_high = (ULONG)(number >> 32);
    state.tag = selected->tag;
    state.state = (selected->surface_height ? CUIS_PEER_HAS_SURFACE : 0) |
                  (selected->background_registered ? CUIS_PEER_HAS_BACKGROUND : 0) |
                  (selected == background_front ? CUIS_PEER_BACKGROUND_FRONT : 0) |
                  (selected->message_socket ? CUIS_PEER_MESSAGE_SOCKET : 0);
    state.label_length = selected->label_length;
    memcpy(state.label,selected->label,state.label_length);
    cuis_input_unlock(flags);
    return kproc_copy_to_user_checked(address,&state,sizeof(state));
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

    if (!((function >= CUIS_WINDOW_CREATE && function <= CUIS_WINDOW_LOWER) || function == CUIS_FOCUS_QUERY
#if CONF_WITH_CDIS_SURFACES
          || function == CUIS_WINDOW_SURFACE
#endif
#if CONF_WITH_AES_OPAQUE_MOVES
          || function == CUIS_WINDOW_MOVE_PREVIEW
#endif
#ifdef CUIS_HOST_FIXTURE
          ||
          function == CUIS_WINDOW_IDENTIFY || function == CUIS_WINDOW_OUTSET || function == CUIS_WINDOW_POLICY ||
          function == CUIS_WINDOW_CONTENT || function == CUIS_WINDOW_CORNER
#endif
          )) return EINVFN;
    client = *find_owner(run);
    if (!client) return EACCDN;
#if CONF_WITH_CDIS_SURFACES
    if (function == CUIS_WINDOW_SURFACE) return bind_surface(client, a, b, c, d, e);
#endif
    if (function == CUIS_WINDOW_CREATE) {
        CUIS_WINDOW_FRAME frame = {0};
        KPROC_USER_COPY identifier = {0};
        LONG result = ENSMEM;
#if CONF_WITH_CDIS_SURFACES
        ULONG overlay_tid = 0;
#endif

        if (display_owner && !owns_display(client)) return EAGAIN;
        if (!valid_geometry(a, b, c, d)) return EINVAL;
        if (e) {
            if (e > 0x100000000ULL - sizeof(frame) || (e & 3)) return EINVAL;
            result = kproc_copy_from_user_checked(&frame, e, sizeof(frame));
            if (result) return result;
            if ((frame.flags & ~(CUIS_WINDOW_ACTIVATE | CUIS_WINDOW_OVERLAY)) || frame.identifier ||
                frame.content_left > 32767 || frame.content_top > 32767 ||
                frame.content_right > 32767 || frame.content_bottom > 32767 ||
                frame.corner_width > 32767 || frame.corner_height > 32767 ||
                c + frame.outset_right > 0x7fffffffULL || d + frame.outset_bottom > 0x7fffffffULL ||
                (QUAD)a + (QUAD)c + frame.outset_right > 0x7fffffffLL ||
                (QUAD)b + (QUAD)d + frame.outset_bottom > 0x7fffffffLL) return EINVAL;
            if (frame.flags & CUIS_WINDOW_OVERLAY) {
#if CONF_WITH_CDIS_SURFACES
                if (frame.flags != CUIS_WINDOW_OVERLAY || frame.outset_right || frame.outset_bottom ||
                    frame.content_left || frame.content_top || frame.content_right || frame.content_bottom ||
                    frame.corner_width || frame.corner_height) return EINVAL;
                overlay_tid = kthread_tid(ksched_exit_thread(run));
                if (!overlay_tid) return EACCDN;
#else
                return EINVFN;
#endif
            }
            result = kproc_user_copy_begin(&identifier, e + offsetof(CUIS_WINDOW_FRAME, identifier),
                                           sizeof(frame.identifier), TRUE);
            if (result) return result;
        }
        client = *find_owner(run);
        result = ENSMEM;
        if (!client || ksched_cancellation_pending()) { result = EACCDN; goto create_done; }
        if (display_owner && !owns_display(client)) { result = EAGAIN; goto create_done; }
#if CONF_WITH_CDIS_SURFACES
        if ((frame.flags & CUIS_WINDOW_OVERLAY) && !owns_display(client)) {
            result = EACCDN; goto create_done;
        }
#endif
        if (window_total >= CUIS_WINDOW_LIMIT || client->window_count >= CUIS_WINDOWS_PER_SESSION ||
            next_window_handle > 0x7fffffffUL) goto create_done;
        window = kalloc(sizeof(*window));
        if (!window) goto create_done;
        window->identifier = window_identifier();
        if (!window->identifier || (e && !kproc_user_copy_write(&identifier, &window->identifier))) {
            if (window->identifier) result = EIMBA;
            kfree(window);
            goto create_done;
        }
#if CONF_WITH_CDIS_SURFACES
        window->image = NULL;
        window->image_revision = 0;
        window->image_x = window->image_y = 0;
        window->overlay_tid = overlay_tid;
#if CONF_WITH_AES_OPAQUE_MOVES
        window->image_drawn = FALSE;
#endif
#endif
        window->references = 1; window->retired = FALSE;
        window->client = client;
        window->handle = next_window_handle++;
        window->znext = NULL;
        window->display_regions = window->pending_regions = NULL; window->display_regions_valid = FALSE;
        window->display_region_count = 0;
        window->corner_width = frame.corner_width; window->corner_height = frame.corner_height;
        window->content_left = frame.content_left; window->content_top = frame.content_top;
        window->content_right = frame.content_right; window->content_bottom = frame.content_bottom;
        window->control_head = window->control_count = 0; window->control_overflow = FALSE;
        window->outset_right = frame.outset_right; window->outset_bottom = frame.outset_bottom;
        window->visible = FALSE;
        window->managed_activation = (frame.flags & CUIS_WINDOW_ACTIVATE) != 0; window->notices = 0;
        window->redraw_sequence = window->activation_sequence = 0;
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
        result = (LONG)window->handle;
create_done:
        if (e) kproc_user_copy_end(&identifier);
        return result;
    }
    if (a > 0x7fffffffULL) return EINVAL;
    for (link = &client->windows; *link && (*link)->handle != a;
         link = &(*link)->next) ;
    window = *link;
    if (!window) return EACCDN;
#ifdef CUIS_HOST_FIXTURE
    if (function == CUIS_WINDOW_IDENTIFY) return window->identifier;
#endif
    if (function == CUIS_FOCUS_QUERY) return focus_window == window ? 1 : 0;
    if (display_owner && !owns_display(client)) return EAGAIN;
#if CONF_WITH_CDIS_SURFACES
    if (window->overlay_tid) {
        if (window->overlay_tid != kthread_tid(ksched_exit_thread(run))) return EACCDN;
        if (function == CUIS_WINDOW_SHOW) {
            if (!owns_display(client) || !window->image || !cdis_console_ready()) return EACCDN;
            if (window->visible) return E_OK;
            flags = cuis_input_lock();
            window->znext = overlay_front;
            overlay_front = window;
            window->visible = TRUE;
            damage_overlay(window);
            cuis_input_unlock(flags);
            return E_OK;
        }
        if (function != CUIS_WINDOW_HIDE && function != CUIS_WINDOW_DESTROY) return EINVFN;
    }
#endif
    switch (function) {
    case CUIS_WINDOW_DESTROY:
        destroy_window(client,link);
        break;
#if CONF_WITH_AES_OPAQUE_MOVES
    case CUIS_WINDOW_MOVE_PREVIEW:
    {
        SCREEN_MODE_DESC mode;
        if (d > CUIS_MOVE_RELEASE || e || (d && (!valid_geometry(b,c,window->width,window->height) ||
            (QUAD)b + window->width + window->outset_right > 0x7fffffffLL ||
            (QUAD)c + window->height + window->outset_bottom > 0x7fffffffLL))) return EINVAL;
        flags = cuis_input_lock();
        if (d == CUIS_MOVE_DRAG && !move_preview) {
            screen_get_current_mode_desc(&mode);
            if (!can_repaint_move_preview(&mode)) {
                cuis_input_unlock(flags);
                return EACCDN;
            }
        }
        if (d && (!owns_display(client) || !window->visible || !window->image ||
            !cdis_console_ready() ||
            (d == CUIS_MOVE_DRAG && (pointer_capture != window || !pointer_control_drag ||
                (move_preview && (move_preview != window || move_preview_released)))) ||
            (d == CUIS_MOVE_RELEASE && (move_preview != window || move_preview_released)))) {
            cuis_input_unlock(flags);
            return EACCDN;
        }
        set_move_preview(window,(LONG)b,(LONG)c,(ULONG)d);
        cuis_input_unlock(flags);
        break;
    }
#endif
    case CUIS_WINDOW_CONFIGURE:
    {
#if CONF_WITH_CDIS_SURFACES
        LONG old_x, old_y;
#endif
        BOOL retained_move = FALSE;
        if (!valid_geometry(b, c, d, e) ||
            d + window->outset_right > 0x7fffffffULL || e + window->outset_bottom > 0x7fffffffULL ||
            (QUAD)b + (QUAD)d + window->outset_right > 0x7fffffffLL ||
            (QUAD)c + (QUAD)e + window->outset_bottom > 0x7fffffffLL) return EINVAL;
        flags = cuis_input_lock();
        if (window->x == (LONG)b && window->y == (LONG)c &&
            window->width == (LONG)d && window->height == (LONG)e) {
#if CONF_WITH_AES_OPAQUE_MOVES
            if (move_preview == window && move_preview_released)
                set_move_preview(window,0,0,CUIS_MOVE_CANCEL);
#endif
            cuis_input_unlock(flags);
            break;
        }
#if CONF_WITH_CDIS_SURFACES
        old_x = window->x;
        old_y = window->y;
        retained_move = window->visible && window->image && window->width == (LONG)d && window->height == (LONG)e;
#endif
        cancel_controls(window);
#if CONF_WITH_AES_OPAQUE_MOVES
        if (window->width != (LONG)d || window->height != (LONG)e)
            window->image_drawn = FALSE;
#endif
        window->x = (LONG)b; window->y = (LONG)c;
        window->width = (LONG)d; window->height = (LONG)e;
        route_pointer(0);
#if CONF_WITH_CDIS_SURFACES
        if (retained_move) damage_window_move(window,old_x,old_y);
#endif
        cuis_input_unlock(flags);
        if (window->visible && !retained_move) damage_windows();
        break;
    }
#ifdef CUIS_HOST_FIXTURE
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
        window->notices = 0;
        if (b && window->visible) raise_notice(window,CUIS_NOTICE_REDRAW);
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
#endif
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
LONG cuis_windows_reset(UQUAD handle, UQUAD head)
{
    CUIS_CLIENT *client;
    LONG result;
    UQUAD flags;
    if (handle > 0x7fffffffULL) return EINVAL;
    flags = cuis_input_lock();
    client = *find_owner(run);
    if (!client || client->handle != handle) { cuis_input_unlock(flags); return EACCDN; }
    if (head && (client->message_socket ? !unix_socket_mailbox_head(client->handle,head,PTOS_RECORD_BATCH_REQUEST) :
                 (head != client->stream_head_token || client->stream_read))) {
        cuis_input_unlock(flags);
        return EAGAIN;
    }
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
    client->pointer_hidden = client->pointer_hide_depth = 0;
    discard_surface_activity(client);
    clear_display_regions(client);
    display_tid = display_depth = 0; display_owner = NULL;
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
    if (handle == CUIS_REGION_BACKGROUND) window = client->background;
    else for (window = client->windows; window && window->handle != handle; window = window->next) ;
    if (!window || window->pending_regions != candidate) return EACCDN;
    if (commit && owns_display(client)) {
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

LONG cuis_region_info(UQUAD handle, UQUAD index, UQUAD output)
{
    KSCHED_CLEANUP_SCOPE cleanup = {0};
    CUIS_CLIENT *client;
    CUIS_WINDOW *window;
    CUIS_RECT *rects = NULL, rect;
    ULONG count = 0, session;
    LONG result;
    PD *owner = run;
    BOOL refresh = FALSE;
    if ((handle > 0x7fffffffULL && handle != CUIS_REGION_BACKGROUND) || index > 0xffffffffULL) return EINVAL;
    client = *find_owner(run);
    if (!client) return EACCDN;
    if (handle == CUIS_REGION_BACKGROUND) {
        SCREEN_MODE_DESC mode;
        if (!client->background) {
            client->background = kalloc(sizeof(*client->background));
            if (!client->background) return ENSMEM;
            memset(client->background,0,sizeof(*client->background));
        }
        window = client->background;
        screen_get_current_mode_desc(&mode);
        window->width = mode.width; window->height = mode.height;
        window->visible = TRUE;
    } else {
        for (window = client->windows; window && window->handle != handle; window = window->next) ;
        if (!window) return EACCDN;
    }
    session = client->handle;
    if (window->pending_regions) return EAGAIN;
    if (owns_display(client)) {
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
    ksched_cleanup_begin(&cleanup);
    if (!output || (output & 3) || output > 0x100000000ULL - sizeof(rect)) result = EIMBA;
    else result = kproc_copy_to_user_checked(output, &rect, sizeof(rect));
    if (refresh) {
        LONG refreshed = finish_region_refresh(owner, session, (ULONG)handle, rects, count, result == E_OK);
        if (!result) result = refreshed;
    }
    ksched_cleanup_end(&cleanup);
    return result ? result : 1;
}

static BOOL window_ready(const CUIS_WINDOW *window, ULONG events)
{
    return window && (((events & CUIS_EVENT_KEY) && focus_window == window && window->key_count) ||
        ((events & CUIS_EVENT_POINTER) && (window->pointer_count || window->pointer_overflow)) ||
        ((events & CUIS_EVENT_REDRAW) && window->redraw) ||
        ((events & CUIS_EVENT_CONTROL) && (window->control_overflow || (!mouse_owner && window->control_count))));
}


#if CONF_WITH_CUIS_OBSERVER_TEST
static ULONG observer_wait_leases;
ULONG cuis_observer_test_leases(void) { return observer_wait_leases; }
#endif

typedef struct cuis_session_wait {
    CUIS_CLIENT *client;
    ULONG events, minimum, start;
    UQUAD timer_deadline;
    BOOL redraw_display;
    CUIS_WINDOW *window;
    ULONG window_events;
    BOOL resumed_button;
    UQUAD resume_policy;
    CUIS_INPUT_WAIT *input;
    UQUAD operation;
    KPROC *owner;
    PROCESS_OBSERVER *observers[CUIS_PROCESS_WAIT_MAX];
    ULONG observer_count;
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
    x = pointer_x;
    y = pointer_y;
    buttons = pointer_buttons;
    modifiers = cuis_input_modifiers();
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
    fpoll_notify();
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
    if ((wait->events & CUIS_READY_TIMER) && fpoll_now() - wait->timer_deadline < (1ULL << 63))
        result |= CUIS_READY_TIMER;
    if (wait->window) {
        control = wait->window;
        if (window_ready(control,wait->window_events))
            result |= CUIS_READY_CONTROL;
        return result;
    }
    if (wait->events & CUIS_READY_INPUT) {
        sample_input(wait->client, wait->input, FALSE);
        result |= wait->input->ready;
        if ((wait->events & CUIS_READY_KEY) &&
            (keyboard_owner ? (keyboard_owner == wait->client && wait->client->key_count) :
             (window ? client_window(wait->client, window) && window->key_count :
              (windowless_focus ? windowless_focus : background_front ? background_front : surface_owner) == wait->client && wait->client->key_count)))
            result |= CUIS_READY_KEY;
    }
    if ((wait->events & CUIS_READY_STREAM) &&
        (wait->client->stream_bytes >= wait->minimum ||
         (wait->client->message_socket && unix_socket_mailbox_ready(wait->client->handle))))
        result |= CUIS_READY_STREAM;
    if ((wait->events & CUIS_READY_NOTICE) && notices_ready(wait->client)) result |= CUIS_READY_NOTICE;
    if (wait->events & CUIS_READY_CHILD) {
        ULONG i;
        if (process_receipt_ready(wait->client))
            result |= CUIS_READY_CHILD;
        for (i=0;i<wait->observer_count;i++)
            if (process_observer_ready(wait->observers[i])) { result |= CUIS_READY_CHILD; break; }
    }
    if ((wait->events & CUIS_READY_BATCH) && cohort_ready(wait->client) &&
        (!wait->input->tracking || result)) result |= CUIS_READY_BATCH;
    if ((wait->events & CUIS_READY_DISPLAY) &&
        ((!console_owner && ((display_owner == wait->client && display_tid == wait->client->poll_tid) ||
                            display_available(wait->client))) ||
         (wait->redraw_display && mouse_owner == wait->client && !display_unowned())) &&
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
    if (wait->window && (wait->window->retired || !wait->window->visible ||
        (wait->window_events == CUIS_EVENT_KEY && focus_window != wait->window))) return EACCDN;
    if (resume_adoption_invalid(wait)) return EAGAIN;
    if (!(wait->events & CUIS_READY_BUTTON)) return E_OK;
    if (client->history_exhausted || wait->input->history_read == BUTTON_HISTORY_GAP ||
        wait->input->history_read == BUTTON_HISTORY_EXHAUSTED ||
        (wait->input->history_first && !button_history_find(client,wait->input->history_first)))
        return ERANGE;
    return E_OK;
}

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
    if (wait->window) window_put(wait->window);
    if (client) client_put(client);
    if (wait->owner) kproc_release(wait->owner);
}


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
                                 ULONG *handles, ULONG observer_count,
                                 UQUAD *flags)
{
    CUIS_CLIENT *client = wait->client;
    ULONG i, j;
    LONG ready;

    wait->events=(ULONG)events; wait->minimum=(ULONG)minimum;
    wait->start=cuis_input_ticks();
    if (observer_count) {
        cuis_input_unlock(*flags);
        ready=E_OK;
        /* Validate the complete copied array before taking the first lease. */
        for (i=0;i<observer_count;i++) {
            if (!handles[i]) { ready=EINVAL; break; }
            for (j=0;j<i;j++) if (handles[j]==handles[i]) { ready=EINVAL; break; }
            if (ready) break;
        }
        if (!ready) for (i=0;i<(ULONG)observer_count;i++) {
            ready=proc_exec_retain_observer(wait->owner,handles[i],FALSE,
                                            &wait->observers[wait->observer_count]);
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
    if (poll_generation == ~0ULL) return ERANGE;
    return E_OK;
}

static void activate_session_wait(CUIS_SESSION_WAIT_STATE *wait)
{
    CUIS_CLIENT *client = wait->client;
    ULONG events = wait->events;

    wait->operation = client->wait_operation = ++poll_generation;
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
    UQUAD flags;

    /* THREAD teardown runs outside the scheduler leaf on the stopped
     * execution's behalf. Each operation is unpublished before final puts. */
    if (!tid) return;
    unix_socket_mailbox_thread_exit(tid);
    retire_process_receipts_for_thread(tid);
    flags = cuis_input_lock();
    if (display_owner && display_tid == tid) {
        release_display(display_owner);
        fpoll_notify();
    }
#if CONF_WITH_CDIS_SURFACES
    for (client = clients; client; client = client->next) discard_overlays(client,tid);
#endif
    if (surface_paint_tid == tid) discard_surface_paint();
    if (surface_work.tid == tid) {
        settle_surface_work(FALSE);
        fpoll_notify();
    }
    cuis_input_unlock(flags);
    for (;;) {
        for (client = clients; client && client->poll_tid != tid; client = client->next) {}
        if (!client) return;
        endpoint_abort(client,tid);
    }
}

static void endpoint_check_at(UQUAD *next_tick, LONG *level, UQUAD now, UQUAD tick)
{
    if (!(*level & FS_READY_RESAMPLE) || tick-now < *next_tick-now)
        *next_tick = tick;
    *level |= FS_READY_RESAMPLE;
}

static void endpoint_check_input(UQUAD *next_tick, LONG *level, ULONG start, ULONG duration)
{
    ULONG elapsed = cuis_input_ticks() - start;
    UQUAD now = fpoll_now();
    endpoint_check_at(next_tick,level,now,now + (elapsed < duration ? duration-elapsed : 0));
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
                    endpoint_check_at(next_tick,&result,fpoll_now(),wait->timer_deadline);
                if (wait->input->tracking)
                    endpoint_check_input(next_tick,&result,wait->input->start,wait->input->duration);
                else if (wait->events & CUIS_READY_SERVICE)
                    endpoint_check_input(next_tick,&result,wait->start,2);
            }
        }
    }
    cuis_input_unlock(flags);
    return result;
}

static LONG endpoint_commit(FILEPTR *file, VADDR output, UQUAD generation)
{
    CUIS_CLIENT *client = endpoint_client(file);
    CUIS_SESSION_WAIT_STATE *wait, *done = NULL;
    CUIS_POLL_RESULT record = {0};
    KPROC_USER_COPY copy = {0};
    UQUAD flags;
    LONG result, ready;

    result = kproc_user_copy_begin(&copy,output,sizeof(record),TRUE);
    if (result) return result;

    flags = cuis_input_lock();
    wait = client->poll_wait;
    if (client->retired || client->owner != run || ksched_cancellation_pending()) result = EACCDN;
    else if (!endpoint_binding_live(client,file)) result = EIHNDL;
    else if (generation && (!wait || wait->operation != generation)) result = EACCDN;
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
                record.x = pointer_x;
                record.y = pointer_y;
                record.buttons = pointer_buttons;
                record.modifiers = cuis_input_modifiers();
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

static long _cdecl endpoint_read(FILEPTR *file, char *buffer, long bytes)
{
    if (bytes < (long)sizeof(CUIS_POLL_RESULT)) return EINVAL;
    return endpoint_commit(file,(uintptr_t)buffer,0);
}

static LONG validate_endpoint_request(const CUIS_POLL_REQUEST *request, ULONG bytes)
{
    ULONG i;

    if (request->size != bytes || request->generation || request->initial_events || request->reserved ||
        (request->flags & ~(CUIS_POLL_ABSOLUTE_TIMER|CUIS_POLL_REDRAW_DISPLAY)) || request->timer_start > 0x7fffffffUL ||
        ((request->flags & CUIS_POLL_ABSOLUTE_TIMER) && !(request->events & CUIS_READY_TIMER)) ||
        (!(request->flags & CUIS_POLL_ABSOLUTE_TIMER) && request->timer_start) ||
        ((request->flags & CUIS_POLL_REDRAW_DISPLAY) && !(request->events & CUIS_READY_DISPLAY)) ||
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

static LONG endpoint_stream(FILEPTR *file, const CUIS_STREAM_REQUEST *request);

static long _cdecl endpoint_ioctl(FILEPTR *file, UWORD command, void *buffer, ULONG bytes)
{
    CUIS_CLIENT *client = endpoint_client(file);
    CUIS_SESSION_WAIT_STATE *wait = NULL;
    ULONG tid = kthread_tid(ksched_exit_thread(run));
    CUIS_POLL_REQUEST *request = buffer;
    const CUIS_POLL_REQUEST64 *extended = command == CUIS_FD_ARM64 ? buffer : NULL;
    UQUAD flags, binding = 0;
    UQUAD milliseconds, timer_clock;
    ULONG handles[CUIS_PROCESS_WAIT_MAX], i;
    LONG result = E_OK;

    if (!tid || client->retired || client->owner != run || ksched_cancellation_pending()) return EACCDN;
    if (!endpoint_binding_live(client,file)) return EIHNDL;
    if (command == CUIS_FD_STREAM && bytes == sizeof(CUIS_STREAM_REQUEST))
        return endpoint_stream(file,buffer);
    if (command == CUIS_FD_COMMIT && bytes == sizeof(CUIS_POLL_COMMIT)) {
        const CUIS_POLL_COMMIT *commit = buffer;
        if (!commit->generation || commit->output != (VADDR)commit->output) return EINVAL;
        return endpoint_commit(file,commit->output,commit->generation);
    }
    if (command == CUIS_FD_CLOCK && bytes == sizeof(ULONG)) {
        *(ULONG *)buffer = (ULONG)fpoll_now() & 0x7fffffffUL;
        return E_OK;
    }
    if (command == CUIS_FD_CLOCK64 && bytes == sizeof(UQUAD)) {
        *(UQUAD *)buffer = fpoll_now();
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
    if ((!extended && command != CUIS_FD_ARM) || bytes != (extended ? sizeof(*extended) : sizeof(*request)))
        return EINVAL;
    result = validate_endpoint_request(request,bytes);
    if (result) return result;
    if (extended && (request->milliseconds || request->timer_start || extended->milliseconds > INT64_MAX ||
        (!(request->flags & CUIS_POLL_ABSOLUTE_TIMER) && extended->timer_start))) return EINVAL;
    milliseconds = extended ? extended->milliseconds : request->milliseconds;
    timer_clock = fpoll_now();
    if (request->session && request->session != client->handle + 1) return EIHNDL;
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
        else result = prepare_session_wait(wait,request->minimum,request->events,
                                           handles,request->observer_count,&flags);
    }
    if (!result) {
        if (endpoint_binding_live(client,file))
            binding = process_files_binding_generation(run,client->poll_fd);
        if (!binding) result = EIHNDL;
    }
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
        wait->redraw_display = (request->flags & CUIS_POLL_REDRAW_DISPLAY) != 0;
        if (request->events & CUIS_READY_TIMER) {
            UQUAD duration = milliseconds ? milliseconds / 5 + (milliseconds % 5 != 0) + 1 : 0;
            if (request->flags & CUIS_POLL_ABSOLUTE_TIMER) {
                UQUAD elapsed = extended ? timer_clock - extended->timer_start :
                                           (timer_clock - request->timer_start) & 0x7fffffffUL;
                duration = elapsed < duration ? duration - elapsed : 0;
            }
            wait->timer_deadline = timer_clock + duration;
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
        request->binding = binding;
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

LONG cuis_input_interval(UQUAD session, UQUAD interval, UQUAD set, UQUAD c, UQUAD d, UQUAD e)
{
    CUIS_CLIENT *client;
    UQUAD flags;
    if (session > 0x7fffffffULL || set > 1 || (set && (!interval || interval > 5000)) || c || d || e)
        return EINVAL;
    flags = cuis_input_lock();
    client = *find_owner(run);
    if (!client || client->handle != session) {
        cuis_input_unlock(flags);
        return EACCDN;
    }
    if (set && input_interval != (ULONG)interval) {
        CUIS_CLIENT *peer;
        for (peer = clients; peer; peer = peer->next) button_history_policy(peer);
        input_interval = (ULONG)interval;
    }
    interval = input_interval;
    cuis_input_unlock(flags);
    return (LONG)interval;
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
    sx = pointer_x;
    sy = pointer_y;
    sb = pointer_buttons;
    sm = cuis_input_modifiers();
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

static void stream_head_state(const CUIS_CLIENT *client, ULONG length, CUIS_STREAM_STATE *state)
{
    state->head = client->stream_head_token;
    state->queued = client->stream_bytes;
    if (length) {
        const UWORD *senders = (const UWORD *)(client->stream_data + CUIS_STREAM_BYTES);
        UWORD origin = senders[client->stream_head];

        state->sender = (origin & STREAM_RECEIPT_START) ? client->aes_id : origin;
        if (origin == (STREAM_RECEIPT_START | (UWORD)length))
            state->flags |= CUIS_STREAM_OWN_RECEIPT;
        /* Prefix messages and partial overlaps are ordinary stream bytes. */
        if (cohort.owner && cohort.phase == BATCH_SEALED && client->cohort_id == cohort.token &&
            client->cohort_delivered && client->cohort_unread <= client->cohort_bytes &&
            client->cohort_unread >= length) {
            state->batch = cohort.token;
            state->batch_offset = client->cohort_bytes - client->cohort_unread;
        }
        if (client->cohort_result_token && client->cohort_result_unread <= client->cohort_result_bytes &&
            client->cohort_result_unread >= length) {
            state->batch = client->cohort_result_token;
            state->batch_offset = client->cohort_result_bytes - client->cohort_result_unread;
            state->flags |= CUIS_STREAM_BATCH_RESULT;
            if (cohort.owner == client && cohort.token == state->batch && cohort.phase == CUIS_BATCH_FINISHED)
                state->flags |= CUIS_STREAM_BATCH_COMPLETE;
        }
    }
}

static void stream_record_read(CUIS_CLIENT *client, const CUIS_STREAM_STATE *state, ULONG length)
{
    client->cohort_read_token = state->batch;
    client->cohort_read_result = (state->flags & CUIS_STREAM_BATCH_RESULT) != 0;
    client->cohort_read_offset = state->batch_offset;
    client->cohort_read_bytes = length;
}

static void stream_advance(CUIS_CLIENT *client, ULONG length)
{
    client->stream_head_token++;
    client->stream_head = (client->stream_head + length) % CUIS_STREAM_BYTES;
    client->stream_bytes -= length;
    client->cohort_result_unread = length >= client->cohort_result_unread ?
        0 : client->cohort_result_unread - length;
    if (client->cohort_id && client->cohort_delivered)
        client->cohort_unread = length >= client->cohort_unread ? 0 : client->cohort_unread - length;
}

static LONG endpoint_stream_status(CUIS_CLIENT *client, FILEPTR *file, const CUIS_STREAM_REQUEST *request)
{
    if (client->retired || client->owner != run || ksched_cancellation_pending()) return EACCDN;
    if (!endpoint_binding_live(client,file) || request->session != client->handle + 1) return EIHNDL;
    if (request->length && client->stream_read) return EACCDN;
    if ((request->expected_head && request->expected_head != client->stream_head_token) ||
        request->length > client->stream_bytes) return EAGAIN;
    if (request->length && !request->flags && client->stream_head_token == ~0ULL) return ERANGE;
    return E_OK;
}

static LONG endpoint_stream(FILEPTR *file, const CUIS_STREAM_REQUEST *request)
{
    CUIS_CLIENT *client = endpoint_client(file);
    CUIS_STREAM_STATE state = {0};
    KPROC_USER_COPY data = {0}, output = {0};
    ULONG length = request->length, first;
    UQUAD flags;
    LONG result;

    if (length > CUIS_STREAM_MAX || request->reserved || (request->flags & ~CUIS_STREAM_SNAPSHOT) ||
        (!length && (request->buffer || request->expected_head)) ||
        request->buffer != (VADDR)request->buffer || request->output != (VADDR)request->output)
        return EINVAL;
    if (length && (request->buffer <= request->output ?
        request->output - request->buffer < length :
        request->buffer - request->output < sizeof(state))) return EINVAL;
    flags = cuis_input_lock();
    result = endpoint_stream_status(client,file,request);
    cuis_input_unlock(flags);
    if (result) return result;

    result = kproc_user_copy_begin(&output,request->output,sizeof(state),TRUE);
    if (!result && length) result = kproc_user_copy_begin(&data,request->buffer,length,TRUE);
    if (!result) {
        flags = cuis_input_lock();
        result = endpoint_stream_status(client,file,request);
        if (!result) {
            stream_head_state(client,length,&state);
            first = CUIS_STREAM_BYTES - client->stream_head;
            if (first > length) first = length;
            /* Both leases are resident. Publish bytes and origin before
             * changing the head, under the same queue exclusion. */
            if ((first && !kproc_user_copy_range(&data,0,client->stream_data + client->stream_head,first)) ||
                (first < length && !kproc_user_copy_range(&data,first,client->stream_data,length - first)) ||
                !kproc_user_copy_write(&output,&state)) result = EIMBA;
            else {
                if (length && !request->flags) {
                    stream_record_read(client,&state,length);
                    stream_advance(client,length);
                }
                result = length;
            }
        }
        cuis_input_unlock(flags);
    }
    kproc_user_copy_end(&data);
    kproc_user_copy_end(&output);
    if (result > 0 && !request->flags) fpoll_notify();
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
    CUIS_STREAM_STATE state = {0};
    LONG source_info;
    BOOL write, copied;
    BOOL receipt_origin = function == CUIS_STREAM_READ && block == CUIS_STREAM_READ_ORIGIN;
    BOOL words = function == CUIS_STREAM_WRITE && (length & CUIS_STREAM_WORDS);
    UBYTE *storage;
    if (function != CUIS_STREAM_READ && function != CUIS_STREAM_WRITE) return EINVFN;
    if (words) length &= ~(UQUAD)CUIS_STREAM_WORDS;
    if (handle > 0x7fffffffULL || length > CUIS_STREAM_MAX ||
        (block > 1 && !receipt_origin) || (receipt_origin && !sender) ||
        (words && (length & 1))) return EINVAL;
    block = block == 1;
    if (function==CUIS_STREAM_WRITE && sender>0x80000000ULL) return EINVAL;
    flags=cuis_input_lock();
    client=function==CUIS_STREAM_WRITE ? (sender ? owned_client(sender-1) : *find_owner(run)) : owned_client(handle);
    if (!client || client->retired) { cuis_input_unlock(flags); return EACCDN; }
    if (client->explicit_client && block) { cuis_input_unlock(flags); return EINVFN; }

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
                stream_append(peer,operation->packet->data,(ULONG)length,(UWORD)operation->packet->sender_id,FALSE,words);
                operation->state = STREAM_COMMITTED;
                return stream_finish(&operation,flags,(LONG)length);
            }
            /* The exclusive reader owns the selected head. Appenders cannot
             * overwrite unread bytes; client retention owns the ring lifetime. */
            operation->head = client->stream_head; operation->state = STREAM_COPYING;
            if (client->stream_head_token == ~0ULL)
                return stream_finish(&operation,flags,ERANGE);
            stream_head_state(client,(ULONG)length,&state);
            source_info = receipt_origin ? (state.flags & CUIS_STREAM_OWN_RECEIPT) != 0 : (LONG)state.sender;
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
            state.flags = state.batch = state.batch_offset = 0;
            stream_head_state(client,(ULONG)length,&state);
            stream_record_read(client,&state,(ULONG)length);
            stream_advance(client,(ULONG)length);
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

/* libaes supplies the WORD payload for a retained window notice. The
 * provider acknowledges that exact notice only after queue publication. */
static CUIS_WINDOW *find_notice(CUIS_CLIENT *client, ULONG handle, ULONG kind, UQUAD sequence)
{
    CUIS_WINDOW *window;

    for (window = client->windows; window && window->handle != handle; window = window->next) ;
    return window && (window->notices & kind) && notice_sequence(window,kind) == sequence ? window : NULL;
}

static LONG peek_notice(CUIS_CLIENT *client, UQUAD address, UQUAD flags)
{
    CUIS_NOTICE_STATE state;
    CUIS_WINDOW *window;
    ULONG kind;
    LONG result;

    for (window = client->windows; window && !window->notices; window = window->next) ;
    if (!window) {
        cuis_input_unlock(flags);
        return 0;
    }
    kind = window->notices & CUIS_NOTICE_ACTIVATE ? CUIS_NOTICE_ACTIVATE : CUIS_NOTICE_REDRAW;
    state = (CUIS_NOTICE_STATE){ window->handle, window->identifier, notice_sequence(window,kind) };
    cuis_input_unlock(flags);
    if (!address || (address & 3) || address > 0x100000000ULL - sizeof(state)) return EIMBA;
    result = kproc_copy_to_user_checked(address,&state,sizeof(state));
    return result == E_OK ? (LONG)kind : result;
}

LONG cuis_notice_service(ULONG function, UQUAD session, UQUAD a, UQUAD b, UQUAD c, UQUAD d, UQUAD e)
{
    CUIS_CLIENT *client;
    CUIS_WINDOW *window;
    UBYTE data[32], *storage = NULL;
    BOOL need_storage, socket;
    BOOL words = function == CUIS_NOTICE_PUBLISH && (e & CUIS_STREAM_WORDS);
    LONG result;
    UQUAD flags;

    if (session > 0x7fffffffULL) return EINVAL;
    flags = cuis_input_lock();
    client = owned_client(session);
    if (!client) { cuis_input_unlock(flags); return EACCDN; }
    if (function == CUIS_NOTICE_PEEK && !(b || c || d || e))
        return peek_notice(client,a,flags);
    if (words) e &= ~(UQUAD)CUIS_STREAM_WORDS;
    if (function != CUIS_NOTICE_PUBLISH || a > 0x7fffffffULL ||
        (b != CUIS_NOTICE_REDRAW && b != CUIS_NOTICE_ACTIVATE) || !c || !e || e > sizeof(data) ||
        (words && (e & 1))) {
        cuis_input_unlock(flags);
        return EINVAL;
    }
    if (!find_notice(client,(ULONG)a,(ULONG)b,c)) { cuis_input_unlock(flags); return E_CHNG; }
    socket = client->message_socket && words && e == PTOS_AES_WORD_MESSAGE_SIZE;
    need_storage = !socket && client->stream_data == NULL;
    cuis_input_unlock(flags);

    result = kproc_copy_from_user_checked(data,d,(ULONG)e);
    if (result != E_OK) return result;
    if (socket) {
        result = prepare_message_socket((ULONG)session);
        if (result < 0) return result;
    }
    if (need_storage) {
        storage = kalloc(CUIS_STREAM_BYTES * (1 + sizeof(UWORD)));
        if (!storage) return ENSMEM;
    }
    flags = cuis_input_lock();
    client = owned_client(session);
    if (!client || ksched_cancellation_pending()) {
        result = EACCDN;
        goto publish_done;
    }
    window = find_notice(client,(ULONG)a,(ULONG)b,c);
    if (!window) { result = E_CHNG; goto publish_done; }
    if (socket) {
        WORD words_message[PTOS_AES_WORD_MESSAGE_SIZE / 2];
        UBYTE frame[PTOS_AES_HEADER_SIZE + PTOS_AES_WORD_MESSAGE_SIZE];
        memcpy(words_message,data,sizeof(words_message));
        ptos_aes_words_frame(frame,words_message);
        result = unix_socket_mailbox_publish(client->handle,client->aes_id,PTOS_RECORD_APPLICATION,frame,sizeof(frame));
        if (result < 0) goto publish_done;
    } else {
        if (CUIS_STREAM_BYTES - client->stream_bytes < e) { result = EAGAIN; goto publish_done; }
        if (!client->stream_data) {
            if (!storage) { result = EACCDN; goto publish_done; }
            client->stream_data = storage; storage = NULL;
        }
        stream_append(client,data,(ULONG)e,client->aes_id,FALSE,words);
    }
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
LONG cuis_window_info(UQUAD identifier, UQUAD output)
{
    CUIS_WINDOW_STATE state = {0};
    CUIS_CLIENT *client;
    CUIS_WINDOW *window = NULL, *scan, *above = NULL;
    UQUAD flags;

    if (!identifier || identifier > CUIS_WINDOW_LIMIT || !output || (output & 3) ||
        output > 0x100000000ULL - sizeof(state)) return EINVAL;
    flags = cuis_input_lock();
    if (!*find_owner(run)) { cuis_input_unlock(flags); return EACCDN; }
    for (client = clients; client && !window; client = client->next)
        for (scan = client->windows; scan; scan = scan->next)
            if (scan->identifier == identifier) { window = scan; break; }
    if (!window) { cuis_input_unlock(flags); return EACCDN; }
    state.owner = window->client->aes_id;
    state.visible = window->visible;
    if (window->visible) {
        for (scan = window_front; scan && scan != window; scan = scan->znext) above = scan;
        if (above) state.above = above->identifier;
        if (window->znext) state.below = window->znext->identifier;
    }
    cuis_input_unlock(flags);
    return kproc_copy_to_user_checked(output, &state, sizeof(state));
}

static BOOL console_launch_available(const CUIS_CLIENT *client)
{
    return !console_owner && !console_process.file.owned && (!display_owner || owns_display(client)) &&
        !mouse_owner && !keyboard_owner;
}

#include "cuis_process_receipt.c"
