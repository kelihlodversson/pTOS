/* GEM IDs and plain-window geometry are private to each application.
 * CUIS retains authoritative ownership, visibility and global stacking. */
#include "libaes.h"
#include "gemerror.h"
#include "intmath.h"
#include "transport.h"
#include "application.h"
#include "fnts.h"
#include "app_context.h"
#include "layout.h"
#include "gemframegeom.h"
#include "gemmovegeom.h"
#include "gemsizegeom.h"
#include "gemslidegeom.h"
#include "frames.h"
#include "resource_context.h"
#include "desktop.h"
#include "graphics.h"
#include "window_settings.h"
#include "string.h"

static __inline__ AES_WINDOW_STATE *window_state(AESGLOBAL *global)
{
    return &aes_app_context(global)->windows;
}

struct visible_region {
    struct visible_region *next;
    CUIS_RECT bounds;
};
static void discard_regions(struct visible_region **head)
{
    struct visible_region *item;
    while ((item = *head) != NULL) {
        *head = item->next;
        (void)aes_resource_discard(item);
    }
}

static void discard_backing(struct window_backing *backing)
{
    if (!backing->surface) return;
    aes_vdi_surface_unmap(backing->surface);
    if (backing->fd >= 0) aes_vdi_surface_close(backing->fd);
    backing->surface = NULL;
}

#if CONF_WITH_AES_OPAQUE_MOVES
static BOOL frame_fits_screen(const struct gem_window *window, const AES_APP_CONTEXT *app)
{
    /* The frame painter clips to the physical screen, including the shadow. */
    return window->current.g_x >= 0 && window->current.g_y >= 0 &&
           (LONG)window->current.g_x + window->current.g_w + 2 <= app->graphics.metrics.width &&
           (LONG)window->current.g_y + window->current.g_h + 2 <= app->graphics.metrics.height;
}

static void remember_full_redraw(AES_WINDOW_STATE *windows, unsigned int level, struct gem_window *window)
{
    windows->full_redraws[level].window = window;
    windows->full_redraws[level].native = window->native;
    windows->full_redraws[level].surface = window->backing.surface;
    windows->full_redraws[level].width = window->current.g_w;
    windows->full_redraws[level].height = window->current.g_h;
}

static void complete_full_redraw(AES_APP_CONTEXT *app, unsigned int level)
{
    AES_WINDOW_STATE *windows = &app->windows;
    struct gem_window *window = windows->full_redraws[level].window;
    windows->full_redraws[level].window = NULL;
    if (window && window->open && window->native == windows->full_redraws[level].native &&
        window->backing.surface == windows->full_redraws[level].surface &&
        window->current.g_w == windows->full_redraws[level].width &&
        window->current.g_h == windows->full_redraws[level].height &&
        frame_fits_screen(window,app) &&
        cuis_call6(CUIS_WINDOW_SURFACE,window->native,window->backing.fd,
                   window->backing.x,window->backing.y,CUIS_SURFACE_DRAWN,0) == E_OK)
        window->full_redraw_requested = FALSE;
}
#endif

static BOOL end_redraw(AES_APP_CONTEXT *app, unsigned int level)
{
    AES_WINDOW_STATE *windows = &app->windows;
    LONG token = windows->redraw_tokens[level];
    if (!token) return TRUE;
    /* The outer classic selection outlives END_UPDATE and an empty
     * WF_NEXTXYWH. Nested scopes still pop back to their previous target. */
    if (token != __atomic_load_n(&windows->classic_target,__ATOMIC_ACQUIRE) &&
        vdi_context_end(app->graphics.render_context,token) != E_OK) return FALSE;
    windows->redraw_tokens[level] = 0;
    windows->redraw_scopes--;
#if CONF_WITH_AES_OPAQUE_MOVES
    complete_full_redraw(app,level);
#endif
    return TRUE;
}

static BOOL release_update(AES_APP_CONTEXT *app, LONG session)
{
    AES_WINDOW_STATE *windows = &app->windows;
    if (!windows->update_depth || windows->redraw_owner_tid != aes_redraw_tid() ||
        !end_redraw(app,windows->update_depth-1)) return FALSE;
    if (!--windows->update_depth) windows->legacy_redraw = FALSE;
    return cuis_call6(CUIS_DISPLAY_LOCK,session,0,0,0,0,0) == E_OK;
}

static LONG acquire_update(AES_APP_CONTEXT *app, LONG session, ULONG mode)
{
    LONG result = cuis_call6(CUIS_DISPLAY_LOCK,session,1,mode,0,0,0);
    if (result != E_OK) return result;
    aes_claim_redraws(app);
    if (app->windows.update_depth == GEM_UPDATE_LIMIT) {
        (void)cuis_call6(CUIS_DISPLAY_LOCK,session,0,0,0,0,0);
        return ENSMEM;
    }
    app->windows.update_depth++;
    return E_OK;
}

BOOL aes_end_legacy_redraw(AESGLOBAL *global)
{
    AES_APP_CONTEXT *app = aes_app_context(global);
    AES_WINDOW_STATE *windows = &app->windows;
    if (!windows->legacy_redraw || windows->update_depth != 1 ||
        windows->redraw_scopes > (unsigned int)(windows->redraw_tokens[0] != 0) ||
        windows->redraw_owner_tid != aes_redraw_tid()) return TRUE;
    return release_update(app,aes_application_session(global));
}

static BOOL owns_redraw_scope(const AES_WINDOW_STATE *windows)
{
    return windows->redraw_owner_tid == aes_redraw_tid() &&
        (windows->update_depth || windows->frame_overlays || windows->redraw_scopes);
}

/* Denied redraws must be deliverable even while another thread holds the
 * display. VDI only pops the caller's top token. If ownership transferred
 * during the pop, leave the new owner's selection intact. */
static BOOL drop_classic_target(AES_APP_CONTEXT *app)
{
    LONG token = __atomic_load_n(&app->windows.classic_target,__ATOMIC_ACQUIRE);
    if (!token) return TRUE;
    if (vdi_context_end(app->graphics.render_context,token) != E_OK) return FALSE;
    __atomic_compare_exchange_n(&app->windows.classic_target,&token,0,FALSE,
                                __ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE);
    return TRUE;
}

static LONG bind_target(AES_APP_CONTEXT *app, VDI_SURFACE *surface, WORD x, WORD y,
                         const GRECT *rect)
{
    LONG right = min((LONG)rect->g_x + rect->g_w,(LONG)32768);
    LONG bottom = min((LONG)rect->g_y + rect->g_h,(LONG)32768);
    WORD clip[4] = { rect->g_x, rect->g_y, right-1, bottom-1 };
    return vdi_context_begin(app->graphics.render_context,surface,x,y,clip);
}

static LONG begin_redraw(AES_APP_CONTEXT *app, VDI_SURFACE *surface, WORD x, WORD y,
                         const GRECT *rect)
{
    LONG token = bind_target(app,surface,x,y,rect);
    if (token > 0) app->windows.redraw_scopes++;
    return token;
}

static BOOL select_redraw(AESGLOBAL *global, VDI_SURFACE *surface, WORD x, WORD y, const GRECT *rect)
{
    AES_APP_CONTEXT *app = aes_app_context(global);
    AES_WINDOW_STATE *windows = &app->windows;
    unsigned int level;
    ULONG dialogs = windows->frame_dialogs;
    BOOL retain;
    LONG token;

    if (!app->graphics.surface_handle || !windows->update_depth ||
        windows->redraw_owner_tid != aes_redraw_tid()) return TRUE;
    if (dialogs && dialogs <= GEM_UPDATE_LIMIT && windows->dialogs[dialogs-1].layer.token &&
        windows->update_depth <= windows->dialogs[dialogs-1].update_depth) return TRUE;
    level = windows->update_depth-1;
    if (!end_redraw(app,level)) return FALSE;
    if (!surface || !rect->g_w || !rect->g_h) return aes_end_legacy_redraw(global);

    /* Bind under the display grant, but retain the outer classic selection
     * so a client can blit after the grant is released. */
    retain = global->ap_4resv == CLASSIC_CONTEXT_TAG && !level &&
             !windows->redraw_scopes && !dialogs && !windows->frame_overlays;
    if (retain && !drop_classic_target(app)) return FALSE;
    token = bind_target(app,surface,x,y,rect);
    if (token <= 0) {
        (void)aes_end_legacy_redraw(global);
        return FALSE;
    }
    if (retain) __atomic_store_n(&windows->classic_target,token,__ATOMIC_RELEASE);
    windows->redraw_scopes++;
    windows->redraw_tokens[level] = token;
    return TRUE;
}

#define ARROW_GADGETS (UPARROW|DNARROW|LFARROW|RTARROW)
#define CONTROL_GADGETS (CLOSER|FULLER|MOVER|SIZER|ARROW_GADGETS|VSLIDE|HSLIDE)
#define FRAME_GADGETS (NAME|INFO|CONTROL_GADGETS)
static BOOL thumb_control(WORD object) { return object == W_HELEV || object == W_VELEV; }
static BOOL drag_control(WORD object) { return object == W_NAME || object == W_SIZER || thumb_control(object); }
static BOOL repeat_control(WORD object) { return wm_arrow_action(object) >= 0 || object == W_VSLIDE || object == W_HSLIDE; }
BOOL aes_controls_listening(AESGLOBAL *global)
{
    AES_WINDOW_STATE *retained = window_state(global);
    short i;
    if (retained->frame_overlays || retained->control_display_blocked || retained->control_pipe_blocked) return FALSE;
    for (i = 0; i < GEM_WINDOW_LIMIT; i++)
        if (retained->entries[i].id) return TRUE;
    return FALSE;
}
BOOL aes_controls_repeating(AESGLOBAL *global)
{
    AES_WINDOW_STATE *retained = window_state(global);
    short i;
    if (!aes_controls_listening(global)) return FALSE;
    for (i = 0; i < GEM_WINDOW_LIMIT; i++)
        if (retained->entries[i].id && retained->entries[i].open && repeat_control(retained->entries[i].control)) return TRUE;
    return FALSE;
}
BOOL aes_frames_suspended(AESGLOBAL *global)
{
    AES_WINDOW_STATE *retained = window_state(global);
    return retained->frame_overlays != 0;
}
BOOL aes_windows_pending(AESGLOBAL *global)
{
    AES_WINDOW_STATE *retained = window_state(global);
    return retained->frame_notice_blocked || retained->control_pipe_blocked;
}
BOOL aes_frames_wait_display(AESGLOBAL *global)
{
    AES_WINDOW_STATE *retained = window_state(global);
    return (retained->frame_display_blocked || retained->control_display_blocked) && !retained->frame_overlays;
}
BOOL aes_frames_suspend(AESGLOBAL *global)
{
    AES_WINDOW_STATE *retained = window_state(global);
    if (retained->frame_overlays == 0xffffffffUL) return FALSE;
    retained->frame_overlays++; return TRUE;
}
void aes_frames_resume(AESGLOBAL *global)
{
    AES_WINDOW_STATE *retained = window_state(global);
    if (retained->frame_overlays) retained->frame_overlays--;
}
BOOL aes_frames_dialog(BOOL begin, AESGLOBAL *global)
{
    AES_WINDOW_STATE *retained = window_state(global);
    if (begin) {
        if (!aes_frames_suspend(global)) return FALSE;
        retained->frame_dialogs++;
    } else if (retained->frame_dialogs) { retained->frame_dialogs--; aes_frames_resume(global); }
    return TRUE;
}
BOOL aes_frames_registered(AESGLOBAL *global)
{
    AES_WINDOW_STATE *retained = window_state(global);
    short i;
    if (aes_desktop_registered(global)) return TRUE;
    for (i = 0; i < GEM_WINDOW_LIMIT; i++)
        if (retained->entries[i].id && retained->entries[i].open &&
            (retained->entries[i].kind & FRAME_GADGETS)) return TRUE;
    return FALSE;
}
BOOL aes_frames_listening(AESGLOBAL *global)
{
    AES_WINDOW_STATE *retained = window_state(global);
    return !retained->frame_notice_blocked && !retained->frame_overlays && aes_frames_registered(global);
}

void aes_windows_reset(AESGLOBAL *global)
{
    AES_APP_CONTEXT *app = aes_app_context(global);
    AES_WINDOW_STATE *retained = &app->windows;
    short i;
    aes_discard_redraws(app);
    aes_fnts_reset_windows(global);
    for (i = 0; i < GEM_WINDOW_LIMIT; i++) {
        discard_regions(&retained->entries[i].regions);
        discard_backing(&retained->entries[i].backing);
        retained->entries[i].id = 0;
    }
    retained->frame_notice_blocked = retained->frame_display_blocked = FALSE;
    retained->control_display_blocked = retained->control_pipe_blocked = FALSE;
}

static struct gem_window *lookup(short id, AESGLOBAL *global)
{
    short i;
    if (id <= 0 || aes_application_session(global) < 0) return NULL;
    for (i = 0; i < GEM_WINDOW_LIMIT; i++)
        if (window_state(global)->entries[i].id == id) return &window_state(global)->entries[i];
    return NULL;
}

static BOOL window_work(const struct gem_window *window, GRECT *work, AESGLOBAL *global)
{
    return mt_wind_calc(WC_WORK,window->kind,window->current.g_x,window->current.g_y,
                        window->current.g_w,window->current.g_h,
                        &work->g_x,&work->g_y,&work->g_w,&work->g_h,global);
}

static BOOL clip_to_work(const CUIS_RECT *region, const GRECT *work, GRECT *out)
{
    LONG left = max(region->x,work->g_x), top = max(region->y,work->g_y);
    LONG right = min(region->x + region->width,(LONG)work->g_x + work->g_w);
    LONG bottom = min(region->y + region->height,(LONG)work->g_y + work->g_h);
    right = min(right,(LONG)32768); bottom = min(bottom,(LONG)32768);
    if (right <= left || bottom <= top) return FALSE;
    *out = (GRECT){left,top,right-left,bottom-top};
    return TRUE;
}

static void select_message_redraw(const struct gem_window *window, const CUIS_RECT *damage,
                                  AESGLOBAL *global)
{
    GRECT work, clip;

    if (window && window->open && window->backing.surface &&
        window_work(window,&work,global) && clip_to_work(damage,&work,&clip) &&
        select_redraw(global,window->backing.surface,window->current.g_x+window->backing.x,
                      window->current.g_y+window->backing.y,&clip))
        return;
    (void)drop_classic_target(aes_app_context(global));
    (void)aes_end_legacy_redraw(global);
}

#if !defined(__m68k__)
BOOL aes_classic_draw_begin(AESGLOBAL *global, const GRECT *clip, WORD x, WORD y, AES_WINDOW_SCOPE *scope)
{
    AES_APP_CONTEXT *app = aes_app_context(global);
    LONG session = aes_application_session(global), token;
    struct gem_window *window = NULL, *candidate;
    GRECT work, visible;
    CUIS_RECT damage;
    unsigned int i;

    if (session < 0 || app->windows.redraw_scopes ||
        acquire_update(app,session,TRUE) != E_OK) return FALSE;
    /* A point at a single work origin identifies its backing
     * even if another window owned by the application covers that point. */
    for (i = 0; i < GEM_WINDOW_LIMIT; i++) {
        candidate = app->windows.entries+i;
        if (!candidate->id || !candidate->open || !candidate->backing.surface ||
            !window_work(candidate,&work,global) ||
            work.g_x != x || work.g_y != y) continue;
        if (window) {
            window = NULL;
            break;
        }
        window = candidate;
    }
    if (!window) window = lookup(mt_wind_find(x,y,global),global);
    damage = (CUIS_RECT){clip->g_x,clip->g_y,clip->g_w,clip->g_h};
    if (!window || !window->open || !window->backing.surface ||
        !window_work(window,&work,global) || !clip_to_work(&damage,&work,&visible))
        goto failed;
    token = begin_redraw(app,window->backing.surface,window->current.g_x+window->backing.x,
                         window->current.g_y+window->backing.y,&visible);
    if (token <= 0) goto failed;
    *scope = (AES_WINDOW_SCOPE){token,app->windows.update_depth};
    return TRUE;
failed:
    (void)release_update(app,session);
    return FALSE;
}
#endif

#if CONF_WITH_AES_OPAQUE_MOVES
void aes_note_window_redraw(const WORD message[8], AESGLOBAL *global)
{
    struct gem_window *window;
    GRECT work;

    if (message[0] != WM_REDRAW) return;
    window = lookup(message[3],global);
    if (!window || !window->open) return;
    window->full_redraw_requested = window_work(window,&work,global) &&
        work.g_w > 0 && work.g_h > 0 && message[4] <= work.g_x && message[5] <= work.g_y &&
        (LONG)message[4] + message[6] >= (LONG)work.g_x + work.g_w &&
        (LONG)message[5] + message[7] >= (LONG)work.g_y + work.g_h;
}
#endif

static BOOL begin_message_redraw(const WORD message[8], AESGLOBAL *global, LONG expected_native)
{
    AES_APP_CONTEXT *app = aes_app_context(global);
    struct gem_window *window;
    CUIS_RECT damage;
    LONG session, native, result;

    if (message[0] != WM_REDRAW || message[6] <= 0 || message[7] <= 0)
        return TRUE;
    window = lookup(message[3],global);
    if (!window || !window->open) return TRUE;
    native = window->native;
    if (expected_native >= 0 && native != expected_native) return TRUE;
#if CONF_WITH_AES_OPAQUE_MOVES
    aes_note_window_redraw(message,global);
#endif
    if (!app->graphics.surface_handle || owns_redraw_scope(&app->windows)) return TRUE;
    session = aes_application_session(global);
    result = acquire_update(app,session,CUIS_DISPLAY_TRY_REDRAW);
    /* Leave extended messages intact so appl_read_16() can consume their payload. */
    if (result == EAGAIN && message[2] <= 0) {
        /* Drain this packet now. A grant holder may need several packets
         * removed before its write can finish and it can release the display. */
        __atomic_store_n(&window->pending_redraw,(ULONG)native+1,__ATOMIC_RELAXED);
        return FALSE;
    }
    /* A mouse owner must receive the message without an implicit grant
     * when waiting would invert the display/mouse lock order. */
    if (result != E_OK) {
        (void)drop_classic_target(app);
        return TRUE;
    }
    app->windows.legacy_redraw = TRUE;
    window = lookup(message[3],global);
    damage = (CUIS_RECT){message[4],message[5],message[6],message[7]};
    select_message_redraw(window && window->native == native ? window : NULL,&damage,global);
    if (message[2] > 0 && app->windows.legacy_redraw)
        app->redraw_payload_native = native;
    return TRUE;
}

BOOL aes_begin_message_redraw(const WORD message[8], AESGLOBAL *global)
{
    if (message[0] == WM_ARROWED || message[0] == WM_HSLID || message[0] == WM_VSLID) {
        AES_APP_CONTEXT *app = aes_app_context(global);
        struct gem_window *window;
        GRECT work;
        /* Scroll messages carry an action or slider value, not damage. */
        LONG session;
        if (global->ap_4resv != CLASSIC_CONTEXT_TAG || !app->graphics.surface_handle ||
            owns_redraw_scope(&app->windows)) return TRUE;
        session = aes_application_session(global);
        if (acquire_update(app,session,CUIS_DISPLAY_TRY_REDRAW) != E_OK) {
            (void)drop_classic_target(app);
            return TRUE;
        }
        window = lookup(message[3],global);
        if (window && window->open && window->backing.surface && window_work(window,&work,global) &&
            work.g_w > 0 && work.g_h > 0)
            (void)select_redraw(global,window->backing.surface,window->current.g_x+window->backing.x,
                                window->current.g_y+window->backing.y,&work);
        else
            (void)drop_classic_target(app);
        (void)release_update(app,session);
        return TRUE;
    }
    return begin_message_redraw(message,global,-1);
}

void aes_resume_message_redraw(AESGLOBAL *global)
{
    AES_APP_CONTEXT *app = aes_app_context(global);

    (void)begin_message_redraw(app->redraw_payload_header,global,app->redraw_payload_native);
}

static struct gem_window *pending_redraw(AESGLOBAL *global)
{
    AES_APP_CONTEXT *app = aes_app_context(global);
    int i;
    if (!app->prg_message_redraw) return NULL;
    for (i = 0; i < GEM_WINDOW_LIMIT; i++) {
        struct gem_window *window = &app->windows.entries[i];
        ULONG pending = __atomic_load_n(&window->pending_redraw,__ATOMIC_RELAXED);
        if (pending && window->id && window->open && (ULONG)window->native+1 == pending) return window;
    }
    return NULL;
}

BOOL aes_message_redraw_pending(AESGLOBAL *global)
{
    return pending_redraw(global) != NULL;
}

BOOL aes_retry_message_redraw(WORD message[8], AESGLOBAL *global, BOOL bind)
{
    AES_APP_CONTEXT *app = aes_app_context(global);
    LONG session = aes_application_session(global);
    BOOL scoped = owns_redraw_scope(&app->windows), acquired = FALSE;
    LONG result;
    struct gem_window *window;
    GRECT work;
    CUIS_RECT damage;
    WORD redraw[8] = {WM_REDRAW};
    if (!pending_redraw(global)) return FALSE;
    if (bind && !scoped) {
        result = acquire_update(app,session,CUIS_DISPLAY_TRY_REDRAW);
        if (result != E_OK && result != EACCDN) return FALSE;
        /* The caller may have obtained mouse control since deferring the
         * redraw. Deliver it unbound rather than wait behind its dependent. */
        acquired = result == E_OK;
        if (acquired) app->windows.legacy_redraw = TRUE;
    }
    while ((window = pending_redraw(global)) != NULL) {
        __atomic_store_n(&window->pending_redraw,0,__ATOMIC_RELAXED);
        /* Coalesce blocked messages into one redraw of the current work area. */
        if (!window_work(window,&work,global) || work.g_w <= 0 || work.g_h <= 0) continue;
        redraw[3] = window->id;
        redraw[4] = work.g_x; redraw[5] = work.g_y;
        redraw[6] = work.g_w; redraw[7] = work.g_h;
        memcpy(message,redraw,sizeof(redraw));
#if CONF_WITH_AES_OPAQUE_MOVES
        aes_note_window_redraw(redraw,global);
#endif
        if (acquired) {
            damage = (CUIS_RECT){work.g_x,work.g_y,work.g_w,work.g_h};
            select_message_redraw(window,&damage,global);
        } else if (!scoped) {
            (void)drop_classic_target(app);
        }
        return TRUE;
    }
    if (acquired) (void)aes_end_legacy_redraw(global);
    return FALSE;
}

static void output(const GRECT *r, short *x, short *y, short *w, short *h)
{
    if (x) *x = r->g_x;
    if (y) *y = r->g_y;
    if (w) *w = r->g_w;
    if (h) *h = r->g_h;
}

short mt_wind_find(short x, short y, AESGLOBAL *global)
{
    LONG identifier;
    if (aes_application_session(global) < 0) return -1;
    identifier = cuis_call6(CUIS_WINDOW_AT, (QUAD)x, (QUAD)y, 0, 0, 0, 0);
    return identifier >= 0 && identifier <= 32767 ? (short)identifier : -1;
}


short mt_wind_calc(short type, short kind, short x, short y, short w, short h,
                   short *ox, short *oy, short *ow, short *oh, AESGLOBAL *global)
{
    GRECT r;
    WM_FRAME_INSETS insets;
    WORD wbox = 1, hbox = 1, screen_width = 640, screen_height = 400;
    LONG nx, ny, nw, nh, sign;
    if (type != WC_BORDER && type != WC_WORK) return 0;
    kind &= FRAME_GADGETS;
    if (kind && !aes_frame_metrics(&wbox,&hbox,&screen_width,&screen_height,global)) return 0;
    if (!wm_frame_insets((UWORD)kind,wbox,hbox,TRUE,screen_width,screen_height,&insets)) return 0;
    sign = type == WC_WORK ? 1 : -1;
    nx = x + sign*insets.left; ny = y + sign*insets.top;
    nw = w - sign*(insets.left+insets.right);
    nh = h - sign*(insets.top+insets.bottom);
    /* Preserve negative work extents for small borders, but never wrap. */
    if (nx < -32768 || nx > 32767 || ny < -32768 || ny > 32767 ||
        nw < -32768 || nw > 32767 || nh < -32768 || nh > 32767) return 0;
    r.g_x = nx; r.g_y = ny; r.g_w = nw; r.g_h = nh;
    output(&r, ox, oy, ow, oh);
    return 1;
}


static BOOL prepare_window(struct gem_window *window, const GRECT *border, WM_FRAME_STATE *state, AESGLOBAL *global)
{
    if (!aes_frame_prepare(state,window->kind & FRAME_GADGETS,border,window->name,window->info,global)) return FALSE;
    state->hslide = window->hslide; state->vslide = window->vslide;
    state->hslsiz = window->hslsiz; state->vslsiz = window->vslsiz;
    {
        LONG focus = cuis_call6(CUIS_FOCUS_QUERY,window->native,0,0,0,0,0);
        if (focus < 0) return FALSE;
        state->colours = focus ? window->top_colours : window->bottom_colours;
    }
    return TRUE;
}
static BOOL paint_frame(const struct gem_window *window, const WM_FRAME_STATE *state, AESGLOBAL *global)
{
    const struct window_backing *backing = &window->backing;
    GRECT viewport = {window->current.g_x + backing->x, window->current.g_y + backing->y,
                      backing->width, backing->height};
#if CONF_WITH_AES_OPAQUE_MOVES
    if (!frame_fits_screen(window,aes_app_context(global)))
        (void)cuis_call6(CUIS_WINDOW_SURFACE,window->native,backing->fd,
                         backing->x,backing->y,CUIS_SURFACE_PARTIAL,0);
#endif
    return aes_frame_paint_surface(window->native,state,window->control,window->control_selected,
                                  global,backing->surface,&viewport);
}

static BOOL paint_window(struct gem_window *window, AESGLOBAL *global)
{
    WM_FRAME_STATE state;
    if (!(window->kind & FRAME_GADGETS) || !window->open || !window->backing.surface) return TRUE;
    return prepare_window(window,&window->current,&state,global) && paint_frame(window,&state,global);
}

static short local_wind_create(short kind, short x, short y, short w, short h, AESGLOBAL *global)
{
    AES_WINDOW_STATE *retained;
    struct gem_window *window;
    short i;
    LONG native, identifier;
    WORD wbox = 1, hbox = 1, width = 640, height = 400;
    WM_FRAME_INSETS insets;
    CUIS_WINDOW_FRAME frame = {0};
    AES_WINDOW_COLOURS colours;
    UWORD gadgets = kind & FRAME_GADGETS;
    if (aes_application_session(global) < 0) return -1;
    retained = window_state(global);
    for (i = 0; i < GEM_WINDOW_LIMIT && retained->entries[i].id; i++) ;
    if (i == GEM_WINDOW_LIMIT) return -1;
    if ((gadgets && !aes_frame_metrics(&wbox,&hbox,&width,&height,global)) ||
        !wm_frame_insets(gadgets,wbox,hbox,TRUE,width,height,&insets)) return -1;
    if (aes_window_defaults_load(&colours) != E_OK) return -1;
    for (i = 0; i < GEM_WINDOW_LIMIT && retained->entries[i].id; i++) ;
    /* GEM starts closed with zero current/previous geometry. CUIS requires
     * positive extents even for hidden metadata, so use an invisible placeholder. */
    frame.outset_right = frame.outset_bottom = 2;
    frame.content_left = insets.left; frame.content_top = insets.top;
    frame.content_right = insets.right; frame.content_bottom = insets.bottom;
    if (kind & SIZER) {
        frame.corner_width = wbox+2*ADJ3DSTD;
        frame.corner_height = hbox+2*ADJ3DSTD;
    }
    frame.flags = CUIS_WINDOW_ACTIVATE;
    native = cuis_call6(CUIS_WINDOW_CREATE, 0, 0, 1, 1, (uintptr_t)&frame, 0);
    if (native < 0) return -1;
    identifier = frame.identifier;
    if (identifier <= 0 || identifier > 32767) {
        (void)cuis_call6(CUIS_WINDOW_DESTROY, native, 0, 0, 0, 0, 0);
        return -1;
    }
    window = &retained->entries[i];
    memcpy(window->top_colours,colours.top,sizeof(colours.top));
    memcpy(window->bottom_colours,colours.bottom,sizeof(colours.bottom));
    window->native = native;
    /* Preserve the requested kind for WF_KIND, including unknown gadgets. */
    window->kind = kind; window->name = window->info = "";
    window->hslide = window->vslide = 0; window->hslsiz = window->vslsiz = -1;
    window->control_action = -1;
    window->control_message = 0;
    window->redraw_queued = FALSE;
    __atomic_store_n(&window->pending_redraw,0,__ATOMIC_RELAXED);
    window->open = FALSE;
    window->control = 0; window->control_selected = FALSE;
    discard_regions(&window->regions);
    window->current.g_x = window->current.g_y = 0;
    window->current.g_w = window->current.g_h = 0;
    window->previous = window->current;
    window->full.g_x = x; window->full.g_y = y;
    window->full.g_w = w; window->full.g_h = h;
    window->id = (short)identifier;
    return window->id;
}


static BOOL configure_native(const struct gem_window *window, const GRECT *border)
{
    return cuis_call6(CUIS_WINDOW_CONFIGURE,window->native,(QUAD)border->g_x,(QUAD)border->g_y,
                      border->g_w,border->g_h,0) == E_OK;
}

static BOOL bind_backing(const struct gem_window *window, const struct window_backing *backing)
{
    return cuis_call6(CUIS_WINDOW_SURFACE,window->native,
                      backing->surface ? (UQUAD)backing->fd : CUIS_SURFACE_DETACH,
                      backing->x,backing->y,0,0) == E_OK;
}

static WORD backing_offset(LONG origin, LONG extent, LONG display, LONG span, LONG old)
{
    LONG first = max(0,-origin);
    LONG end = min(extent,display-origin);
    if (span >= extent || end <= first) return 0;
    if (old <= first && old + span >= end && old + span <= extent) return old;
    return max(0,min(extent-span,first-(span-display)/2));
}

/* Intersect both backings with the old work area in window coordinates.
 * The old frame and shadow may now be inside the enlarged work area. */
static BOOL retained_work(const struct gem_window *window, const struct window_backing *next,
                          WORD keep[4], AESGLOBAL *global)
{
    const struct window_backing *old = &window->backing;
    GRECT work;
    LONG left, top, right, bottom;
    if (!mt_wind_calc(WC_WORK,window->kind,0,0,window->current.g_w,window->current.g_h,
                      &work.g_x,&work.g_y,&work.g_w,&work.g_h,global)) return FALSE;
    left = max(work.g_x,max(old->x,next->x));
    top = max(work.g_y,max(old->y,next->y));
    right = min((LONG)work.g_x+work.g_w,min((LONG)old->x+old->width,(LONG)next->x+next->width));
    bottom = min((LONG)work.g_y+work.g_h,min((LONG)old->y+old->height,(LONG)next->y+next->height));
    if (right > left && bottom > top) {
        keep[0] = left-next->x;
        keep[1] = top-next->y;
        keep[2] = right-next->x;
        keep[3] = bottom-next->y;
    }
    return TRUE;
}

static BOOL configure(struct gem_window *window, const GRECT *border, BOOL visible,
                       AESGLOBAL *global, struct window_backing *old_backing)
{
    WM_FRAME_STATE state;
    struct window_backing replacement = {0};
    struct window_backing *backing = &window->backing;
    AES_GRAPHICS_STATE *graphics = &aes_app_context(global)->graphics;
    if (border->g_w <= 0 || border->g_h <= 0 ||
        !mt_wind_calc(WC_WORK,0,border->g_x,border->g_y,border->g_w,border->g_h,NULL,NULL,NULL,NULL,NULL) ||
        ((window->kind & FRAME_GADGETS) && !prepare_window(window,border,&state,global))) return FALSE;
    if (visible && mt_graf_surface_handle(global)) {
        LONG width = min((LONG)border->g_w+2, min(32767,(LONG)graphics->metrics.width*2));
        LONG height = min((LONG)border->g_h+2, min(32767,(LONG)graphics->metrics.height*2));
        replacement.x = backing_offset(border->g_x,border->g_w+2,graphics->metrics.width,width,backing->x);
        replacement.y = backing_offset(border->g_y,border->g_h+2,graphics->metrics.height,height,backing->y);
        replacement.width = width;
        replacement.height = height;
        /* A capped viewport can stay the same size while the work area grows. */
        if (!backing->surface || border->g_w != window->current.g_w || border->g_h != window->current.g_h ||
            width != backing->width || height != backing->height ||
            replacement.x != backing->x || replacement.y != backing->y) {
            /* Opening raises the window. A hollow W_WORK uses the background
             * pen even when its unused fill colour is black (0x1101). */
            const WORD *colours = window->open && (window->kind & FRAME_GADGETS) ?
                                  state.colours : window->top_colours;
            WORD work = colours[W_WORK];
            WORD pen = (work & 0x70) ? work & 15 : WHITE;
            WORD keep[4] = {0};
            if (window->open && backing->surface &&
                !retained_work(window,&replacement,keep,global)) return FALSE;
            if (aes_vdi_surface_create(width,height,CDIS_XRGB8888_LE,&replacement.fd,&replacement.surface) != E_OK)
                return FALSE;
            vdi_surface_copy_overlap(replacement.surface,backing->surface,
                                     replacement.x-backing->x,replacement.y-backing->y);
            if (aes_vdi_prefill(graphics->surface_handle,graphics->render_context,
                                replacement.surface,width,height,pen,keep) != E_OK) {
                discard_backing(&replacement);
                return FALSE;
            }
        }
    }
    if (!configure_native(window,border)) { discard_backing(&replacement); return FALSE; }
#if CONF_WITH_AES_OPAQUE_MOVES
    if (replacement.surface || border->g_x != window->current.g_x || border->g_y != window->current.g_y ||
        border->g_w != window->current.g_w || border->g_h != window->current.g_h) {
        AES_WINDOW_STATE *windows = window_state(global);
        unsigned int level;
        window->full_redraw_requested = FALSE;
        for (level = 0; level < GEM_UPDATE_LIMIT; level++)
            if (windows->full_redraws[level].window == window)
                windows->full_redraws[level].window = NULL;
    }
#endif
    if (replacement.surface) {
        if (!bind_backing(window,&replacement)) {
            if (window->open) (void)configure_native(window,&window->current);
            discard_backing(&replacement);
            return FALSE;
        }
        *old_backing = window->backing;
        window->backing = replacement;
    }
    if (visible && window->open && (old_backing->surface || border->g_x != window->current.g_x ||
                                     border->g_y != window->current.g_y))
        vdi_context_revoke_surface(aes_app_context(global)->graphics.render_context,
                                   old_backing->surface ? old_backing->surface : window->backing.surface);
    return TRUE;
}
static short local_wind_open(short id, short x, short y, short w, short h, AESGLOBAL *global)
{
    struct gem_window *window = lookup(id, global);
    GRECT current, previous, border = {x,y,w,h};
    struct window_backing old_backing = {0};
    if (!window || window->open || !configure(window,&border,TRUE,global,&old_backing)) return 0;
    current = window->current; previous = window->previous;
    if (cuis_call6(CUIS_WINDOW_SHOW, window->native, 0, 0, 0, 0, 0) != E_OK) goto failed;
    window->current = border;
    window->previous = window->current;
    window->open = TRUE;
    discard_regions(&window->regions);
    if (!paint_window(window,global)) {
        if (cuis_call6(CUIS_WINDOW_HIDE,window->native,0,0,0,0,0) == E_OK) {
            window->open = FALSE;
            window->current = current; window->previous = previous;
        }
        goto failed;
    }
    discard_backing(&old_backing);
    aes_fnts_window_changed(aes_fnts_window(id,global),TRUE,FALSE);
    return 1;
failed:
    if (!window->open && window->backing.surface && bind_backing(window,&old_backing)) {
        discard_backing(&window->backing);
        window->backing = old_backing;
    } else discard_backing(&old_backing);
    return 0;
}

static short local_wind_close(short id, AESGLOBAL *global)
{
    struct gem_window *window = lookup(id, global);
    const struct window_backing detached = {0};
    FNT_DIALOG *selector = window ? aes_fnts_window(id,global) : NULL;
    if (!window || !window->open || aes_fnts_window_busy(selector) ||
        cuis_call6(CUIS_WINDOW_HIDE, window->native, 0, 0, 0, 0, 0) != E_OK) return 0;
    window->previous = window->current;
    window->current.g_x = window->current.g_y = 0;
    window->current.g_w = window->current.g_h = 0;
    window->open = FALSE;
    window->redraw_queued = FALSE;
    aes_fnts_window_changed(selector,FALSE,FALSE);
    window->control = 0; window->control_selected = FALSE;
    __atomic_store_n(&window->pending_redraw,0,__ATOMIC_RELAXED);
    discard_regions(&window->regions);
    vdi_context_revoke_surface(aes_app_context(global)->graphics.render_context,window->backing.surface);
    if (window->backing.surface && bind_backing(window,&detached)) discard_backing(&window->backing);
    return 1;
}

static short local_wind_delete(short id, AESGLOBAL *global)
{
    struct gem_window *window = lookup(id, global);
    FNT_DIALOG *selector = window ? aes_fnts_window(id,global) : NULL;
    /* Native destruction hides an open window and reclaims its input queues. */
    if (!window || aes_fnts_window_busy(selector) || cuis_call6(CUIS_WINDOW_DESTROY, window->native, 0, 0, 0, 0, 0) != E_OK) return 0;
    discard_regions(&window->regions);
    vdi_context_revoke_surface(aes_app_context(global)->graphics.render_context,window->backing.surface);
    discard_backing(&window->backing);
    aes_fnts_window_changed(selector,FALSE,TRUE);
    window->id = 0;
    return 1;
}


static short visible_work(struct gem_window *window, BOOL first, GRECT *out, AESGLOBAL *global)
{
    CUIS_RECT state;
    LONG result;
    ULONG index;
    GRECT work;
    struct visible_region *snapshot = NULL, **tail = &snapshot, *item;
    if (first) {
        /* Copy the complete CUIS snapshot before frame painting can replace it. */
        for (index = 0; ; index++) {
            result = cuis_call6(CUIS_REGION_INFO,window->native,index,(uintptr_t)&state,0,0,0);
            if (result < 0) { discard_regions(&snapshot); return 0; }
            if (!result) break;
            item = aes_temporary_alloc(sizeof(*item),global);
            if (!item) { discard_regions(&snapshot); return 0; }
            item->next = NULL;
            item->bounds = state;
            *tail = item; tail = &item->next;
        }
        discard_regions(&window->regions);
        window->regions = snapshot;
    }
    if (!window_work(window,&work,global)) return 0;
    for (;;) {
        item = window->regions;
        if (!item) {
            out->g_x = out->g_y = out->g_w = out->g_h = 0;
            return 1;
        }
        state = item->bounds;
        window->regions = item->next;
        (void)aes_resource_discard(item);
        if (clip_to_work(&state,&work,out)) return 1;
    }
}

static LONG publish_notice(struct gem_window *window, LONG session, LONG kind, UQUAD sequence,
                            short message[8], AESGLOBAL *global)
{
    AES_WINDOW_STATE *retained = window_state(global);
    WM_FRAME_STATE state;
    LONG result;
    BOOL frame = kind == CUIS_NOTICE_REDRAW && (window->kind & FRAME_GADGETS) &&
                 window->open && window->backing.surface;
    if (!frame) return cuis_call6(CUIS_NOTICE_PUBLISH,session,window->native,kind,sequence,
                                 (uintptr_t)message,sizeof(short)*8);
    result = cuis_call6(CUIS_DISPLAY_LOCK,session,1,0,0,0,0);
    if (result == EAGAIN) { retained->frame_display_blocked = TRUE; return result; }
    if (result != E_OK) return result;
    if (!prepare_window(window,&window->current,&state,global)) {
        result = EACCDN; goto done;
    }
    /* Acknowledge before painting. Focus/damage arriving during the draw
     * remains pending for the next pass instead of being cleared afterward. */
    result = cuis_call6(CUIS_NOTICE_PUBLISH,session,window->native,kind,sequence,
                        (uintptr_t)message,sizeof(short)*8);
    if ((result >= 0 || result == EAGAIN) && !paint_frame(window,&state,global)) {
        (void)cuis_call6(CUIS_DISPLAY_REDRAW,session,(QUAD)window->current.g_x,
                        (QUAD)window->current.g_y,window->current.g_w+2,window->current.g_h+2,0);
        if (result != EAGAIN) result = EACCDN;
    }
done:
    if (cuis_call6(CUIS_DISPLAY_LOCK,session,0,0,0,0,0) != E_OK) return EACCDN;
    return result;
}

/* Border input is serviced without grabbing the ordinary button history.
 * CUIS keeps capture and cancels stale topology/ownership; this private
 * watch-box state uses the native frame's objects and SELECTED appearance. */
static LONG flush_window_redraw(struct gem_window *window, LONG session, AESGLOBAL *global)
{
    GRECT work;
    WORD message[8] = {WM_REDRAW,global->ap_id,0,window->id};
    LONG result;
    if (!window->redraw_queued) return E_OK;
    if (!window_work(window,&work,global)) return EIMBA;
    message[4] = work.g_x; message[5] = work.g_y;
    message[6] = work.g_w; message[7] = work.g_h;
    result = aes_post_words(session,session,message,FALSE);
    if (result == EAGAIN) {
        window_state(global)->control_pipe_blocked = TRUE;
        return E_OK;
    }
    if (result != 16) return result < 0 ? result : EACCDN;
    window->redraw_queued = FALSE;
    return E_OK;
}

void aes_request_window_redraw(short id, AESGLOBAL *global)
{
    struct gem_window *window = lookup(id,global);
    LONG session = aes_application_session(global);
    if (!window || !window->open || session < 0) return;
    window->redraw_queued = TRUE;
    (void)flush_window_redraw(window,session,global);
}

static LONG flush_control(struct gem_window *window, LONG session, AESGLOBAL *global)
{
    AES_WINDOW_STATE *retained = window_state(global);
    WORD message[8] = { 0,0,0,0,0,0,0,0 };
    LONG result;
    if (!window->control_message) return E_OK;
    message[0] = window->control_message; message[3] = window->id;
    message[4] = window->control_rectangle.g_x; message[5] = window->control_rectangle.g_y;
    message[6] = window->control_rectangle.g_w; message[7] = window->control_rectangle.g_h;
    result = aes_post_words(session,session,message,FALSE);
    if (result == EAGAIN) { retained->control_pipe_blocked = TRUE; return E_OK; }
    if (result != 16) return result < 0 ? result : EACCDN;
    window->control_message = 0;
    return E_OK;
}
static LONG service_drag(struct gem_window *window, const WM_FRAME_STATE *state, LONG session, AESGLOBAL *global)
{
    BOOL sizing = window->control == W_SIZER;
    const struct window_backing *backing = &window->backing;
    BOOL backed = backing->surface && !backing->x && !backing->y &&
        backing->width >= (LONG)window->current.g_w + 2 &&
        backing->height >= (LONG)window->current.g_h + 2;
    window->control_selected = TRUE;
    if (paint_window(window,global) && (sizing ?
        aes_frame_size(window->native,state,window->drag_x,window->drag_y,&window->control_rectangle,global) :
        thumb_control(window->control) ? aes_frame_slide(window->native,state,window->control,
            window->drag_x,window->drag_y,&window->control_rectangle,global) :
        aes_frame_move(window->native,state,window->drag_x,window->drag_y,
                       &window->control_rectangle,global,backed)))
        window->control_message = sizing ? WM_SIZED : window->control == W_HELEV ? WM_HSLID :
            window->control == W_VELEV ? WM_VSLID : WM_MOVED;
    window->control = 0; window->control_selected = FALSE;
    (void)paint_window(window,global);
    return flush_control(window,session,global);
}
static LONG poll_drag(struct gem_window *window, LONG session, AESGLOBAL *global)
{
    LONG current[4], event[4], result;
    WORD wbox, hbox, width, height, n, value;
    GRECT outline;
    LAYOUT_METRICS metrics;
    BOOL sizing = window->control == W_SIZER;
    /* Finish already-released drags without an outline/input wait. Keep
     * held motion queued, so a later blocking tracker sees every position. */
    if (cuis_call6(CUIS_INPUT_STATE,session,(uintptr_t)&current[0],(uintptr_t)&current[1],
                   (uintptr_t)&current[2],(uintptr_t)&current[3],0) != E_OK || current[2]) return E_OK;
    if (!aes_frame_metrics(&wbox,&hbox,&width,&height,global) ||
        (sizing && !aes_layout_metrics(&metrics,global))) return E_OK;
    for (n = 0; n < 16; n++) {
        result = cuis_call6(CUIS_CONTROL_READ,window->native,(uintptr_t)&event[0],
            (uintptr_t)&event[1],(uintptr_t)&event[2],(uintptr_t)&event[3],0);
        if (!result) return E_OK;
        if (result < 0 || (event[2] & ~1L)) {
            window->control = 0;
            return result < 0 && result != ERANGE ? result : E_OK;
        }
        if (event[2] & 1) continue;
        if ((event[3] & 1) && thumb_control(window->control)) {
            if (wm_slider_position(&window->drag_slider,window->drag_x,window->drag_y,event[0],event[1],&value,&outline)) {
                window->control_rectangle.g_x = value;
                window->control_rectangle.g_y = window->control_rectangle.g_w = window->control_rectangle.g_h = 0;
                window->control_message = window->control == W_HELEV ? WM_HSLID : WM_VSLID;
            }
        } else if ((event[3] & 1) && (sizing ?
            wm_size_position(&window->current,window->kind,event[0],event[1],metrics.wchar,metrics.hchar,
                             wbox,hbox,width,height,&window->control_rectangle) :
            wm_move_position(&window->current,window->kind,window->drag_x,window->drag_y,event[0],event[1],width,height,wbox,hbox,
                             &window->control_rectangle)))
            window->control_message = sizing ? WM_SIZED : WM_MOVED;
        window->control = 0;
        return flush_control(window,session,global);
    }
    return E_OK;
}
static LONG arrow_message(struct gem_window *window, LONG session, AESGLOBAL *global)
{
    LONG now = aes_clock_ticks();
    if (now < 0) return now;
    window->arrow_tick = now;
    window->control_message = WM_ARROWED;
    window->control_rectangle.g_x = window->control_action;
    window->control_rectangle.g_y = window->control_rectangle.g_w = window->control_rectangle.g_h = 0;
    return flush_control(window,session,global);
}
static LONG service_controls(LONG session, AESGLOBAL *global, BOOL polling)
{
    AES_WINDOW_STATE *retained = window_state(global);
    short i, n, object;
    LONG result = E_OK, event[4];
    BOOL selected, completed;
    WM_FRAME_STATE state;
    struct gem_window *window;
    retained->control_display_blocked = retained->control_pipe_blocked = FALSE;
    for (i = 0; i < GEM_WINDOW_LIMIT; i++) {
        window = &retained->entries[i];
        if (!window->id) continue;
        result = flush_control(window,session,global);
        if (result < 0) return result;
        result = flush_window_redraw(window,session,global);
        if (result < 0) return result;
    }
    if (retained->control_pipe_blocked) return E_OK;
    if (!aes_controls_listening(global)) return E_OK;
    result = cuis_call6(CUIS_DISPLAY_LOCK,session,1,0,0,0,0);
    if (result == EAGAIN) { retained->control_display_blocked = TRUE; return E_OK; }
    if (result != E_OK) return result;
    for (i = 0; i < GEM_WINDOW_LIMIT; i++) {
        window = &retained->entries[i];
        if (!window->id) continue;
        /* A poll retains the captured press, without painting or waiting.
         * The next blocking service resumes from the original anchor. */
        if (drag_control(window->control)) {
            if (polling) {
                result = poll_drag(window,session,global);
                if (result < 0 || retained->control_pipe_blocked) goto done;
                continue;
            }
            if (prepare_window(window,&window->current,&state,global)) {
                result = service_drag(window,&state,session,global);
                if (result < 0 || retained->control_pipe_blocked) goto done;
            } else window->control = 0;
        }
        /* Bounded even under a continuously moving producer. */
        for (n = 0; n < 16; n++) {
            result = cuis_call6(CUIS_CONTROL_READ,window->native,(uintptr_t)&event[0],
                (uintptr_t)&event[1],(uintptr_t)&event[2],(uintptr_t)&event[3],0);
            if (!result) break;
            if (result == ERANGE) {
                selected = window->control_selected;
                window->control = 0; window->control_selected = FALSE;
                if (selected && window->open && (window->kind & CONTROL_GADGETS))
                    (void)paint_window(window,global);
                result = E_OK; continue;
            }
            if (result < 0) goto done;
            if (!window->open || !(window->kind & CONTROL_GADGETS)) continue;
            if (!prepare_window(window,&window->current,&state,global)) {
                window->control = 0; window->control_selected = FALSE; break;
            }
            if ((event[3] & 1) && (event[2] & 1) && !window->control) {
                window->control = aes_frame_control(&state,event[0],event[1]);
                window->control_action = wm_arrow_action(window->control);
                if (window->control == W_VSLIDE || window->control == W_HSLIDE) {
                    window->control_action = wm_slider_page(&state,window->control,event[0],event[1]);
                    if (window->control_action < 0) window->control = 0;
                }
                if (thumb_control(window->control) && !wm_slider_geometry(&state,window->control,&window->drag_slider))
                    window->control = 0;
            }
            if ((drag_control(window->control)) && event[2] == 1) {
                window->drag_x = event[0]; window->drag_y = event[1];
                if (polling) {
                    result = poll_drag(window,session,global);
                    if (result < 0 || retained->control_pipe_blocked) goto done;
                    break;
                }
                result = service_drag(window,&state,session,global);
                if (result < 0 || retained->control_pipe_blocked) goto done;
                continue;
            }
            if (repeat_control(window->control)) {
                /* Native arrows send on press and repeat until release,
                 * retaining the original action and selection outside the
                 * glyph. They do not use close/full watch-box semantics. */
                completed = event[2] == 1 && (event[3] & 1);
                selected = event[2] == 1 && wm_arrow_action(window->control) >= 0;
                if (window->control_selected != selected) {
                    window->control_selected = selected;
                    if (!paint_window(window,global)) {
                        window->control = 0; window->control_selected = FALSE;
                        continue;
                    }
                }
                if (completed) {
                    result = arrow_message(window,session,global);
                    if (result < 0 || retained->control_pipe_blocked) goto done;
                }
                if (event[2] != 1) window->control = 0;
                continue;
            }
            object = window->control && aes_frame_control_inside(&state,window->control,event[0],event[1]) ?
                window->control : 0;
            completed = window->control && !(event[2] & 1) && (event[3] & 1) && object == window->control;
            if (event[2] & ~1L) { window->control = 0; completed = FALSE; }
            selected = window->control && object == window->control && (event[2] & 1);
            if (completed) {
                window->control_message = window->control == W_CLOSER ? WM_CLOSED : WM_FULLED;
                window->control_rectangle = window->current;
            }
            if (!(event[2] & 1)) window->control = 0;
            if (window->control_selected != selected) {
                window->control_selected = selected;
                if (!paint_window(window,global)) {
                    window->control = 0; window->control_selected = FALSE;
                    if (!completed) continue;
                }
            }
            result = flush_control(window,session,global);
            if (result < 0 || retained->control_pipe_blocked) goto done;
        }
        /* Read cancellation/release before generating any repeat. Only
         * repeat after draining the bounded queue, at most once per native
         * two-tick dispatch interval, never in a tight loop or by waiting
         * with the display. */
        if (n < 16 && repeat_control(window->control)) {
            LONG now = aes_clock_ticks();
            if (now < 0) { result = now; goto done; }
            if ((((ULONG)now-(ULONG)window->arrow_tick) & 0x7fffffffUL) >= 2) {
                result = arrow_message(window,session,global);
                if (result < 0 || retained->control_pipe_blocked) goto done;
            }
        }
    }
    result = E_OK;
done:
    if (cuis_call6(CUIS_DISPLAY_LOCK,session,0,0,0,0,0) != E_OK) return EACCDN;
    return result;
}

static LONG window_messages(LONG session, AESGLOBAL *global, BOOL polling)
{
    AES_WINDOW_STATE *retained = window_state(global);
    CUIS_NOTICE_STATE notice;
    LONG kind, result;
    short message[8], i, j;
    struct gem_window *window;
    GRECT work;
    if (retained->frame_overlays) return E_OK;
    retained->frame_notice_blocked = retained->frame_display_blocked = FALSE;
    result = aes_desktop_dispatch(global);
    if (result == EAGAIN) { retained->frame_display_blocked = TRUE; return E_OK; }
    if (result < 0) return result;
    result = service_controls(session,global,polling);
    if (result < 0) return result;
    /* Bound pumping even if input continuously invalidates the display. */
    for (i = 0; i < 2 * GEM_WINDOW_LIMIT; i++) {
        kind = cuis_call6(CUIS_NOTICE_PEEK,session,(uintptr_t)&notice,0,0,0,0);
        if (kind <= 0) return kind;
        for (j = 0; j < GEM_WINDOW_LIMIT; j++)
            if (retained->entries[j].id == (LONG)notice.identifier && retained->entries[j].native == (LONG)notice.window) break;
        if (j == GEM_WINDOW_LIMIT) return EACCDN;
        window = &retained->entries[j];
        for (j = 0; j < 8; j++) message[j] = 0;
        message[3] = window->id;
        if (kind == CUIS_NOTICE_REDRAW) {
            message[0] = WM_REDRAW;
            if (!window_work(window,&work,global)) return EIMBA;
            message[4] = work.g_x; message[5] = work.g_y;
            message[6] = work.g_w > 0 ? work.g_w : 0;
            message[7] = work.g_h > 0 ? work.g_h : 0;
        } else if (kind == CUIS_NOTICE_ACTIVATE) message[0] = WM_TOPPED;
        else return EINVFN;
        result = publish_notice(window,session,kind,notice.sequence,message,global);
        if (result == E_CHNG) continue;
        /* A full pipe already has enough data to satisfy every legal read.
         * Leave the notice pending and let the caller free pipe capacity. */
        if (result == EAGAIN) { retained->frame_notice_blocked = TRUE; return E_OK; }
        if (result < 0) return result;
    }
    /* Exhausting the pump budget is not proof that all notices were flushed.
     * A lifecycle packet waits for a later pass to observe the empty queue. */
    retained->frame_notice_blocked = TRUE;
    return E_OK;
}

LONG aes_window_messages(LONG session, AESGLOBAL *global)
{
    return window_messages(session,global,FALSE);
}

LONG aes_window_messages_poll(LONG session, AESGLOBAL *global)
{
    AES_WINDOW_STATE *retained = window_state(global);
    LONG result;
    if (retained->frame_overlays) return E_OK;
    if (!aes_frames_registered(global)) return window_messages(session,global,TRUE);
    /* APR_NOWAIT may paint only after a nonblocking acquisition. Nested
     * frame/renderer locks then borrow our already-owned display scope. */
    result = cuis_call6(CUIS_DISPLAY_LOCK,session,1,0,0,0,0);
    if (result == EAGAIN) { retained->frame_display_blocked = TRUE; return E_OK; }
    if (result != E_OK) return result;
    result = window_messages(session,global,TRUE);
    if (cuis_call6(CUIS_DISPLAY_LOCK,session,0,0,0,0,0) != E_OK) return EACCDN;
    return result;
}

static short local_wind_get(short id, short field, short *a, short *b, short *c, short *d,
                            AESGLOBAL *global, BOOL temporary)
{
    struct gem_window *window;
    GRECT r;
    LONG values[4] = {0, 0, 0, 0};
    short i;
    (void)temporary;
    if (field == WF_TOP || field == WF_BOTTOM || field == WF_OWNER) {
        if (aes_application_session(global) < 0) return 0;
        if (field == WF_OWNER && id) {
            CUIS_WINDOW_STATE state;
            if (cuis_call6(CUIS_WINDOW_INFO,id,(uintptr_t)&state,0,0,0,0) != E_OK ||
                state.visible < 0 || state.visible > 1) return 0;
            values[0] = state.owner; values[1] = state.visible;
            values[2] = state.above; values[3] = state.below;
        } else {
            CUIS_DISPLAY_STATE state;
            if (cuis_call6(CUIS_DISPLAY_INFO,(uintptr_t)&state,0,0,0,0,0) != E_OK) return 0;
            if (field == WF_OWNER) {
                if (!state.width || !state.height) return 0;
                values[0] = state.background; values[1] = 1; values[2] = state.last_window;
            } else if (field == WF_TOP) {
                values[0] = state.first_window; values[1] = state.first_owner; values[2] = state.next_window;
            } else {
                values[0] = state.last_window;
            }
        }
        for (i = 0; i < 4; i++) if (values[i] < 0 || values[i] > 32767) return 0;
        r.g_x = (short)values[0]; r.g_y = (short)values[1];
        r.g_w = (short)values[2]; r.g_h = (short)values[3];
        output(&r, a, b, c, d); return 1;
    }
    if (aes_application_session(global) < 0) return 0;
    if (field == WF_SCREEN || field == WF_NEWDESK) {
        void *pointer;
        OBJECT *tree;
        LONG bytes = 0;
        WORD root = 0;
        if (field == WF_SCREEN) {
            pointer = aes_screen_buffer(&bytes,global);
            if (!pointer) return 0;
        } else {
            if (id || !aes_desktop_get(&tree,&root,global)) return 0;
            pointer = tree;
        }
        if ((UQUAD)(uintptr_t)pointer >> 32) return 0;
        r.g_x = (WORD)((uintptr_t)pointer >> 16); r.g_y = (WORD)(uintptr_t)pointer;
        r.g_w = field == WF_SCREEN ? (WORD)((ULONG)bytes >> 16) : root;
        r.g_h = field == WF_SCREEN ? (WORD)bytes : 0;
        output(&r,a,b,c,d); return 1;
    }
    if (field == WF_COLOR || field == WF_DCOLOR) {
        WORD top, bottom;
        WORD gadget;
        if (!a || *a < 0 || *a >= NUM_ELEM) return 0;
        gadget = *a;
        if (field == WF_COLOR) {
            window = lookup(id,global);
            if (!window) return 0;
            top = window->top_colours[gadget]; bottom = window->bottom_colours[gadget];
        } else {
            AES_WINDOW_COLOURS colours;
            LONG result;
            if (!mt_wind_update(BEG_UPDATE,global)) return 0;
            result = aes_window_defaults_load(&colours);
            if (!mt_wind_update(END_UPDATE,global) || result != E_OK) return 0;
            top = colours.top[gadget]; bottom = colours.bottom[gadget];
        }
        r.g_x = gadget; r.g_y = (WORD)top; r.g_w = (WORD)bottom; r.g_h = 0x0f0f;
        output(&r,a,b,c,d); return 1;
    }
    if (id == 0) {
        switch (field) {
        case WF_WORKXYWH: case WF_FULLXYWH:
            if (!aes_desktop_geometry(&r,TRUE,global)) return 0;
            break;
        case WF_CURRXYWH: case WF_PREVXYWH:
            if (!aes_desktop_geometry(&r,FALSE,global)) return 0;
            break;
        case WF_FIRSTXYWH: case WF_NEXTXYWH:
            if (!aes_desktop_region(field == WF_FIRSTXYWH,&r,global) ||
                !select_redraw(global,aes_app_context(global)->desktop.surface,0,0,&r)) return 0;
            break;
        case WF_KIND: r.g_x = r.g_y = r.g_w = r.g_h = 0; break;
        default: return 0;
        }
        output(&r,a,b,c,d); return 1;
    }
    window = lookup(id, global);
    if (!window) return 0;
    if (field == WF_NAME || field == WF_INFO) {
        const char *text = field == WF_NAME ? window->name : window->info;
        ULONG length;
        if (!(window->kind & (field == WF_NAME ? NAME : INFO)) || !a || !b || !text) return 0;
        for (length = 0; length < 128 && text[length]; length++) ;
        if (length == 128) return 0;
        if ((UQUAD)(uintptr_t)text >> 32) return 0;
        /* These are scalar WORD outputs regardless of their placement. */
        *a = (WORD)((uintptr_t)text >> 16); *b = (WORD)(uintptr_t)text;
        return 1;
    }
    switch (field) {
    case WF_FIRSTXYWH:
    case WF_NEXTXYWH:
        if (window->id != id || !visible_work(window, field == WF_FIRSTXYWH, &r, global) ||
            !select_redraw(global,window->backing.surface,window->current.g_x+window->backing.x,
                           window->current.g_y+window->backing.y,&r)) {
            (void)aes_end_legacy_redraw(global);
            return 0;
        }
#if CONF_WITH_AES_OPAQUE_MOVES
        {
            AES_WINDOW_STATE *windows = window_state(global);
            GRECT work;
            /* A client completing a full visible-work redraw under its
             * update grant can attest to the backing. Clipped work cannot. */
            if (!temporary && r.g_w && r.g_h && window->backing.surface &&
                windows->update_depth && !windows->frame_dialogs &&
                windows->redraw_tokens[windows->update_depth-1] &&
                windows->redraw_owner_tid == aes_redraw_tid() && window_work(window,&work,global)) {
                if (r.g_x != work.g_x || r.g_y != work.g_y || r.g_w != work.g_w || r.g_h != work.g_h) {
                    (void)cuis_call6(CUIS_WINDOW_SURFACE,window->native,window->backing.fd,
                                     window->backing.x,window->backing.y,CUIS_SURFACE_PARTIAL,0);
                } else if (window->full_redraw_requested) {
                    remember_full_redraw(windows,windows->update_depth-1,window);
                }
            }
        }
#endif
        break;
    case WF_HSLIDE: r.g_x = window->hslide; r.g_y = r.g_w = r.g_h = 0; break;
    case WF_VSLIDE: r.g_x = window->vslide; r.g_y = r.g_w = r.g_h = 0; break;
    case WF_HSLSIZE: r.g_x = window->hslsiz; r.g_y = r.g_w = r.g_h = 0; break;
    case WF_VSLSIZE: r.g_x = window->vslsiz; r.g_y = r.g_w = r.g_h = 0; break;
    case WF_KIND:
        r.g_x = window->kind; r.g_y = r.g_w = r.g_h = 0;
        break;
    case WF_CURRXYWH: r = window->current; break;
    case WF_PREVXYWH: r = window->previous; break;
    case WF_FULLXYWH: r = window->full; break;
    case WF_WORKXYWH:
        /* Match GEM draw_change: even a closed zero border is passed through
         * WC_WORK, rather than clamped to a new empty-work convention. */
        r = window->current;
        if (!mt_wind_calc(WC_WORK, window->kind, r.g_x, r.g_y, r.g_w, r.g_h,
                          &r.g_x, &r.g_y, &r.g_w, &r.g_h, global)) return 0;
        break;
    default: return 0;
    }
    output(&r, a, b, c, d);
    return 1;
}

static WORD *slider_field(struct gem_window *window, WORD field)
{
    switch (field) {
    case WF_HSLIDE: return &window->hslide;
    case WF_VSLIDE: return &window->vslide;
    case WF_HSLSIZE: return &window->hslsiz;
    case WF_VSLSIZE: return &window->vslsiz;
    }
    return NULL;
}
short mt_wind_get(short id, short field, short *a, short *b, short *c, short *d, AESGLOBAL *global)
{
    AES_APP_CONTEXT *app;
    LONG session;
    BOOL temporary;
    short result;

    if ((field != WF_FIRSTXYWH && field != WF_NEXTXYWH) ||
        !global || global->ap_4resv != CLASSIC_CONTEXT_TAG ||
        !(app = aes_app_context(global)) || !app->graphics.surface_handle ||
        owns_redraw_scope(&app->windows))
        return local_wind_get(id,field,a,b,c,d,global,FALSE);

    /* Serialize lookup, region enumeration and VDI retention with window
     * replacement. Only hidden-mouse drawing keeps the implicit grant. */
    session = aes_application_session(global);
    temporary = !id || !app->graphics.mouse_depth;
    if (acquire_update(app,session,temporary ? CUIS_DISPLAY_TRY_REDRAW : TRUE) != E_OK) {
        (void)drop_classic_target(app);
        return 0;
    }
    if (!temporary) app->windows.legacy_redraw = TRUE;
    result = local_wind_get(id,field,a,b,c,d,global,temporary);
    if (temporary) {
        if (!release_update(app,session)) return 0;
    } else if (!result) {
        (void)aes_end_legacy_redraw(global);
    }
    return result;
}

static short local_wind_set(short id, short field, short a, short b, short c, short d, AESGLOBAL *global)
{
    struct gem_window *window = lookup(id, global);
    WORD *slot, old;
    if (field == WF_NEWDESK)
        return id == 0 ? aes_desktop_set((OBJECT *)(uintptr_t)(((ULONG)(UWORD)a<<16)|(UWORD)b),c,global) : 0;
    if (field == WF_DCOLOR) {
        if (a < 0 || a >= NUM_ELEM) return 0;
        if (b == -1 && c == -1) return 1;
        return aes_window_defaults_set(a,b,c) == E_OK;
    }
    if (!window) return 0;
    if (field == WF_COLOR) {
        WORD top, bottom;
        if (a < 0 || a >= NUM_ELEM) return 0;
        top = window->top_colours[a]; bottom = window->bottom_colours[a];
        if (b != -1) window->top_colours[a] = b;
        if (c != -1) window->bottom_colours[a] = c;
        if (!paint_window(window,global)) {
            window->top_colours[a] = top; window->bottom_colours[a] = bottom;
            (void)paint_window(window,global); return 0;
        }
        return 1;
    }
    slot = slider_field(window,field);
    if (slot) {
        BOOL size = field == WF_HSLSIZE || field == WF_VSLSIZE;
        BOOL vertical = field == WF_VSLIDE || field == WF_VSLSIZE;
        if (!(size && a == -1)) { if (a < 1) a = 1; if (a > 1000) a = 1000; }
        if (*slot == a) return 1;
        old = *slot; *slot = a;
        /* A deferred thumb drag uses frozen rectangles. A setter replaces
         * that geometry, so discard its proposal; page holds keep repeating. */
        if (thumb_control(window->control)) { window->control = 0; window->control_selected = FALSE; }
        if (window->open && (window->kind & (vertical ? VSLIDE : HSLIDE)) && !paint_window(window,global)) {
            *slot = old; (void)paint_window(window,global); return 0;
        }
        return 1;
    }
    if (field == WF_NAME || field == WF_INFO)
        return mt_wind_set_str(id,field,(const char *)(uintptr_t)(((ULONG)(UWORD)a<<16)|(UWORD)b),global);
    if (field == WF_CURRXYWH) {
        GRECT current = window->current, previous = window->previous, border = {a,b,c,d};
        struct window_backing old_backing = {0};
        if (!configure(window,&border,window->open,global,&old_backing)) return 0;
        discard_regions(&window->regions);
        window->control = 0; window->control_selected = FALSE;
        window->previous = window->current;
        window->current = border;
        if (!paint_window(window,global)) {
            if (configure_native(window,&current)) {
                if (old_backing.surface && bind_backing(window,&old_backing)) {
                    discard_backing(&window->backing);
                    window->backing = old_backing;
                    old_backing.surface = NULL;
                }
                window->current = current; window->previous = previous;
                (void)paint_window(window,global);
            }
            discard_backing(&old_backing);
            return 0;
        }
        discard_backing(&old_backing);
        return 1;
    }
    if ((field == WF_TOP || field == WF_BOTTOM) && window->open) {
        if (cuis_call6(field == WF_TOP ? CUIS_WINDOW_RAISE : CUIS_WINDOW_LOWER,
                      window->native,0,0,0,0,0) != E_OK) return 0;
        return paint_window(window,global) ? 1 : 0;
    }
    return 0; /* Decorated fields migrate with the frame renderer. */
}


short mt_wind_update(short code, AESGLOBAL *global)
{
    LONG session = aes_application_session(global);
    AES_APP_CONTEXT *app;
    ULONG function = CUIS_DISPLAY_LOCK;
    if (session < 0) return 0;
    if (code == END_MCTRL || code == BEG_MCTRL || code == (BEG_MCTRL | NO_BLOCK)) {
        function = CUIS_MOUSE_LOCK;
        code -= END_MCTRL;
    }
    app = aes_app_context(global);
    if (code == END_UPDATE) {
        if (function == CUIS_DISPLAY_LOCK) {
            if (!release_update(app,session)) return 0;
            return app->graphics.mouse_depth || aes_end_legacy_redraw(global);
        }
        return cuis_call6(function, session, 0, 0, 0, 0, 0) == E_OK ? 1 : 0;
    }
    if (code != BEG_UPDATE && code != (BEG_UPDATE | NO_BLOCK)) return 0;
    if (function == CUIS_DISPLAY_LOCK)
        return acquire_update(app,session,!(code & NO_BLOCK)) == E_OK;
    return cuis_call6(function, session, 1, !(code & NO_BLOCK), 0, 0, 0) == E_OK;
}

short mt_wind_draw_begin(short id, AES_WINDOW_SCOPE *scope, AESGLOBAL *global)
{
    struct gem_window *window;
    AES_APP_CONTEXT *app;
    GRECT work;
    LONG token;

    if (!scope || scope->token || !mt_wind_update(BEG_UPDATE,global)) return 0;
    app = aes_app_context(global);
    window = lookup(id,global);
    if (window && window->open && window->backing.surface &&
        window_work(window,&work,global) &&
        work.g_w > 0 && work.g_h > 0) {
        token = begin_redraw(app,window->backing.surface,window->current.g_x+window->backing.x,
                             window->current.g_y+window->backing.y,&work);
        if (token > 0) {
#if CONF_WITH_AES_OPAQUE_MOVES
            if (window->full_redraw_requested)
                remember_full_redraw(&app->windows,app->windows.update_depth-1,window);
#endif
            *scope = (AES_WINDOW_SCOPE){token,app->windows.update_depth};
            return 1;
        }
    }
    (void)mt_wind_update(END_UPDATE,global);
    return 0;
}

short mt_wind_draw_end(AES_WINDOW_SCOPE *scope, AESGLOBAL *global)
{
    AES_APP_CONTEXT *app;

    if (!scope || scope->token <= 0 || !scope->depth || aes_application_session(global) < 0) return 0;
    app = aes_app_context(global);
    if (scope->depth != app->windows.update_depth || app->windows.redraw_owner_tid != aes_redraw_tid() ||
        !end_redraw(app,scope->depth-1) || !aes_paint_end(global,scope->token)) return 0;
#if CONF_WITH_AES_OPAQUE_MOVES
    complete_full_redraw(app,scope->depth-1);
#endif
    scope->token = 0;
    return mt_wind_update(END_UPDATE,global);
}


short mt_wind_create(short kind, short x, short y, short w, short h, AESGLOBAL *global)
{
    short result;
    if (!mt_wind_update(BEG_UPDATE, global)) return -1;
    result = local_wind_create(kind, x, y, w, h, global);
    if (!mt_wind_update(END_UPDATE, global)) return -1;
    return result;
}

short mt_wind_open(short id, short x, short y, short w, short h, AESGLOBAL *global)
{
    short result;
    if (!mt_wind_update(BEG_UPDATE, global)) return 0;
    result = local_wind_open(id, x, y, w, h, global);
    if (!mt_wind_update(END_UPDATE, global)) return 0;
    return result;
}

short mt_wind_close(short id, AESGLOBAL *global)
{
    short result;
    if (!mt_wind_update(BEG_UPDATE, global)) return 0;
    result = local_wind_close(id, global);
    if (!mt_wind_update(END_UPDATE, global)) return 0;
    return result;
}

short mt_wind_delete(short id, AESGLOBAL *global)
{
    short result;
    if (!mt_wind_update(BEG_UPDATE, global)) return 0;
    result = local_wind_delete(id, global);
    if (!mt_wind_update(END_UPDATE, global)) return 0;
    return result;
}

short mt_wind_set(short id, short field, short a, short b, short c, short d, AESGLOBAL *global)
{
    short result;
    if (!mt_wind_update(BEG_UPDATE, global)) return 0;
    result = local_wind_set(id, field, a, b, c, d, global);
    if (!mt_wind_update(END_UPDATE, global)) return 0;
    return result;
}

short mt_wind_set_str(short id, short field, const char *text, AESGLOBAL *global)
{
    struct gem_window *window = lookup(id,global);
    char *old;
    BOOL ok;
    if (!window || !text || (field != WF_NAME && field != WF_INFO) ||
        !mt_wind_update(BEG_UPDATE,global)) return 0;
    old = field == WF_NAME ? window->name : window->info;
    if (field == WF_NAME) window->name = (char *)text;
    else window->info = (char *)text;
    ok = paint_window(window,global);
    if (!ok) {
        if (field == WF_NAME) window->name = old;
        else window->info = old;
        (void)paint_window(window,global);
    }
    if (!mt_wind_update(END_UPDATE,global)) ok = FALSE;
    return ok ? 1 : 0;
}


LONG aes_windows_reset_policy(AESGLOBAL *global, BOOL polling, LONG token, UQUAD head)
{
    CUIS_BATCH_STATUS batch;
    LONG session = aes_application_session(global), result;
    if (session < 0) return session;
    if (polling || token > 0) {
        result = cuis_call6(CUIS_DISPLAY_LOCK,session,1,!polling,0,0,0);
        if (result != E_OK) return result;
    }
    if (token > 0 && (aes_batch_status(session,&batch) != E_OK || batch.token != (ULONG)token)) {
        (void)cuis_call6(CUIS_DISPLAY_LOCK,session,0,0,0,0,0); return EACCDN;
    }
    result = cuis_call6(CUIS_WINDOWS_RESET,session,head,0,0,0,0);
    if (result != E_OK) {
        if (polling || token > 0) (void)cuis_call6(CUIS_DISPLAY_LOCK,session,0,0,0,0,0);
        return result;
    }
    aes_windows_reset(global); aes_graphics_wind_new(global);
    return E_OK;
}
short mt_wind_new(AESGLOBAL *global)
{
    if (aes_application_session(global) < 0 || aes_app_context(global)->selector_busy) return 0;
    return aes_windows_reset_policy(global,FALSE,0,0) == E_OK;
}

short mt_wind_set_ptr_int(short id, short field, void *pointer, short value, AESGLOBAL *global)
{
    if (field == WF_NEWDESK) return id == 0 ? aes_desktop_set(pointer,value,global) : 0;
    if (field == WF_NAME || field == WF_INFO) return mt_wind_set_str(id,field,pointer,global);
    return 0;
}

short mt_wind_set_ptr(short id, short field, void *pointer, AESGLOBAL *global)
{ return mt_wind_set_ptr_int(id,field,pointer,0,global); }

short mt_wind_get_ptr(short id, short field, void **pointer, AESGLOBAL *global)
{
    struct gem_window *window;
    void *value;
    OBJECT *tree;
    LONG bytes;
    if (!pointer || aes_application_session(global) < 0) return 0;
    if (field == WF_NEWDESK) {
        if (id || !aes_desktop_get(&tree,NULL,global)) return 0;
        value = tree;
    } else if (field == WF_SCREEN) {
        value = aes_screen_buffer(&bytes,global);
        if (!value) return 0;
    } else if ((field == WF_NAME || field == WF_INFO) && (window = lookup(id,global)) != NULL &&
               (window->kind & (field == WF_NAME ? NAME : INFO))) value = field == WF_NAME ? window->name : window->info;
    else return 0;
    *pointer = value; return 1;
}

short mt_wind_get_int(short id, short field, short *value, AESGLOBAL *global)
{ return mt_wind_get(id,field,value,NULL,NULL,NULL,global); }

short mt_wind_set_int(short id, short field, short value, AESGLOBAL *global)
{ return mt_wind_set(id,field,value,0,0,0,global); }

short mt_wind_get_grect(short id, short field, GRECT *rect, AESGLOBAL *global)
{
    GRECT result = { 0,0,0,0 };
    if (!rect || !mt_wind_get(id,field,&result.g_x,&result.g_y,&result.g_w,&result.g_h,global)) return 0;
    *rect = result; return 1;
}

short mt_wind_set_grect(short id, short field, const GRECT *rect, AESGLOBAL *global)
{ return rect ? mt_wind_set(id,field,rect->g_x,rect->g_y,rect->g_w,rect->g_h,global) : 0; }

short mt_wind_create_grect(short kind, const GRECT *rect, AESGLOBAL *global)
{ return rect ? mt_wind_create(kind,rect->g_x,rect->g_y,rect->g_w,rect->g_h,global) : -1; }

short mt_wind_open_grect(short id, const GRECT *rect, AESGLOBAL *global)
{ return rect ? mt_wind_open(id,rect->g_x,rect->g_y,rect->g_w,rect->g_h,global) : 0; }

short mt_wind_calc_grect(short type, short kind, const GRECT *in, GRECT *out, AESGLOBAL *global)
{
    GRECT result;
    if (!in || !out || !mt_wind_calc(type,kind,in->g_x,in->g_y,in->g_w,in->g_h,
        &result.g_x,&result.g_y,&result.g_w,&result.g_h,global)) return 0;
    *out = result; return 1;
}
