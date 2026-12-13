/* Public object-drawing contracts against a small independent pixel oracle. */
#define AES_LEGACY_API
#include "gem.h"
#include "desktop.h"
#include "app_context.h"
#include "form_context.h"
#include "gemmovegeom.h"
#include "gemframegeom.h"
#include "gemslidegeom.h"
#include "gemerror.h"
#include "cuis_poll.h"
#include "mono_objects.h"
#include "colour_objects.h"
#include "three_d.h"
#include "menu_items.h"
#include "popup_menu.h"
#include "gem_menubar.h"
#include "../../lib/aes/menubar.h"
#include "../../aes/shared/gemcicon.h"
#include "../../lib/aes/resource_context.h"
#include "../../lib/aes/render_context.h"
#include "gem_layout.h"
#include "../../lib/aes/layout.h"
#include "../../lib/aes/frames.h"
#include "gemsizegeom.h"
#include "gemobjbounds.h"
#include "../../lib/aes/application.h"
#include "form_keys.h"
#include "gem_buttons.h"
#include "gem_forms.h"
#include "box_animations.h"
#include "gem_draw_probe.h"
#include "../../lib/aes/transport.h"
#define VERIFY(c) do { if (!(c)) { __builtin_printf("object draw failure: %d\n",__LINE__); return __LINE__; } } while (0)
static LONG session_error, graphics_error;
static int opens, closes, nesting, calls, texts;
static WORD last_text[256], last_count, last_text_x, last_text_y;
static struct { WORD mode, color, interior, clip[4], line, line_type, line_pattern; } workstation[4096];
struct vdi_surface {
    WORD pixels[120][160];
    int fd, refs;
    ULONG format;
};
static VDI_SURFACE frame_surface = { .refs = 1, .format = CDIS_XRGB8888_LE };

static BOOL paint_test_frame(const WM_FRAME_STATE *state, WORD object, BOOL selected)
{
    GRECT viewport = state->border;
    viewport.g_w += 2;
    viewport.g_h += 2;
    return aes_frame_paint_surface(99,state,object,selected,&aes_global,&frame_surface,&viewport);
}

#define image (frame_surface.pixels)
struct vdi_render_context {
    VDI_SURFACE *scope[16];
    unsigned depth;
};
static struct vdi_render_context display_context;
static int surface_fd, surface_window;
static unsigned surface_count;
static WORD (*render_pixels(void))[160]
{
    if (!display_context.depth) return image;
    return display_context.scope[display_context.depth-1]->pixels;
}
static PARMBLK callback_parameters;
static BOOL draw_error, window_update, allocation_error, release_error;
static ULONG background_state;
static WORD screen_planes = 32;
static WORD pixel_width = 1, pixel_height = 1;
static WORD display_width = 160, display_height = 120;
static BOOL trace_animation, move_test;
static int animation_fail_after = -1;
static LONG move_records[4][4], move_error;
static WORD move_count, move_at, move_waits;
#if CONF_WITH_AES_OPAQUE_MOVES
static LONG preview_calls[4][3];
static WORD preview_count;
static LONG preview_start_error, preview_update_error;
static BOOL preview_wait_error;
#endif
static WORD corner_x, corner_y, corner_width;
static int corner_vertical, corner_horizontal, patterned_segments, bad_line_type;
static int releases, mouse_nesting, mouse_releases;
static BOOL input_error, mouse_error, foreign_display, popup_mode, bar_mode;
static BOOL check_dropdown_redraw, dropdown_redraw_ok;
static WORD bar_height, bar_events, bar_message[8];
static BOOL bar_stream, bar_line_error, bar_close_error, bar_write_block;
static int bar_writes;
static WORD bar_trial_height, bar_claimed;
static LONG bar_ticket;
static BOOL bar_trial, bar_finish_error;
static int bar_failed_closes;
static BOOL accessory_entry, accessory_gone;
static BOOL accessory_self, self_blocked;
static int opaque_entry;
static LONG bar_recipient;
static int display_waits, keyboard_nesting, scopes_opened, scopes_closed, redraws, unowned_redraws;
static BOOL keyboard_error, layer_error, popup_paint_failure, popup_changed_before_failure;
static int popup_paints;
static WORD modal_keys[16];
static int modal_count, modal_at;
UQUAD aes_memory_call(ULONG function, UQUAD argument)
{
    if (function == 0x48) return allocation_error ? (UQUAD)(QUAD)ENSMEM : (uintptr_t)__builtin_malloc(argument);
    if (function == 0x49) { if (release_error) return (UQUAD)(QUAD)EACCDN; __builtin_free((void *)(uintptr_t)argument); return E_OK; }
    return EINVFN;
}
UQUAD aes_gemdos_call(ULONG fn, UQUAD a, UQUAD b, UQUAD c)
{ (void)fn; (void)a; (void)b; (void)c; return (UQUAD)(QUAD)EINVFN; }
static struct { WORD events, x, y, buttons; } gesture[8];
static int gesture_count, gesture_at, bad_gesture;
static WORD mouse_x = 50, mouse_y = 50;
static BOOL tracking_mode, tracking_stale;
static WORD tracking_buttons;
static BOOL invalidate_global, bad_layout_font;
static LONG display_error;
static ULONG callbacks;
static OBJECT *mutation_target;
static int mutation_kind;
static char mutation_text[200];
void gem_popup_input_stage(short stage)
{
    popup_mode = TRUE; gesture_at = 0; gesture_count = 1;
    gesture[0].events = MU_BUTTON; gesture[0].buttons = 1;
    gesture[0].x = stage == 1 ? 5 : 35;
    gesture[0].y = (stage == 0 || stage == 3) ? 55 : stage == 1 ? 5 : 35;
    mouse_x = 35; mouse_y = 35;
}
void gem_menubar_input_stage(short stage)
{
    bar_mode = TRUE; gesture_at = 0; gesture_count = 4;
    gesture[0].events = MU_M1; gesture[0].x = 80; gesture[0].y = 8; gesture[0].buttons = 0;
    gesture[1].events = MU_M1; gesture[1].x = 80; gesture[1].y = 33; gesture[1].buttons = 0;
    gesture[2] = gesture[1]; gesture[2].events = MU_BUTTON; gesture[2].buttons = 1;
    gesture[3] = gesture[2]; gesture[3].buttons = 0;
    mouse_x = 30; mouse_y = 8;
    if (stage == 1) {
        gesture_count = 3;
        gesture[0].x = 30; gesture[0].y = 59;
        gesture[1] = gesture[0]; gesture[1].events = MU_BUTTON; gesture[1].buttons = 1;
        gesture[2] = gesture[1]; gesture[2].buttons = 0;
    }
}
static ULONG frame_overlay_depth, frame_dialog_depth, bad_overlay_scope;
BOOL aes_frames_suspended(AESGLOBAL *global) { (void)global; return frame_overlay_depth != 0; }
BOOL aes_frames_suspend(AESGLOBAL *global) { (void)global; frame_overlay_depth++; return TRUE; }
void aes_frames_resume(AESGLOBAL *global) { (void)global; if (frame_overlay_depth) frame_overlay_depth--; else bad_overlay_scope++; }
BOOL aes_frames_dialog(BOOL begin, AESGLOBAL *global)
{
    AES_WINDOW_STATE *windows = &aes_app_context(global)->windows;
    if (begin) {
        frame_dialog_depth++;
        windows->frame_dialogs++;
        return aes_frames_suspend(global);
    }
    if (frame_dialog_depth) {
        frame_dialog_depth--;
        windows->frame_dialogs--;
        aes_frames_resume(global);
    }
    return TRUE;
}
AES_CLASSIC_TREES *aes_classic_trees(AESGLOBAL *global)
{
    return &aes_app_context(global)->classic_trees;
}

BOOL aes_classic_draw_begin(AESGLOBAL *global, const GRECT *clip, WORD x, WORD y, AES_WINDOW_SCOPE *scope)
{
    (void)global; (void)clip; (void)x; (void)y; (void)scope;
    return FALSE;
}

short mt_wind_draw_end(AES_WINDOW_SCOPE *scope, AESGLOBAL *global)
{
    (void)scope; (void)global;
    __builtin_trap();
}

LONG aes_application_session(AESGLOBAL *global) { return global && global->ap_id >= 0 && !session_error ? 7 : EACCDN; }
LONG aes_poll_wait(LONG fd, LONG session, CUIS_POLL_REQUEST *request, CUIS_POLL_RESULT *record)
{
    (void)fd;
    (void)session;
    if (move_test && request->window == 99 && request->window_events == CUIS_EVENT_CONTROL) {
#if CONF_WITH_AES_OPAQUE_MOVES
        if (preview_wait_error) return EACCDN;
        if (!nesting && (!preview_count || preview_start_error)) return EACCDN;
#else
        if (!nesting) return EACCDN;
#endif
        move_waits++; move_count = 2;
        return CUIS_READY_CONTROL;
    }
    if (!tracking_mode || !mouse_nesting || nesting < 2 || gesture_at >= gesture_count || input_error)
        return EACCDN;
    record->key = record->clicks = record->modifiers = 0;
    record->x = gesture[gesture_at].x;
    record->y = gesture[gesture_at].y;
    record->buttons = gesture[gesture_at].buttons;
    record->events = gesture[gesture_at].events & MU_BUTTON ? CUIS_READY_BUTTON : CUIS_READY_RECT1;
    if (!(tracking_stale && !gesture_at)) {
        mouse_x = record->x; mouse_y = record->y;
        tracking_buttons = record->buttons;
    }
    gesture_at++;
    return record->events;
}

LONG aes_post_words(LONG session, LONG endpoint, const WORD message[8], BOOL block)
{
    return cuis_call6(CUIS_STREAM_WRITE,endpoint,(uintptr_t)message,CUIS_STREAM_WORDS | 16,
                     block,(UQUAD)session+1,0);
}

LONG cuis_call6(ULONG fn, UQUAD a, UQUAD b, UQUAD c, UQUAD d, UQUAD e, UQUAD f)
{
    (void)c; (void)d; (void)e; (void)f;
    if (fn == CUIS_WINDOW_CREATE) return ++surface_window;
    if (fn == CUIS_WINDOW_SURFACE || fn == CUIS_WINDOW_DESTROY || fn == CUIS_WINDOW_SHOW)
        return nesting ? E_OK : EACCDN;
    if (fn == CUIS_ENTRY_INFO) {
        CUIS_ENTRY_STATE *entry = (CUIS_ENTRY_STATE *)(uintptr_t)d;
        if (opaque_entry && b == 0) {
            entry->owner = 88;
            switch (opaque_entry) {
            case 1: entry->bytes = 0; break;
            case 2: entry->data[0] = 0; entry->bytes = 1; break;
            case 3: __builtin_memset(entry->data,'X',12); entry->bytes = 12; break;
            case 4: __builtin_memcpy(entry->data," Bad\0tail",10); entry->bytes = 10; break;
            case 5: entry->bytes = CUIS_ENTRY_BYTES+1; break;
            case 6: return EAGAIN;
            case 7: return EFILNF;
            default: return EIMBA;
            }
            return E_OK;
        }
        if (!accessory_entry || b != 4) return EFILNF;
        entry->owner = accessory_self ? 7 : 99;
        entry->bytes = 12;
        __builtin_memcpy(entry->data,"  Accessory",12);
        return E_OK;
    }
    if (fn == CUIS_PEER_QUERY && c == CUIS_PEER_BY_ENDPOINT && (b == 7 || b == 99))
        return b == 99 && accessory_gone ? EFILNF : E_OK;
    if (fn == CUIS_BACKGROUND) {
        if (b == 2) return background_state;
        if (!nesting) return EACCDN;
        if (b == 1) background_state = 3;
        if (b == 3) background_state &= ~2;
        if (b == 4) background_state |= 2;
        return E_OK;
    }
    if (fn == CUIS_DISPLAY_INFO) {
        CUIS_DISPLAY_STATE *state = (CUIS_DISPLAY_STATE *)(uintptr_t)a;
        *state = (CUIS_DISPLAY_STATE){ .width = display_width, .height = display_height, .menu_height = bar_height };
        return E_OK;
    }
    if (fn == CUIS_REGION_INFO && a == CUIS_REGION_BACKGROUND) {
        if (b) return 0;
        *(CUIS_RECT *)(uintptr_t)c = (CUIS_RECT){ 20,40,40,20 };
        return 1;
    }
#if CONF_WITH_AES_OPAQUE_MOVES
    if (move_test && fn == CUIS_WINDOW_MOVE_PREVIEW && a == 99) {
        WORD index = preview_count++;
        if (index >= 4) return ERANGE;
        preview_calls[index][0] = (LONG)b;
        preview_calls[index][1] = (LONG)c;
        preview_calls[index][2] = (LONG)d;
        if (index == 0) return preview_start_error;
        if (d == CUIS_MOVE_DRAG) return preview_update_error;
        return E_OK;
    }
#endif
    if (move_test && fn == CUIS_CONTROL_READ && a == 99) {
        if (move_error) { LONG result = move_error; move_error = 0; return result; }
        if (move_at == move_count) return 0;
        *(LONG *)(uintptr_t)b = move_records[move_at][0]; *(LONG *)(uintptr_t)c = move_records[move_at][1];
        *(LONG *)(uintptr_t)d = move_records[move_at][2]; *(LONG *)(uintptr_t)e = move_records[move_at++][3];
        return 1;
    }
    if (fn == CUIS_FOCUS_QUERY && a == 99) return 1;
    if (fn == CUIS_REGION_INFO && a == 99) {
        if (b) return 0;
        *(CUIS_RECT *)(uintptr_t)c = (CUIS_RECT){ 20,20,100,80 };
        return 1;
    }
    if (fn == CUIS_SURFACE_BEGIN) {
        if (!nesting || bar_trial) return EACCDN;
        bar_trial = TRUE;
        bar_trial_height = b;
        return ++bar_ticket;
    }
    if (fn == CUIS_SURFACE_END) {
        if (!bar_trial || b != (UQUAD)bar_ticket) return EACCDN;
        if (c && bar_finish_error) return EAGAIN;
        if (c) { bar_height = bar_trial_height; bar_events = bar_height ? CUIS_SURFACE_DIRTY : 0; }
        bar_trial = FALSE;
        bar_trial_height = 0;
        return E_OK;
    }
    if (fn == CUIS_SURFACE_STATUS) {
        LONG value = bar_height ? CUIS_SURFACE_OWNED | bar_events : 0;

        if (bar_mode && bar_height) value |= CUIS_SURFACE_POINTER;
        if (b == CUIS_SURFACE_CLAIM) {
            bar_claimed = value & (CUIS_SURFACE_DIRTY | CUIS_SURFACE_POINTER);
            bar_events = 0;
        } else if (b == CUIS_SURFACE_SETTLE) {
            if (!c) bar_events |= bar_claimed;
            bar_claimed = 0;
            return E_OK;
        }
        return value;
    }
    if (fn == CUIS_STREAM_WRITE && bar_mode && c == (CUIS_STREAM_WORDS | 16)) {
        bar_recipient = (LONG)a;
        if (a == 7 && bar_write_block && d) { self_blocked = TRUE; return EACCDN; }
        if (a == 99 && accessory_gone) return EACCDN;
        if (bar_write_block) return EAGAIN;
        bar_writes++;
        __builtin_memcpy(bar_message,(void *)(uintptr_t)b,16); bar_stream = TRUE; return 16;
    }
    if (fn == CUIS_KEYBOARD_LOCK && a == 7) {
        if (keyboard_error || !nesting || !mouse_nesting || (!b && !keyboard_nesting)) return EACCDN;
        keyboard_nesting += b ? 1 : -1;
        return E_OK;
    }
    if (fn == CUIS_DISPLAY_REDRAW && a == 7) {
        redraws++;
        if (!nesting) { unowned_redraws++; return EACCDN; }
        if (bar_height && (LONG)c < bar_height) bar_events |= CUIS_SURFACE_DIRTY;
        return E_OK;
    }
    if (fn == CUIS_MOUSE_LOCK && a == 7) {
        if (tracking_mode && b && c) return EINVAL;
        if (bar_mode && b && b != CUIS_MOUSE_FRESH) return EINVAL;
        if (b && mouse_error) return EACCDN;
        if (!b && !mouse_nesting) return EACCDN;
        if (!b) mouse_releases++;
        mouse_nesting += b ? 1 : -1;
        return E_OK;
    }
    if (fn != CUIS_DISPLAY_LOCK || a != 7) return EACCDN;
    if (!b) releases++;
    if (b && foreign_display) {
        if (c && mouse_nesting) return EACCDN;
        if (c) display_waits++;
        return EAGAIN;
    }
    if (window_update) return b ? EAGAIN : EACCDN;
    nesting += b ? 1 : -1;
    return E_OK;
}
short mt_wind_update(short code, AESGLOBAL *global)
{
    if (aes_application_session(global) < 0) return 0;
    if (code == END_UPDATE) return cuis_call6(CUIS_DISPLAY_LOCK,7,0,0,0,0,0) == E_OK;
    if (code == BEG_UPDATE || code == (BEG_UPDATE|NO_BLOCK))
        return cuis_call6(CUIS_DISPLAY_LOCK,7,1,!(code & NO_BLOCK),0,0,0) == E_OK;
    if (code == END_MCTRL) return cuis_call6(CUIS_MOUSE_LOCK,7,0,0,0,0,0) == E_OK;
    if (code == BEG_MCTRL || code == (BEG_MCTRL|NO_BLOCK))
        return cuis_call6(CUIS_MOUSE_LOCK,7,1,!(code & NO_BLOCK),0,0,0) == E_OK;
    return 0;
}
short wind_update(short code) { return mt_wind_update(code,&aes_global); }
short mt_graf_mkstate(short *mx, short *my, short *buttons, short *mods, AESGLOBAL *global)
{
    if (aes_application_session(global) < 0) return 0;
    *mx = mouse_x; *my = mouse_y; *buttons = tracking_mode ? tracking_buttons : 0; *mods = 0;
    return 1;
}
short graf_mkstate(short *mx, short *my, short *buttons, short *mods)
{
    return mt_graf_mkstate(mx,my,buttons,mods,&aes_global);
}
short mt_evnt_multi(short events, short clicks, short mask, short state,
                    short leave, short x, short y, short w, short h,
                    short leave2, short x2, short y2, short w2, short h2,
                    short message[], unsigned long interval, short *mx, short *my,
                    short *buttons, short *mods, short *key, short *count, AESGLOBAL *global)
{
    WORD ready, sx = mouse_x, sy = mouse_y, sb = 0;
    BOOL inside;
    (void)leave2; (void)x2; (void)y2; (void)w2; (void)h2; (void)message; (void)interval;
    if (input_error || aes_application_session(global) < 0) return 0;
    if (bar_mode && events == (MU_MESAG|MU_TIMER)) {
        if (aes_menu_dispatch(global) < 0 || !bar_stream) return 0;
        __builtin_memcpy(message,bar_message,16); bar_stream = FALSE; return MU_MESAG;
    }
    if (!frame_overlay_depth) { bad_overlay_scope++; return 0; }
    if (events == (MU_KEYBD|MU_BUTTON) && clicks == 2 && mask == 255 && state == 1) {
        if (!keyboard_nesting || !nesting || !mouse_nesting || modal_at == modal_count) return 0;
        *mx = mouse_x; *my = mouse_y; *buttons = *mods = 0;
        *key = modal_keys[modal_at++]; *count = 0;
        return MU_KEYBD;
    }
    if (!mouse_nesting || events != (MU_BUTTON|MU_M1) || clicks != 1 || mask != 255 || (!bar_mode && state != (popup_mode ? 1 : 0))) {
        bad_gesture++; return 0;
    }
    if (check_dropdown_redraw && bar_mode && gesture_at == 1) {
        AES_MENU_STATE *menu = &aes_app_context(global)->menu;
        int scopes = scopes_opened, draws = texts;
        WORD item = (WORD)0x8009;
        dropdown_redraw_ok = display_context.depth &&
            display_context.scope[display_context.depth-1] != menu->surface &&
            mt_menu_ienable(menu->tree,item,DISABLE,global) &&
            (menu->tree[9].ob_state & OS_DISABLED) && texts > draws &&
            mt_menu_ienable(menu->tree,item,ENABLE,global) &&
            !(menu->tree[9].ob_state & OS_DISABLED) && scopes_opened == scopes;
        check_dropdown_redraw = FALSE;
    }
    ready = MU_BUTTON;
    if (popup_mode) sb = 1;
    if (gesture_count) {
        if (gesture_at == gesture_count) { bad_gesture++; return 0; }
        sx = gesture[gesture_at].x; sy = gesture[gesture_at].y;
        sb = gesture[gesture_at].buttons; ready = gesture[gesture_at++].events;
    }
    inside = w > 0 && h > 0 && sx >= x && sy >= y && (LONG)sx < (LONG)x+w && (LONG)sy < (LONG)y+h;
    if (((ready & MU_BUTTON) && sb != (bar_mode ? state : popup_mode ? 1 : 0)) || ((ready & MU_M1) && (inside == leave))) {
        bad_gesture++; return 0;
    }
    *mx = sx; *my = sy; *buttons = sb; *mods = 0;
    if (key) *key = 0;
    if (count) *count = ready & MU_BUTTON ? 1 : 0;
    return ready;
}
short evnt_multi(short events, short clicks, short button_mask, short button_state,
                 short m1_leave, short m1_x, short m1_y, short m1_w, short m1_h,
                 short m2_leave, short m2_x, short m2_y, short m2_w, short m2_h,
                 short message[], unsigned long interval, short *mx, short *my,
                 short *buttons, short *modifiers, short *key, short *click_count)
{
    return mt_evnt_multi(events, clicks, button_mask, button_state,
                         m1_leave, m1_x, m1_y, m1_w, m1_h, m2_leave, m2_x, m2_y, m2_w, m2_h,
                         message, interval, mx, my, buttons, modifiers, key, click_count, &aes_global);
}

short mt_evnt_button(short clicks, short mask, short state, short *mx, short *my,
                      short *buttons, short *mods, AESGLOBAL *global)
{
    if (!frame_overlay_depth) { bad_overlay_scope++; return 0; }
    if (input_error || aes_application_session(global) < 0) return 0;
    if (!mouse_nesting || clicks != 1 || mask != 1 || state) { bad_gesture++; return 0; }
    *mx = mouse_x; *my = mouse_y; *buttons = *mods = 0;
    return 1;
}
int32_t vdi_display_metrics(VDI_DISPLAY_METRICS *metrics)
{
    if (display_error) return display_error;
    *metrics = (VDI_DISPLAY_METRICS){display_width, display_height, pixel_width,
                                    pixel_height, bad_layout_font ? 0 : 8, 16, 256};
    return E_OK;
}

enum { ORACLE_OPEN, ORACLE_CLOSE, ORACLE_CLIP, ORACLE_LINE, ORACLE_DRAW };
typedef struct {
    WORD handle, intout[45], ptsout[12];
} ORACLE_WORKSTATION;
typedef struct {
    WORD code, nintin, nptsin;
    WORD intin[128], ptsin[4];
} ORACLE_DRAW_REQUEST;
typedef struct {
    WORD intout[45], ptsout[12];
} ORACLE_DRAW_RESULT;

static LONG raster_fixture(ULONG fn, UQUAD a, UQUAD b, UQUAD c, UQUAD d)
{
    ORACLE_DRAW_REQUEST *r = (void *)(uintptr_t)b;
    ORACLE_DRAW_RESULT *out = (void *)(uintptr_t)c;
    LONG x,y;
    WORD (*pixels)[160] = render_pixels();
    (void)d;
    if (fn == ORACLE_CLOSE) {
        closes++;
        if (bar_close_error && bar_trial && display_context.depth) {
            bar_close_error = FALSE; bar_failed_closes++; return EACCDN;
        }
        return E_OK;
    }
    if (graphics_error) return graphics_error;
    if (fn == ORACLE_OPEN) {
        ORACLE_WORKSTATION *ws = (void *)(uintptr_t)b;
        if (opens+1 >= (int)(sizeof(workstation)/sizeof(workstation[0]))) return ENSMEM;
        __builtin_memset(ws,0,sizeof(*ws));
        ws->handle = ++opens; ws->intout[0] = display_width-1; ws->intout[1] = display_height-1;
        ws->ptsout[1] = 4;
        ws->intout[13] = 256;
        ws->intout[3] = pixel_width; ws->intout[4] = pixel_height;
        workstation[ws->handle].line_type = 1;
        workstation[ws->handle].line_pattern = (WORD)0xffff;
        return E_OK;
    }
    if (a <= 0 || a >= sizeof(workstation)/sizeof(workstation[0])) return EACCDN;
    if (!nesting && !window_update && !(fn == ORACLE_DRAW && r->code == 38)) return EACCDN;
    if (fn == ORACLE_CLIP) {
        __builtin_memcpy(workstation[a].clip,(void *)(uintptr_t)c,8);
        return E_OK;
    }
    if (fn == ORACLE_LINE) {
        if (!animation_fail_after) return EACCDN;
        if (animation_fail_after > 0) animation_fail_after--;
        if (bar_line_error) return EACCDN;
        WORD *points = (void *)(uintptr_t)c;
        LONG i, x2, y2, dx, dy, sx, sy, error, twice;
        if (trace_animation) {
            if (workstation[a].line_type != 7) bad_line_type++;
            if ((UWORD)workstation[a].line_pattern == 0x5555 ||
                (UWORD)workstation[a].line_pattern == 0xaaaa) patterned_segments++;
            if (b == 2 && points[0] == corner_x && points[1] == corner_y+38 &&
                points[2] == corner_x && points[3] == corner_y) corner_vertical++;
            if (b == 2 && points[0] == corner_x && points[1] == corner_y &&
                points[2] == corner_x+corner_width && points[3] == corner_y) corner_horizontal++;
        }
        for (i = 1; i < (LONG)b; i++) {
            x = points[(i-1)*2]; y = points[(i-1)*2+1];
            x2 = points[i*2]; y2 = points[i*2+1];
            dx = __builtin_abs(x2-x); dy = -__builtin_abs(y2-y);
            sx = x < x2 ? 1 : -1; sy = y < y2 ? 1 : -1; error = dx+dy;
            for (;;) {
                if (x >= 0 && x < 160 && y >= 0 && y < 120 &&
                    x >= workstation[a].clip[0] && x <= workstation[a].clip[2] &&
                    y >= workstation[a].clip[1] && y <= workstation[a].clip[3])
                    {
                        if (workstation[a].mode == MD_XOR) pixels[y][x] ^= 15;
                        else pixels[y][x] = workstation[a].line;
                    }
                if (x == x2 && y == y2) break;
                twice = error*2;
                if (twice >= dy) { error += dy; x += sx; }
                if (twice <= dx) { error += dx; y += sy; }
            }
        }
        return E_OK;
    }
    if (fn != ORACLE_DRAW) return EINVFN;
    if (draw_error || (bar_line_error && bar_trial && r->code == 114 &&
                       r->ptsin[1] == bar_trial_height-1)) return EACCDN;
    /* Permit the box fill, then fail the next painting operation. Font and
     * attribute queries and snapshot restoration must still succeed. */
    if (popup_paint_failure && (r->code == 114 || r->code == 8) && popup_paints++ > 0) {
        popup_changed_before_failure = pixels[35][25] != 1;
        return EACCDN;
    }
    if (r->code == 8) {
        int i;
        for (i = r->nintin; i < (int)(sizeof(r->intin)/sizeof(r->intin[0])); i++) if (r->intin[i]) return EINVAL;
    }
    calls++;
    if (r->code == 102) out->intout[4] = screen_planes;
    else if (r->code == 38 || r->code == 12) {
        out->ptsout[0] = out->ptsout[2] = 8;
        out->ptsout[1] = 13; out->ptsout[3] = 16;
    } else if (r->code == 17) workstation[a].line = r->intin[0];
    else if (r->code == 32) workstation[a].mode = r->intin[0];
    else if (r->code == 15) workstation[a].line_type = r->intin[0];
    else if (r->code == 113) workstation[a].line_pattern = r->intin[0];
    else if (r->code == 25) workstation[a].color = r->intin[0];
    else if (r->code == 23) workstation[a].interior = r->intin[0];
    else if (r->code == 8) {
        const WORD *clip = workstation[a].clip;
        LONG left = r->ptsin[0], top = (LONG)r->ptsin[1]-13;
        WORD i;
        last_count = 0;
        if (top > clip[3] || top+15 < clip[1]) return E_OK;
        for (i = 0; i < r->nintin; i++, left += 8) {
            if (left > clip[2] || left+7 < clip[0]) continue;
            if (!last_count) { last_text_x = left; last_text_y = r->ptsin[1]; }
            last_text[last_count++] = r->intin[i];
        }
        if (last_count) texts++;
    } else if (r->code == 114) {
        for (y = r->ptsin[1]; y <= r->ptsin[3]; y++) for (x = r->ptsin[0]; x <= r->ptsin[2]; x++) {
            if (x < 0 || x >= 160 || y < 0 || y >= 120 || x < workstation[a].clip[0] || x > workstation[a].clip[2] ||
                y < workstation[a].clip[1] || y > workstation[a].clip[3]) continue;
            if (workstation[a].mode == MD_XOR) pixels[y][x] ^= 15;
            else pixels[y][x] = workstation[a].interior == FIS_HOLLOW ? WHITE : workstation[a].color;
        }
    }
    return E_OK;
}
int32_t aes_vdi_surface_create(int16_t width, int16_t height, uint32_t format, int *fd,
                               VDI_SURFACE **result)
{
    VDI_SURFACE *surface;
    if (width <= 0 || height <= 0 || layer_error) return EACCDN;
    surface = __builtin_malloc(sizeof(*surface));
    if (!surface) return ENSMEM;
    __builtin_memcpy(surface->pixels,render_pixels(),sizeof(surface->pixels));
    surface->fd = ++surface_fd;
    surface->refs = 1;
    surface->format = format;
    *fd = surface->fd;
    *result = surface;
    surface_count++;
    return E_OK;
}
void aes_vdi_surface_close(int fd) { (void)fd; }
void aes_vdi_surface_unmap(VDI_SURFACE *surface)
{
    if (surface && !--surface->refs) {
        surface_count--;
        __builtin_free(surface);
    }
}
short mt_graf_surface_handle(AESGLOBAL *global)
{
    AES_APP_CONTEXT *app;
    if (aes_application_session(global) < 0) return 0;
    app = aes_app_context(global);
    app->graphics.render_context = &display_context;
    app->graphics.surface_handle = 4095;
    return app->graphics.surface_handle;
}
void vdi_context_release(VDI_RENDER_CONTEXT *context) { (void)context; }
void vdi_context_reset(VDI_RENDER_CONTEXT *context)
{
    if (context && context->depth) __builtin_trap();
}
void vdi_context_revoke_surface(VDI_RENDER_CONTEXT *context, VDI_SURFACE *surface)
{
    unsigned i;
    if (context) for (i = 0; i < context->depth; i++)
        if (context->scope[i] == surface) __builtin_trap();
}
int32_t vdi_context_begin(VDI_RENDER_CONTEXT *context, VDI_SURFACE *surface,
                          int16_t x, int16_t y, const int16_t clip[4])
{
    (void)x; (void)y; (void)clip;
    if (!context || !surface || context->depth == 16) return EACCDN;
    if (surface->format != CDIS_INVERT_MASK_LE) scopes_opened++;
    surface->refs++;
    context->scope[context->depth++] = surface;
    return context->depth;
}
int32_t vdi_context_end(VDI_RENDER_CONTEXT *context, int32_t token)
{
    VDI_SURFACE *surface;
    if (!context || token <= 0 || (unsigned)token != context->depth) return EACCDN;
    surface = context->scope[--context->depth];
    if (surface->format != CDIS_INVERT_MASK_LE) scopes_closed++;
    aes_vdi_surface_unmap(surface);
    return E_OK;
}
short aes_vdi_open_child(short handle, short device[45], short sizes[12])
{
    ORACLE_WORKSTATION ws;
    if (!handle || raster_fixture(ORACLE_OPEN,0,(uintptr_t)&ws,0,0) != E_OK) return 0;
    __builtin_memcpy(device,ws.intout,sizeof(ws.intout));
    __builtin_memcpy(sizes,ws.ptsout,sizeof(ws.ptsout));
    return ws.handle;
}
int32_t aes_vdi_command(short handle, short opcode, short point_count, short int_count,
                        const short *points, const short *input, short *out, short *outpoints)
{
    ORACLE_DRAW_REQUEST request = {0};
    ORACLE_DRAW_RESULT result = {0};
    LONG rc;
    switch (opcode) {
    case 2: case 101: return raster_fixture(ORACLE_CLOSE,handle,0,0,0);
    case 6: return raster_fixture(ORACLE_LINE,handle,point_count,(uintptr_t)points,0);
    case 129: return raster_fixture(ORACLE_CLIP,handle,*input,(uintptr_t)points,0);
    }
    request.code = opcode;
    request.nintin = int_count;
    request.nptsin = point_count;
    if (int_count) __builtin_memcpy(request.intin,input,int_count*sizeof(short));
    if (point_count) __builtin_memcpy(request.ptsin,points,2*point_count*sizeof(short));
    rc = raster_fixture(ORACLE_DRAW,handle,(uintptr_t)&request,(uintptr_t)&result,0);
    if (out) __builtin_memcpy(out,result.intout,sizeof(result.intout));
    if (outpoints) __builtin_memcpy(outpoints,result.ptsout,sizeof(result.ptsout));
    return rc;
}
static WORD callback(PARMBLK *parameters)
{
    callbacks++; callback_parameters = *parameters;
    if (mutation_target) {
        if (mutation_kind == 0) mutation_target->ob_spec.free_string = mutation_text;
        else if (mutation_kind == 1) mutation_target->ob_spec.tedinfo->te_ptext = mutation_text;
        else mutation_target->ob_spec.tedinfo->te_ptmplt = mutation_text;
    }
    if (invalidate_global) session_error = EACCDN;
    return 0;
}
LONG gem_probe_cell(WORD handle, WORD *width, WORD *height)
{
    (void)handle; *width = 8; *height = 16;
    return E_OK;
}
int gem_probe_pixel(WORD handle, WORD x, WORD y)
{
    (void)handle;
    return render_pixels()[y][x];
}
/* Count ancestor searches independently of node visits. A flat tree should
 * need a constant number, rather than one scan of the remaining siblings
 * for every node. The empty clip isolates subtree admission from painting. */
static ULONG offset_scans;
void __real_ob_offset(OBJECT *tree, WORD object, WORD *x, WORD *y);
void __wrap_ob_offset(OBJECT *tree, WORD object, WORD *x, WORD *y)
{
    offset_scans++;
    __real_ob_offset(tree,object,x,y);
}
static int preflight_scaling(void)
{
    static OBJECT wide[4001];
    ULONG before;
    int count, i;
    for (count = 32; count <= 4000; count *= 5) {
        __builtin_memset(wide,0,sizeof(wide));
        wide[0].ob_next = -1; wide[0].ob_head = 1; wide[0].ob_tail = count;
        wide[0].ob_type = G_IBOX; wide[0].ob_width = 160; wide[0].ob_height = 120;
        for (i = 1; i <= count; i++) {
            wide[i].ob_head = wide[i].ob_tail = -1;
            wide[i].ob_next = i == count ? 0 : i+1;
            wide[i].ob_type = G_IBOX; wide[i].ob_width = wide[i].ob_height = 10;
        }
        before = offset_scans;
        VERIFY(objc_draw(wide,0,1,0,0,0,0) == 1);
        VERIFY(offset_scans-before <= 2);
    }
    return 0;
}
static int layout_failures(void)
{
    OBJECT root = { 0 }, saved;
    GRECT bounds = { 1,2,3,4 };
    int before = opens, released = releases;
    root.ob_next = root.ob_head = root.ob_tail = -1;
    root.ob_type = G_BOX; root.ob_spec.index = 0x1172;
    root.ob_x = 0x0203; root.ob_y = 0x0304; root.ob_width = 80; root.ob_height = 40;
    saved = root;
    display_error = EINVFN;
    VERIFY(rsrc_obfix(&root,0) == 0 && form_center_grect(&root,&bounds) == 0 && opens == before);
    display_error = EACCDN;
    VERIFY(rsrc_obfix(&root,0) == 0 && form_center_grect(&root,&bounds) == 0 && opens == before);
    display_error = E_OK; bad_layout_font = TRUE;
    VERIFY(rsrc_obfix(&root,0) == 0 && form_center_grect(&root,&bounds) == 0 && opens == before);
    bad_layout_font = FALSE; session_error = EACCDN;
    VERIFY(rsrc_obfix(&root,0) == 0 && form_center_grect(&root,&bounds) == 0 && opens == before);
    session_error = 0;
    VERIFY(!__builtin_memcmp(&root,&saved,sizeof(root)));
    VERIFY(bounds.g_x == 1 && bounds.g_y == 2 && bounds.g_w == 3 && bounds.g_h == 4);
    VERIFY(!nesting && releases == released);
    return 0;
}
static int form_interactions(void)
{
    OBJECT tree[4] = { { 0 } };
    USERBLK user;
    int i, before;
    WORD next;
    for (i = 0; i < 4; i++) {
        tree[i].ob_next = tree[i].ob_head = tree[i].ob_tail = -1;
        tree[i].ob_type = G_BOX; tree[i].ob_spec.index = 0x1172;
        tree[i].ob_width = 40; tree[i].ob_height = 40;
    }
    tree[0].ob_x = tree[0].ob_y = 10;
    for (i = 1; i < 4; i++) {
        tree[i].ob_x = tree[i].ob_y = 10;
        VERIFY(objc_add(tree,0,i) == 1);
    }
    /* Leave, re-enter, then release within the absolute child rectangle. */
    gesture_count = 3; gesture_at = 0;
    gesture[0].events = gesture[1].events = MU_M1;
    gesture[0].x = gesture[0].y = 70; gesture[0].buttons = 1;
    gesture[1].x = gesture[1].y = 30; gesture[1].buttons = 1;
    gesture[2].events = MU_BUTTON; gesture[2].x = gesture[2].y = 30; gesture[2].buttons = 0;
    VERIFY(graf_watchbox(tree,1,SELECTED,0) == 1 && tree[1].ob_state == SELECTED && gesture_at == 3);
    VERIFY(!mouse_nesting && !nesting && opens == closes && !bad_gesture);
    /* Simultaneous crossing and release must use the release position. */
    tree[1].ob_state = 0; gesture_count = 1; gesture_at = 0;
    gesture[0].events = MU_BUTTON|MU_M1; gesture[0].buttons = 0;
    gesture[0].x = gesture[0].y = 70;
    VERIFY(graf_watchbox(tree,1,SELECTED,0) == 0 && !tree[1].ob_state);
    tree[1].ob_state = 0; gesture_count = 2; gesture_at = 0;
    gesture[0].events = MU_M1; gesture[0].buttons = 1;
    gesture[1].events = MU_BUTTON|MU_M1; gesture[1].buttons = 0;
    gesture[1].x = gesture[1].y = 30;
    VERIFY(graf_watchbox(tree,1,SELECTED,0) == 1 && tree[1].ob_state == SELECTED);
    /* Nested ownership releases only the level acquired by this call. */
    gesture_count = gesture_at = 0; mouse_nesting = 1; before = mouse_releases;
    tree[1].ob_state = 0;
    VERIFY(graf_watchbox(tree,1,SELECTED,0) == 1 && mouse_nesting == 1 && mouse_releases == before+1);
    mouse_nesting = 0;
    /* Foreign BEG_UPDATE contention cannot retain our mouse grab while
     * waiting. Caller-owned mouse/display levels and window clips survive. */
    tree[1].ob_state = 0; foreign_display = TRUE; before = mouse_releases;
    VERIFY(graf_watchbox(tree,1,SELECTED,0) == 0 && !tree[1].ob_state);
    VERIFY(!mouse_nesting && mouse_releases == before+1 && !display_waits);
    tree[1].ob_flags = SELECTABLE; next = 99;
    VERIFY(form_button(tree,1,1,&next) == 0 && next == 99 && !mouse_nesting && !display_waits);
    mouse_nesting = 1;
    VERIFY(graf_watchbox(tree,1,SELECTED,0) == 0 && mouse_nesting == 1 && !display_waits);
    mouse_nesting = 0; foreign_display = FALSE;
    nesting = 1; tree[1].ob_state = 0;
    VERIFY(graf_watchbox(tree,1,SELECTED,0) == 1 && nesting == 1 && !mouse_nesting);
    nesting = 0; window_update = TRUE; tree[1].ob_state = 0; before = releases;
    VERIFY(graf_watchbox(tree,1,SELECTED,0) == 1 && window_update && releases == before && !nesting);
    window_update = FALSE;
    /* Callback mutation of the global array cannot strand mouse ownership. */
    tree[1].ob_type = G_USERDEF; tree[1].ob_spec.userblk = &user;
    user.ub_code = callback; user.ub_parm = 0; tree[1].ob_state = 0;
    invalidate_global = TRUE;
    VERIFY(graf_watchbox(tree,1,SELECTED,0) == 0 && !mouse_nesting && !nesting);
    invalidate_global = FALSE; session_error = 0;
    tree[1].ob_type = G_BOX; tree[1].ob_spec.index = 0x1172; tree[1].ob_state = 0;
    input_error = TRUE;
    VERIFY(graf_watchbox(tree,1,SELECTED,0) == 0 && !mouse_nesting && !nesting);
    input_error = FALSE; tree[1].ob_state = 0; graphics_error = EINVFN;
    VERIFY(graf_watchbox(tree,1,SELECTED,0) == 0 && !mouse_nesting);
    graphics_error = 0; mouse_error = TRUE; before = opens;
    VERIFY(graf_watchbox(tree,1,SELECTED,0) == 0 && opens == before && !mouse_nesting);
    mouse_error = FALSE;
    tree[1].ob_flags = SELECTABLE|RBUTTON;
    tree[2].ob_flags = SELECTABLE|RBUTTON; tree[2].ob_state = SELECTED;
    tree[3].ob_flags = SELECTABLE; tree[3].ob_state = SELECTED;
    VERIFY(form_button(tree,1,1,&next) == 1 && !next);
    VERIFY((tree[1].ob_state & SELECTED) && !(tree[2].ob_state & SELECTED) && (tree[3].ob_state & SELECTED));
    tree[1].ob_flags = SELECTABLE|EXIT; tree[1].ob_state = 0;
    VERIFY(form_button(tree,1,1,&next) == 0 && next == 1 && (tree[1].ob_state & SELECTED));
    tree[1].ob_state = 0; tree[1].ob_flags = SELECTABLE|TOUCHEXIT;
    VERIFY(form_button(tree,1,2,&next) == 0 && (UWORD)next == 0x8001);
    tree[1].ob_state = DISABLED; next = 99;
    VERIFY(form_button(tree,1,1,&next) == 0 && next == 1 && tree[1].ob_state == DISABLED);
    tree[1].ob_state = 0; tree[1].ob_flags = EDITABLE;
    graphics_error = EINVFN; before = opens;
    VERIFY(form_button(tree,1,1,&next) == 1 && next == 1 && opens == before);
    graphics_error = 0; tree[1].ob_flags = SELECTABLE; tree[1].ob_state = 0;
    input_error = TRUE; next = 99;
    VERIFY(form_button(tree,1,1,&next) == 0 && next == 99 && !mouse_nesting);
    input_error = FALSE;
    VERIFY(opens == closes && !nesting && !mouse_nesting && !bad_gesture);
    return 0;
}
static int frame_paint_checks(void)
{
    WM_FRAME_STATE state;
    GRECT border = { 20,20,100,80 };
    WORD saved[120][160], unselected[120][160];
    int x,y, changed = 0;
    __builtin_memcpy(saved,image,sizeof(image));
    VERIFY(aes_frame_prepare(&state,NAME|INFO,&border,"Title","Info",&aes_global));
    VERIFY(paint_test_frame(&state,0,FALSE));
    /* Frame clipping must not touch application work pixels or its neighbour. */
    for (y = 0; y < 120; y++) for (x = 0; x < 160; x++) {
        if (x < 20 || x >= 122 || y < 20 || y >= 102 ||
            (x >= 21 && x < 119 && y >= 62 && y < 99))
            VERIFY(image[y][x] == saved[y][x]);
        else if (image[y][x] != saved[y][x]) changed++;
    }
    VERIFY(changed > 100 && !nesting && opens == closes);
    VERIFY(aes_frame_prepare(&state,NAME|CLOSER|FULLER,&border,"Title","",&aes_global));
    VERIFY(aes_frame_control(&state,25,25) == W_CLOSER);
    /* 160-pixel mode reduces adjusted_width: the later title sibling
     * overlaps the closer at x=42 and must win the initial tree hit. */
    VERIFY(aes_frame_control(&state,42,25) == 0);
    VERIFY(aes_frame_control_inside(&state,W_CLOSER,42,25));
    VERIFY(!aes_frame_control_inside(&state,W_CLOSER,43,25));
    VERIFY(aes_frame_control(&state,65578,25) == 0);
    VERIFY(aes_frame_control(&state,110,25) == W_FULLER);
    VERIFY(aes_frame_control(&state,70,70) == 0);
    VERIFY(paint_test_frame(&state,W_CLOSER,FALSE));
    __builtin_memcpy(unselected,image,sizeof(image));
    VERIFY(paint_test_frame(&state,W_CLOSER,TRUE));
    changed = 0;
    for (y = 0; y < 120; y++) for (x = 0; x < 160; x++) {
        if (image[y][x] != unselected[y][x]) {
            VERIFY(x >= 20 && x < 43 && y >= 20 && y < 43);
            changed++;
        }
    }
    VERIFY(changed > 0 && !nesting && opens == closes);
    __builtin_memcpy(image,saved,sizeof(image));
    return 0;
}
static int move_paint_checks(void)
{
    WM_FRAME_STATE state;
    GRECT border = { 20,20,100,80 }, result = { 99,99,99,99 };
    WORD saved[120][160];
    int before;
    VERIFY(aes_frame_prepare(&state,NAME|MOVER,&border,"Mover","",&aes_global));
    VERIFY(aes_frame_control(&state,70,25) == W_NAME);
    __builtin_memcpy(saved,image,sizeof(image));
    move_records[0][0] = 70; move_records[0][1] = 60; move_records[0][2] = 1; move_records[0][3] = 0;
    move_records[1][0] = 90; move_records[1][1] = 80; move_records[1][2] = 0; move_records[1][3] = 1;
    move_count = move_at = move_waits = 0; move_test = trace_animation = TRUE;
    before = patterned_segments; bad_line_type = 0;
    VERIFY(aes_frame_move(99,&state,40,25,&result,&aes_global,FALSE));
    VERIFY(result.g_x == 70 && result.g_y == 75 && result.g_w == 100 && result.g_h == 80);
    VERIFY(move_waits == 1 && move_at == 2 && patterned_segments > before && !bad_line_type);
    VERIFY(!__builtin_memcmp(saved,image,sizeof(image)) && !nesting && opens == closes);
    move_error = ERANGE; result.g_x = 99;
    VERIFY(!aes_frame_move(99,&state,40,25,&result,&aes_global,FALSE) && result.g_x == 99);
    VERIFY(!__builtin_memcmp(saved,image,sizeof(image)) && !nesting && opens == closes);
    move_error = EACCDN;
    VERIFY(!aes_frame_move(99,&state,40,25,&result,&aes_global,FALSE));
    VERIFY(!__builtin_memcmp(saved,image,sizeof(image)) && !nesting && opens == closes);
    move_at = 0; move_count = 1; move_records[0][2] = 3;
    VERIFY(!aes_frame_move(99,&state,40,25,&result,&aes_global,FALSE));
    VERIFY(!__builtin_memcmp(saved,image,sizeof(image)) && !nesting && opens == closes);
    before = redraws; bar_line_error = TRUE;
    VERIFY(!aes_frame_move(99,&state,40,25,&result,&aes_global,FALSE));
    VERIFY(redraws > before && !nesting && opens == closes);
    VERIFY(!__builtin_memcmp(saved,image,sizeof(image)));
    bar_line_error = FALSE;
#if CONF_WITH_AES_OPAQUE_MOVES
    move_records[0][2] = 1;
    before = patterned_segments;
    move_count = move_at = move_waits = preview_count = 0;
    VERIFY(aes_frame_move(99,&state,40,25,&result,&aes_global,TRUE));
    VERIFY(move_waits == 1 && move_at == 2 && patterned_segments == before);
    VERIFY(preview_count == 3 && preview_calls[0][0] == 20 && preview_calls[0][1] == 20 &&
           preview_calls[0][2] == CUIS_MOVE_DRAG && preview_calls[1][0] == 50 &&
           preview_calls[1][1] == 55 && preview_calls[1][2] == CUIS_MOVE_DRAG &&
           preview_calls[2][0] == 70 && preview_calls[2][1] == 75 &&
           preview_calls[2][2] == CUIS_MOVE_RELEASE);
    VERIFY(result.g_x == 70 && result.g_y == 75);

    move_at = preview_count = 0;
    preview_update_error = EACCDN; /* The release raced the held-position update. */
    VERIFY(aes_frame_move(99,&state,40,25,&result,&aes_global,TRUE));
    VERIFY(move_at == 2 && preview_count == 3 && preview_calls[2][2] == CUIS_MOVE_RELEASE);
    preview_update_error = E_OK;

    move_at = preview_count = 0;
    preview_start_error = EACCDN;
    VERIFY(aes_frame_move(99,&state,40,25,&result,&aes_global,TRUE));
    VERIFY(move_at == 2 && preview_count == 1 && patterned_segments > before);
    preview_start_error = E_OK;

    move_at = preview_count = 0;
    move_error = ERANGE;
    VERIFY(!aes_frame_move(99,&state,40,25,&result,&aes_global,TRUE));
    VERIFY(move_at == 0 && preview_count == 2 && preview_calls[1][2] == CUIS_MOVE_CANCEL);
    move_count = preview_count = 0;
    preview_wait_error = TRUE;
    VERIFY(!aes_frame_move(99,&state,40,25,&result,&aes_global,TRUE));
    VERIFY(preview_count == 2 && preview_calls[1][2] == CUIS_MOVE_CANCEL);
    preview_wait_error = FALSE;
#endif
    move_test = trace_animation = FALSE;
    VERIFY(aes_frame_prepare(&state,NAME|CLOSER|FULLER|MOVER,&border,"Mover","",&aes_global));
    VERIFY(aes_frame_control(&state,42,25) == W_NAME);
    VERIFY(aes_frame_control(&state,25,25) == W_CLOSER);
    return 0;
}
static int size_paint_checks(void)
{
    WM_FRAME_STATE state;
    GRECT border = { 20,20,100,80 }, result = { 99,99,99,99 };
    WORD saved[120][160];
    int before;
    VERIFY(aes_frame_prepare(&state,NAME|SIZER,&border,"Sizer","",&aes_global));
    VERIFY(aes_frame_control(&state,110,90) == W_SIZER);
    __builtin_memcpy(saved,image,sizeof(image));
    move_records[0][0] = 70; move_records[0][1] = 60; move_records[0][2] = 1; move_records[0][3] = 0;
    move_records[1][0] = 90; move_records[1][1] = 80; move_records[1][2] = 0; move_records[1][3] = 1;
    move_count = move_at = move_waits = 0; move_test = trace_animation = TRUE;
    before = patterned_segments; bad_line_type = 0;
    VERIFY(aes_frame_size(99,&state,110,90,&result,&aes_global));
    VERIFY(result.g_x == 20 && result.g_y == 20 && result.g_w == 76 && result.g_h == 61);
    VERIFY(move_waits == 1 && move_at == 2 && patterned_segments >= before+32 && !bad_line_type);
    VERIFY(!__builtin_memcmp(saved,image,sizeof(image)) && !nesting && opens == closes);
    VERIFY(aes_frame_prepare(&state,NAME|SIZER,&result,"Sizer","",&aes_global));
    move_error = ERANGE; result.g_x = 99;
    VERIFY(!aes_frame_size(99,&state,110,90,&result,&aes_global) && result.g_x == 99);
    VERIFY(!__builtin_memcmp(saved,image,sizeof(image)) && !nesting && opens == closes);
    move_error = EACCDN;
    VERIFY(!aes_frame_size(99,&state,110,90,&result,&aes_global));
    VERIFY(!__builtin_memcmp(saved,image,sizeof(image)) && !nesting && opens == closes);
    before = redraws; bar_line_error = TRUE;
    VERIFY(!aes_frame_size(99,&state,110,90,&result,&aes_global));
    VERIFY(redraws > before && !nesting && opens == closes);
    bar_line_error = FALSE; move_test = trace_animation = FALSE;
    return 0;
}
static int size_frame_limits_checks(void)
{
    static const struct { UWORD kind; GRECT border; LONG x,y; } cases[] = {
        { NAME|SIZER, { -32120,30,32320,140 }, 639,160 },
        { NAME|SIZER, { 32600,30,100,140 }, 32767,160 },
        { NAME|SIZER, { 20,32600,200,100 }, 160,32767 },
        { NAME|CLOSER|FULLER|SIZER, { 20,30,200,140 }, 2147483647L,2147483647L },
        { SIZER, { -32766,-32766,100,100 }, 2147483647L,2147483647L },
        { NAME|FULLER|SIZER, { 32600,30,100,140 }, 32767,160 }
    };
    UWORD kinds[] = { SIZER,NAME|SIZER,NAME|INFO|SIZER };
    WM_FRAME_STATE state;
    WM_FRAME frame;
    GRECT start = { 20,20,100,100 }, proposed;
    WORD saved[120][160];
    LONG x,y,w,h;
    unsigned i;
    __builtin_memcpy(saved,image,sizeof(image));
    start.g_x = 20; start.g_y = 30; start.g_w = 100; start.g_h = 80;
    VERIFY(aes_frame_prepare(&state,NAME|SIZER,&start,"Title","",&aes_global));
    VERIFY(aes_frame_control(&state,97,87) == W_SIZER);
    VERIFY(aes_frame_control(&state,97,90) == W_SIZER);
    start.g_y = 20; start.g_h = 100;
    for (i = 0; i < sizeof(kinds)/sizeof(kinds[0]); i++) {
        VERIFY(wm_size_position(&start,kinds[i],-100,-100,8,16,19,19,160,120,&proposed));
        VERIFY(proposed.g_h == (i == 0 ? 23 : i == 1 ? 46 : 65));
        VERIFY(aes_frame_prepare(&state,kinds[i],&proposed,"Title","Info",&aes_global));
        wm_frame_init(&frame); wm_frame_build(frame.tree,&frame.name,&frame.info,&state);
        x = (LONG)frame.tree[ROOT].ob_x+frame.tree[W_DATA].ob_x+frame.tree[W_SIZER].ob_x;
        y = (LONG)frame.tree[ROOT].ob_y+frame.tree[W_DATA].ob_y+frame.tree[W_SIZER].ob_y;
        ob_3d_bounds(&frame.tree[W_SIZER],1,FALSE,&x,&y,&w,&h);
        VERIFY(x >= proposed.g_x && x+w <= (LONG)proposed.g_x+proposed.g_w);
        VERIFY(y >= proposed.g_y+frame.tree[W_DATA].ob_y && y+h <= (LONG)proposed.g_y+proposed.g_h);
        VERIFY(paint_test_frame(&state,W_SIZER,TRUE));
        proposed.g_h--;
        VERIFY(!aes_frame_prepare(&state,kinds[i],&proposed,"Title","Info",&aes_global));
    }
    for (i = 0; i < sizeof(cases)/sizeof(cases[0]); i++) {
        VERIFY(aes_frame_prepare(&state,cases[i].kind,&cases[i].border,"Title","Info",&aes_global));
        VERIFY(paint_test_frame(&state,W_SIZER,FALSE));
        VERIFY(wm_size_position(&cases[i].border,cases[i].kind,cases[i].x,cases[i].y,
                               8,16,19,19,160,120,&proposed));
        VERIFY(aes_frame_prepare(&state,cases[i].kind,&proposed,"Title","Info",&aes_global));
        VERIFY(paint_test_frame(&state,W_SIZER,FALSE));
        VERIFY(paint_test_frame(&state,W_SIZER,TRUE));
    }
    start.g_x = 0; start.g_y = 30; start.g_w = 32758; start.g_h = 140;
    VERIFY(aes_frame_prepare(&state,MOVER|SIZER,&start,"","",&aes_global));
    VERIFY(wm_move_position(&start,MOVER|SIZER,80,35,130,35,160,120,19,19,&proposed));
    VERIFY(proposed.g_x == 0 && proposed.g_y == 30 && proposed.g_w == start.g_w && proposed.g_h == start.g_h);
    VERIFY(aes_frame_prepare(&state,MOVER|SIZER,&proposed,"","",&aes_global));
    VERIFY(paint_test_frame(&state,W_SIZER,FALSE));
    VERIFY(paint_test_frame(&state,W_SIZER,TRUE));
    VERIFY(!nesting && opens == closes);
    __builtin_memcpy(image,saved,sizeof(image));
    return 0;
}
static int arrow_frame_checks(void)
{
    static const UWORD flags[] = { UPARROW,DNARROW,LFARROW,RTARROW };
    static const WORD objects[] = { W_UPARROW,W_DNARROW,W_LFARROW,W_RTARROW };
    static const WORD actions[] = { WA_UPLINE,WA_DNLINE,WA_LFLINE,WA_RTLINE };
    WM_FRAME_STATE state;
    WM_FRAME frame;
    WM_FRAME_LIMITS limits;
    GRECT border;
    WORD saved[120][160], modes[3][2] = { {320,200},{320,400},{640,400} };
    UWORD kind;
    unsigned mask, mode, i;
    LONG x,y;
    __builtin_memcpy(saved,image,sizeof(image));
    for (mode = 0; mode < 3; mode++) {
        display_width = modes[mode][0]; display_height = modes[mode][1];
        for (mask = 1; mask < 16; mask++) {
            kind = NAME|INFO|SIZER;
            for (i = 0; i < 4; i++) if (mask & (1U << i)) kind |= flags[i];
            VERIFY(wm_frame_limits(kind,20,30,19,19,display_width,display_height,&limits));
            border.g_x = 20; border.g_y = 30; border.g_w = limits.min_w; border.g_h = limits.min_h;
            VERIFY(aes_frame_prepare(&state,kind,&border,"Arrows","Info",&aes_global));
            VERIFY(paint_test_frame(&state,0,FALSE));
            wm_frame_init(&frame); wm_frame_build(frame.tree,&frame.name,&frame.info,&state);
            for (i = 0; i < 4; i++) if (mask & (1U << i)) {
                WORD object = objects[i], bar = i < 2 ? W_VBAR : W_HBAR;
                x = (LONG)border.g_x+frame.tree[W_DATA].ob_x+frame.tree[bar].ob_x+frame.tree[object].ob_x+9;
                y = (LONG)border.g_y+frame.tree[W_DATA].ob_y+frame.tree[bar].ob_y+frame.tree[object].ob_y+9;
                VERIFY(wm_arrow_action(aes_frame_control(&state,x,y)) == actions[i]);
            }
            VERIFY(paint_test_frame(&state,objects[mask & 1 ? 0 : mask & 2 ? 1 : mask & 4 ? 2 : 3],TRUE));
            border.g_w--;
            VERIFY(!aes_frame_prepare(&state,kind,&border,"Arrows","Info",&aes_global));
            border.g_w++; border.g_h--;
            VERIFY(!aes_frame_prepare(&state,kind,&border,"Arrows","Info",&aes_global));
        }
        /* Actual production preflight/painting at positive WORD endpoints,
         * with both bars and all fixed/relative arrow positions present. */
        kind = UPARROW|DNARROW|LFARROW|RTARROW;
        VERIFY(wm_frame_limits(kind,32600,32600,19,19,display_width,display_height,&limits));
        border.g_x = border.g_y = 32600; border.g_w = limits.max_w; border.g_h = limits.max_h;
        VERIFY(aes_frame_prepare(&state,kind,&border,"","",&aes_global));
        VERIFY(paint_test_frame(&state,W_RTARROW,TRUE));
    }
    VERIFY(wm_arrow_action(W_SIZER) == -1 && wm_arrow_action(W_VSLIDE) == -1 && wm_arrow_action(W_WORK) == -1);
    display_width = 160; display_height = 120;
    VERIFY(!nesting && opens == closes);
    __builtin_memcpy(image,saved,sizeof(image));
    return 0;
}
static int slider_paint_checks(void)
{
    WM_FRAME_STATE state;
    WM_FRAME_LIMITS limits;
    WM_SLIDER_GEOMETRY slider;
    GRECT border = { 20,20,120,95 }, result;
    WORD saved[120][160], value;
    WORD sizes[] = { -1,1,250,1000 }, positions[] = { 0,500,1000 };
    WORD mode, size, position;
    __builtin_memcpy(saved,image,sizeof(image));
    for (mode = 0; mode < 3; mode++) {
        display_width = mode < 2 ? 320 : 640; display_height = mode ? 400 : 200;
        for (size = 0; size < 4; size++) for (position = 0; position < 3; position++) {
            VERIFY(aes_frame_prepare(&state,NAME|HSLIDE|VSLIDE|SIZER,&border,"Sliders","",&aes_global));
            state.hslsiz = state.vslsiz = sizes[size]; state.hslide = state.vslide = positions[position];
            VERIFY(wm_slider_geometry(&state,W_HELEV,&slider));
            VERIFY(aes_frame_control(&state,slider.thumb.g_x+3,slider.thumb.g_y+3) == W_HELEV);
            VERIFY(paint_test_frame(&state,W_HELEV,TRUE));
            VERIFY(wm_slider_geometry(&state,W_VELEV,&slider));
            VERIFY(aes_frame_control(&state,slider.thumb.g_x+3,slider.thumb.g_y+3) == W_VELEV);
            VERIFY(paint_test_frame(&state,W_VELEV,TRUE));
        }
        VERIFY(wm_frame_limits(HSLIDE|VSLIDE,32600,32600,19,19,display_width,display_height,&limits));
        border.g_x = border.g_y = 32600; border.g_w = limits.max_w; border.g_h = limits.max_h;
        VERIFY(aes_frame_prepare(&state,HSLIDE|VSLIDE,&border,"","",&aes_global));
        state.hslsiz = state.vslsiz = 1000; state.hslide = state.vslide = 1000;
        VERIFY(paint_test_frame(&state,W_HELEV,TRUE));
        VERIFY(paint_test_frame(&state,W_VELEV,TRUE));
        border.g_x = border.g_y = 20; border.g_w = 120; border.g_h = 95;
    }
    display_width = 160; display_height = 120;
    VERIFY(wm_frame_limits(HSLIDE,-32000,20,19,19,160,120,&limits));
    border.g_x = -32000; border.g_y = 20; border.g_w = limits.max_w; border.g_h = 95;
    VERIFY(aes_frame_prepare(&state,HSLIDE,&border,"","",&aes_global));
    state.hslsiz = state.hslide = 1000;
    VERIFY(paint_test_frame(&state,W_HELEV,TRUE));
    VERIFY(wm_frame_limits(VSLIDE,20,-32000,19,19,160,120,&limits));
    border.g_x = 20; border.g_y = -32000; border.g_w = 120; border.g_h = limits.max_h;
    VERIFY(aes_frame_prepare(&state,VSLIDE,&border,"","",&aes_global));
    state.vslsiz = state.vslide = 1000;
    VERIFY(paint_test_frame(&state,W_VELEV,TRUE));
    border.g_x = border.g_y = 20; border.g_w = 120; border.g_h = 95;
    VERIFY(aes_frame_prepare(&state,NAME|HSLIDE|VSLIDE,&border,"Sliders","",&aes_global));
    VERIFY(wm_slider_geometry(&state,W_HELEV,&slider));
    move_records[0][0] = slider.thumb.g_x+10; move_records[0][1] = slider.thumb.g_y+3;
    move_records[0][2] = 1; move_records[0][3] = 0;
    move_records[1][0] = 200; move_records[1][1] = slider.thumb.g_y+3;
    move_records[1][2] = 0; move_records[1][3] = 1;
    move_count = move_at = move_waits = 0; move_test = trace_animation = TRUE;
    __builtin_memcpy(image,saved,sizeof(image));
    VERIFY(aes_frame_slide(99,&state,W_HELEV,slider.thumb.g_x+3,slider.thumb.g_y+3,&result,&aes_global));
    VERIFY(result.g_x == 1000 && !result.g_y && !result.g_w && !result.g_h && move_waits == 1);
    VERIFY(!__builtin_memcmp(image,saved,sizeof(image)) && !nesting && opens == closes);
    move_error = ERANGE; result.g_x = 99;
    VERIFY(!aes_frame_slide(99,&state,W_HELEV,slider.thumb.g_x+3,slider.thumb.g_y+3,&result,&aes_global) && result.g_x == 99);
    VERIFY(!__builtin_memcmp(image,saved,sizeof(image)) && !nesting && opens == closes);
    move_test = trace_animation = FALSE;
    VERIFY(wm_slider_position(&slider,0,0,0,0,&value,&result));
    return 0;
}
static int frame_metric_checks(void)
{
    WORD wbox = 99, hbox = 99, width = 99, height = 99;
    VERIFY(aes_frame_metrics(&wbox,&hbox,&width,&height,&aes_global) && wbox == 19 && hbox == 19);
    VERIFY(width == 160 && height == 120);
    pixel_height = 2;
    VERIFY(aes_frame_metrics(&wbox,&hbox,NULL,NULL,&aes_global) && wbox == 38 && hbox == 19);
    pixel_width = 3; pixel_height = 1;
    VERIFY(aes_frame_metrics(&wbox,&hbox,NULL,NULL,&aes_global) && wbox == 12 && hbox == 19);
    pixel_width = 0;
    VERIFY(!aes_frame_metrics(&wbox,&hbox,NULL,NULL,&aes_global) && wbox == 12 && hbox == 19);
    pixel_width = 1; pixel_height = 32767;
    VERIFY(!aes_frame_metrics(&wbox,&hbox,NULL,NULL,&aes_global) && wbox == 12 && hbox == 19);
    pixel_height = 1; display_error = EACCDN;
    VERIFY(!aes_frame_metrics(&wbox,&hbox,NULL,NULL,&aes_global) && wbox == 12 && hbox == 19);
    display_error = E_OK;
    VERIFY(opens == closes);
    return 0;
}
static int animation_checks(void)
{
    static const WORD aspects[3][3] = { { 1,1,38 }, { 1,2,76 }, { 3,1,24 } };
    int aspect, kind, damaged, pointer_releases, pixel, result, nested, rejected;
    static WORD original[120][160];
    __builtin_memcpy(original,image,sizeof(image));
    result = gem_box_animation_checks(0);
    if (result) __builtin_printf("box animation failure: %x\n",result);
    VERIFY(result == 0);
    VERIFY(!__builtin_memcmp(original,image,sizeof(image)));
    VERIFY(graf_mbox(4,4,20,30,60,40) == 1 && graf_growbox(20,30,4,4,0,0,120,80) == 1 &&
           graf_shrinkbox(20,30,4,4,0,0,120,80) == 1);
    VERIFY(!__builtin_memcmp(original,image,sizeof(image)));
    for (aspect = 0; aspect < 3; aspect++) for (kind = FMD_GROW; kind <= FMD_SHRINK; kind++) {
        pixel_width = aspects[aspect][0]; pixel_height = aspects[aspect][1];
        corner_width = aspects[aspect][2];
        corner_x = kind == FMD_GROW ? 58 : 0;
        corner_y = kind == FMD_GROW ? 38 : 0;
        corner_vertical = corner_horizontal = patterned_segments = bad_line_type = 0;
        trace_animation = TRUE;
        VERIFY(form_dial(kind,20,30,4,4,0,0,120,80) == 1);
        VERIFY(corner_vertical >= 2 && corner_horizontal >= 2);
        corner_vertical = corner_horizontal = 0;
        VERIFY((kind == FMD_GROW ? graf_growbox(20,30,4,4,0,0,120,80) :
                                  graf_shrinkbox(20,30,4,4,0,0,120,80)) == 1);
        trace_animation = FALSE;
        VERIFY(corner_vertical >= 2 && corner_horizontal >= 2);
        VERIFY(patterned_segments > 0 && !bad_line_type);
        VERIFY(opens == closes && !nesting);
    }
    pixel_width = 0;
    VERIFY(form_dial(FMD_GROW,20,30,4,4,0,0,120,80) == 0 && opens == closes && !nesting);
    pixel_width = 1; pixel_height = 0;
    VERIFY(form_dial(FMD_SHRINK,20,30,4,4,0,0,120,80) == 0 && opens == closes && !nesting);
    pixel_height = 1;
    VERIFY(graf_mbox(4,4,-20000,0,20000,0) == 0);
    VERIFY(graf_mbox(4,4,-32768,0,-32768,10) == 0);
    VERIFY(graf_growbox(0,0,1,1,32760,0,7,80) == 0);
    window_update = TRUE; damaged = opens;
    VERIFY(graf_growbox(20,30,4,4,0,0,120,80) == 0 && opens == damaged);
    window_update = FALSE;
    graphics_error = EACCDN;
    VERIFY(graf_mbox(4,4,20,30,60,40) == 0);
    graphics_error = E_OK;
    /* Fail after one XOR segment over the menu strip. Both window and
     * menu damage must be queued before the outer display scope is released. */
    damaged = redraws; pointer_releases = mouse_releases;
    bar_height = 19; bar_events = 0; pixel = image[0][21]; animation_fail_after = 1;
    VERIFY(graf_mbox(4,4,20,0,60,0) == 0);
    VERIFY(image[0][21] == pixel && !surface_count && redraws == damaged+1 && (bar_events & CUIS_SURFACE_DIRTY));
    animation_fail_after = -1; bar_height = bar_events = 0;
    for (kind = FMD_GROW; kind <= FMD_SHRINK; kind++) for (nested = 0; nested < 2; nested++) {
        if (nested) VERIFY(wind_update(BEG_UPDATE) == 1);
        damaged = redraws; rejected = unowned_redraws;
        bar_height = 19; bar_events = 0; animation_fail_after = 1;
        __builtin_memcpy(original,image,sizeof(image));
        VERIFY(form_dial(kind,20,0,4,4,0,0,120,80) == 0);
        VERIFY(!__builtin_memcmp(original,image,sizeof(image)) && !surface_count);
        VERIFY(redraws == damaged+1 && unowned_redraws == rejected && (bar_events & CUIS_SURFACE_DIRTY));
        VERIFY(nesting == nested && !frame_overlay_depth && opens == closes);
        animation_fail_after = -1; bar_height = bar_events = 0;
        if (nested) VERIFY(wind_update(END_UPDATE) == 1);
    }
    window_update = TRUE; damaged = opens;
    VERIFY(form_dial(FMD_GROW,20,0,4,4,0,0,120,80) == 0 && opens == damaged);
    window_update = FALSE;
    VERIFY(mouse_releases == pointer_releases && !nesting && !frame_overlay_depth && opens == closes);
    return 0;
}
void gem_form_input_stage(short stage) { (void)stage; }
static int modal_checks(void)
{
    OBJECT tree[2] = { { 0 } };
    int before;
    tree[0].ob_type = G_IBOX;
    tree[0].ob_next = tree[0].ob_head = tree[0].ob_tail = -1;
    tree[1].ob_type = G_BUTTON; tree[1].ob_flags = OF_SELECTABLE|OF_EXIT|OF_DEFAULT|OF_LASTOB;
    tree[1].ob_spec.free_string = "OK"; tree[1].ob_width = 32; tree[1].ob_height = 16;
    tree[1].ob_next = tree[1].ob_head = tree[1].ob_tail = -1;
    VERIFY(objc_add(tree,0,1) == 1);
    modal_keys[0] = 0x1e61; modal_keys[1] = 0x0332; modal_keys[2] = 0x1c0d; modal_keys[3] = 0x1c0d;
    modal_count = 4; modal_at = 0;
    scopes_opened = scopes_closed = 0;
    VERIFY(gem_form_interactive() == 0 && modal_at == 4);
    VERIFY(scopes_opened > 0 && scopes_opened == scopes_closed &&
           !surface_count && !keyboard_nesting && !nesting && !mouse_nesting);
    /* An alert must leave every saved background pixel unchanged. */
    __builtin_memset(image,0x0202,sizeof(image));
    modal_count = 1; modal_at = 0; modal_keys[0] = 0x1c0d;
    VERIFY(form_alert(1,"[1][Look||here][OK]") == 1 && modal_at == 1);
    for (before = 0; before < 120*160; before++) VERIFY(((WORD *)image)[before] == 0x0202);
    modal_at = 0; modal_count = 1;
    VERIFY(form_error(2) == 0 && modal_at == 1);
    keyboard_error = TRUE; before = releases;
    VERIFY(form_do(tree,0) == 0 && releases == before+1 && !nesting && !mouse_nesting && !keyboard_nesting);
    keyboard_error = FALSE; input_error = TRUE;
    VERIFY(form_do(tree,0) == 0 && !nesting && !mouse_nesting && !keyboard_nesting);
    input_error = FALSE; layer_error = TRUE;
    VERIFY(form_alert(1,"[0][Error][OK]") == 0 && !nesting && !mouse_nesting && !keyboard_nesting);
    layer_error = FALSE;
    return 0;
}
static void tracking_events(WORD x, WORD y)
{
    tracking_mode = TRUE; tracking_stale = FALSE; tracking_buttons = 1;
    gesture_at = 0; gesture_count = 2;
    mouse_x = mouse_y = 50;
    gesture[0].events = MU_M1; gesture[0].x = x; gesture[0].y = y; gesture[0].buttons = 1;
    gesture[1] = gesture[0]; gesture[1].events = MU_BUTTON; gesture[1].buttons = 0;
}
static int tracking_checks(void)
{
    OBJECT tree[2] = { { 0 } };
    WORD x,y,rx = -1,ry = -1;
    int damaged, display_releases, pointer_releases;
    VERIFY(OF_FL3DMASK == 0x600);
    VERIFY((OF_FL3DIND & OF_FL3DMASK) == OF_FL3DIND);
    VERIFY((OF_FL3DBAK & OF_FL3DMASK) == OF_FL3DBAK);
    VERIFY((OF_FL3DACT & OF_FL3DMASK) == OF_FL3DACT);
    for (y = 0; y < 120; y++) for (x = 0; x < 160; x++) image[y][x] = (x+y)&15;
    tracking_events(80,70);
    VERIFY(graf_rubberbox(10,10,5,5,&rx,&ry) == 1 && rx == 71 && ry == 61);
    tracking_events(150,110);
    VERIFY(mt_graf_dragbox(20,20,40,40,0,0,100,90,&rx,&ry,&aes_global) == 1 && rx == 80 && ry == 70);
    for (y = 0; y < 120; y++) for (x = 0; x < 160; x++) VERIFY(image[y][x] == ((x+y)&15));
    tree[0].ob_head = tree[0].ob_tail = 1; tree[0].ob_next = NIL;
    tree[0].ob_x = tree[0].ob_y = 20; tree[0].ob_width = 100; tree[0].ob_height = 60; tree[0].ob_type = G_BOX;
    tree[1].ob_next = 0; tree[1].ob_head = tree[1].ob_tail = NIL;
    tree[1].ob_width = tree[1].ob_height = 20; tree[1].ob_flags = LASTOB; tree[1].ob_type = G_BOX;
    tracking_events(90,50);
    VERIFY(graf_slidebox(tree,0,1,0) == 500 && !tree[1].ob_x && !tree[1].ob_y);
    tree[1].ob_flags |= FL3DACT;
    tracking_events(90,50);
    VERIFY(mt_graf_slidebox(tree,0,1,0,&aes_global) == 526);
    tree[1].ob_flags = LASTOB; tree[1].ob_width = 100;
    tracking_events(90,50);
    VERIFY(graf_slidebox(tree,0,1,0) == 0 && gesture_at == 2);
    tree[1].ob_width = 20;
    tracking_events(90,50); tree[1].ob_next = 1;
    VERIFY(graf_slidebox(tree,0,1,0) == 0 && !gesture_at);
    tree[1].ob_next = 0;
    allocation_error = TRUE;
    VERIFY(graf_slidebox(tree,0,1,0) == 0 && !gesture_at);
    allocation_error = FALSE;
    tracking_events(80,70); nesting = mouse_nesting = 1;
    VERIFY(graf_rubberbox(10,10,0,0,&rx,&ry) == 1 && nesting == 1 && mouse_nesting == 1);
    nesting = mouse_nesting = 0;
    tracking_events(80,70); tracking_stale = TRUE;
    gesture[2] = gesture[1]; gesture[1] = gesture[0];
    gesture[0].events = MU_BUTTON; gesture[0].buttons = 0;
    gesture[0].x = 5; gesture[0].y = 5; gesture_count = 3;
    VERIFY(graf_dragbox(20,20,40,40,0,0,100,90,&rx,&ry) == 1 && rx == 70 && ry == 60 && gesture_at == 3);
    rx = ry = -1;
    tracking_events(80,70); input_error = TRUE;
    VERIFY(graf_dragbox(20,20,40,40,0,0,100,90,&rx,&ry) == 0 && rx == -1 && ry == -1);
    input_error = FALSE;
    /* Fail after painting over our own menu strip. The overlay must retire
     * without altering its backdrop, with the recovery notice still sent. */
    bar_height = 19; bar_events = 0; damaged = redraws;
    tracking_events(80,70); input_error = TRUE;
    VERIFY(image[0][1] == 1);
    VERIFY(graf_rubberbox(0,0,10,10,&rx,&ry) == 0 && rx == -1 && ry == -1);
    VERIFY(image[0][1] == 1 && !surface_count && (bar_events & CUIS_SURFACE_DIRTY) && redraws == damaged+1);
    VERIFY(!nesting && !mouse_nesting && opens == closes);
    input_error = FALSE; bar_height = bar_events = 0;
    tracking_events(80,70); mouse_error = TRUE;
    VERIFY(graf_rubberbox(10,10,5,5,&rx,&ry) == 0 && rx == -1 && ry == -1);
    mouse_error = FALSE;
    VERIFY(graf_dragbox(0,20,0,0,0,0,100,90,&rx,&ry) == 0);
    /* Oversized public drag boxes cannot fit. Reject before acquiring any
     * ownership or drawing, with caller outputs and input history untouched. */
    tracking_events(80,70); damaged = opens;
    display_releases = releases; pointer_releases = mouse_releases;
    VERIFY(graf_dragbox(100,20,0,0,0,0,50,90,&rx,&ry) == 0 && rx == -1 && ry == -1);
    VERIFY(mt_graf_dragbox(20,100,0,0,0,0,100,90,&rx,&ry,&aes_global) == 0 && rx == -1 && ry == -1);
    VERIFY(opens == damaged && !gesture_at && !nesting && !mouse_nesting && !frame_overlay_depth);
    VERIFY(releases == display_releases && mouse_releases == pointer_releases);
    tracking_events(80,70);
    VERIFY(graf_dragbox(100,90,0,0,0,0,100,90,&rx,&ry) == 1 && rx == 0 && ry == 0);
    /* The initial wide offset fits a WORD. Subsequent motion exceeds that
     * offset range, but the constrained box still fits at the same origin. */
    tracking_events(10,10); mouse_x = mouse_y = 0; damaged = redraws;
    VERIFY(graf_dragbox(32767,20,-32760,0,-32760,0,32767,20,&rx,&ry) == 1);
    VERIFY(rx == -32760 && ry == 0 && gesture_at == 2 && redraws == damaged);
    tree[0].ob_x = -32760; tree[0].ob_y = 0;
    tree[0].ob_width = tree[1].ob_width = 32767;
    tree[0].ob_height = tree[1].ob_height = 20;
    tracking_events(10,10); mouse_x = mouse_y = 0;
    VERIFY(graf_slidebox(tree,0,1,0) == 0 && gesture_at == 2 && redraws == damaged);
    /* Exercise the release branch without a preceding motion wakeup too. */
    tracking_events(10,10); mouse_x = mouse_y = 0;
    gesture[0] = gesture[1]; gesture_count = 1;
    VERIFY(graf_dragbox(32767,20,-32760,0,-32760,0,32767,20,&rx,&ry) == 1);
    VERIFY(rx == -32760 && ry == 0 && gesture_at == 1 && redraws == damaged);
    /* Initial offsets and continuously growing rubber sizes remain checked. */
    tracking_events(10,10); mouse_x = 10; mouse_y = 0; rx = ry = -1;
    VERIFY(graf_dragbox(32767,20,-32760,0,-32760,0,32767,20,&rx,&ry) == 0 && !gesture_at);
    VERIFY(rx == -1 && ry == -1);
    tracking_events(10,10); mouse_x = mouse_y = 0;
    VERIFY(graf_rubberbox(-32760,0,1,1,&rx,&ry) == 0 && rx == -1 && ry == -1);
    VERIFY(!nesting && !mouse_nesting && opens == closes && !bad_overlay_scope && !frame_overlay_depth);
    tracking_mode = FALSE; gesture_count = gesture_at = 0;
    mouse_x = mouse_y = 50;
    __builtin_memset(image,0,sizeof(image));
    return 0;
}

static int desktop_drawing_checks(void)
{
    OBJECT tree = { NIL,NIL,NIL,G_BOX,LASTOB,NORMAL,{0x1173},0,0,160,120 };
    VDI_SURFACE *retained;
    WORD x, y, saved[120][160];
    int before;
    __builtin_memcpy(saved,image,sizeof(saved));
    VERIFY(aes_desktop_set(&tree,0,&aes_global) == 1 && !nesting);
    VERIFY(aes_desktop_dispatch(&aes_global) == E_OK && !nesting && background_state == 1);
    retained = aes_app_context(&aes_global)->desktop.surface;
    VERIFY(retained && surface_count == 1);
    for (y = 0; y < 120; y++) for (x = 0; x < 160; x++)
        VERIFY(retained->pixels[y][x] == 3 && image[y][x] == saved[y][x]);
    background_state |= 2; draw_error = TRUE;
    VERIFY(aes_desktop_dispatch(&aes_global) == EACCDN && background_state == 3 && !nesting);
    draw_error = FALSE;
    VERIFY(aes_desktop_dispatch(&aes_global) == E_OK && background_state == 1 && !nesting);
    background_state |= 2; layer_error = TRUE; display_width = 159;
    VERIFY(aes_desktop_dispatch(&aes_global) == EACCDN && background_state == 3 && !nesting);
    VERIFY(aes_app_context(&aes_global)->desktop.surface == retained && surface_count == 1);
    layer_error = FALSE; display_width = 160;
    before = calls;
    VERIFY(aes_frames_suspend(&aes_global));
    VERIFY(aes_desktop_dispatch(&aes_global) == E_OK && background_state == 3 && calls == before);
    aes_frames_resume(&aes_global);
    foreign_display = TRUE;
    VERIFY(aes_desktop_dispatch(&aes_global) == EAGAIN && background_state == 3 && !nesting);
    foreign_display = FALSE;
    VERIFY(aes_desktop_dispatch(&aes_global) == E_OK && background_state == 1);
    aes_desktop_reset(&aes_global); background_state = 0;
    VERIFY(!surface_count && !__builtin_memcmp(saved,image,sizeof(saved)));
    return 0;
}

static AESGLOBAL *style_target;
static WORD nested_style, nested_style_result;
static WORD style_callback(PARMBLK *parameters)
{
    (void)parameters;
    nested_style_result = mt_objc_sysvar(SV_SET,ACTBUTCOL,nested_style,0,NULL,NULL,style_target);
    return 0;
}
static int style_context_checks(void)
{
    AES_APP_CONTEXT context = {0};
    AESGLOBAL independent = {0}, alias = {0};
    WORD original, other, changed, value;
    USERBLK user = {style_callback,0};
    OBJECT object = {NIL,NIL,NIL,G_USERDEF,LASTOB,NORMAL,{0},0,0,16,16};
    independent.ap_3resv = &context;
    alias.ap_3resv = aes_global.ap_3resv;
    alias.ap_id = aes_global.ap_id;
    VERIFY(objc_sysvar(SV_INQUIRE,ACTBUTCOL,0,0,&original,NULL));
    VERIFY(mt_objc_sysvar(SV_INQUIRE,ACTBUTCOL,0,0,&other,NULL,&independent));
    changed = other == 0 ? 1 : 0;
    VERIFY(objc_sysvar(SV_SET,ACTBUTCOL,changed,0,NULL,NULL));
    VERIFY(mt_objc_sysvar(SV_INQUIRE,ACTBUTCOL,0,0,&value,NULL,&independent) && value == other);
    VERIFY(mt_objc_sysvar(SV_INQUIRE,ACTBUTCOL,0,0,&value,NULL,&alias) && value == changed);
    style_target = &independent; nested_style = changed == 0 ? 1 : 0; nested_style_result = 0;
    object.ob_spec.userblk = &user;
    VERIFY(objc_draw(&object,0,0,0,0,16,16) && nested_style_result);
    VERIFY(mt_objc_sysvar(SV_INQUIRE,ACTBUTCOL,0,0,&value,NULL,&independent) && value == nested_style);
    VERIFY(objc_sysvar(SV_INQUIRE,ACTBUTCOL,0,0,&value,NULL) && value == changed);
    style_target = NULL;
    VERIFY(objc_sysvar(SV_SET,ACTBUTCOL,original,0,NULL,NULL));
    return 0;
}

static AESGLOBAL *menu_target;
static OBJECT *nested_menu;
static WORD nested_menu_result;
static WORD menu_callback(PARMBLK *parameters)
{
    (void)parameters;
    nested_menu_result = mt_menu_bar(nested_menu,MENU_INSTALL,menu_target);
    return 0;
}
static int menu_context_checks(void)
{
    AES_APP_CONTEXT context = { 0 }, *first = aes_app_context(&aes_global);
    AESGLOBAL second = { 0 }, alias = aes_global;
    OBJECT other[10], object = { NIL,NIL,NIL,G_USERDEF,LASTOB,NORMAL,{0},0,0,16,16 };
    OBJECT *original;
    MENU_BAR_ENTRY *entries;
    USERBLK user = { menu_callback,0 };
    int before;
    second.ap_3resv = &context;
    VERIFY(!aes_menu_registered(&aes_global) && !aes_menu_registered(&second));
    VERIFY(gem_menubar_install(0,2));
    original = first->menu.tree; entries = first->menu.entries;
    VERIFY(aes_menu_registered(&alias) && !aes_menu_registered(&second));
    __builtin_memcpy(other,original,sizeof(other));
    other[1].ob_spec.index = 0x1173;
    first->menu.busy = TRUE;
    VERIFY(!mt_menu_bar(other,MENU_INSTALL,&alias));
    menu_target = &second; nested_menu = other; nested_menu_result = 0;
    object.ob_spec.userblk = &user;
    VERIFY(objc_draw(&object,0,0,0,0,16,16) && nested_menu_result);
    menu_target = NULL; nested_menu = NULL;
    VERIFY(first->menu.tree == original && first->menu.entries == entries && first->menu.busy);
    VERIFY(context.menu.tree == other && context.menu.entries != entries && !context.menu.busy);
    first->menu.busy = FALSE;
    first->menu.pending = TRUE; first->menu.message[0] = MN_SELECTED; first->menu.message[3] = 31;
    VERIFY(!aes_menu_listening(&alias) && aes_menu_listening(&second));
    bar_mode = TRUE; before = bar_writes;
    VERIFY(aes_menu_flush(&second) == E_OK && bar_writes == before && first->menu.pending);
    context.menu.pending = TRUE; context.menu.message[0] = MN_SELECTED; context.menu.message[3] = 42;
    VERIFY(aes_menu_flush(&second) == E_OK && bar_writes == before+1 && bar_message[3] == 42);
    VERIFY(first->menu.pending && !context.menu.pending && !aes_menu_listening(&alias));
    release_error = TRUE;
    aes_menu_reset(&alias);
    VERIFY(!aes_menu_registered(&aes_global) && aes_menu_registered(&second));
    VERIFY(first->resources.discarded_allocations && context.menu.tree == other);
    release_error = FALSE;
    VERIFY(aes_resources_reset(&aes_global) && aes_menu_registered(&second));
    VERIFY(mt_menu_bar(NULL,MENU_REMOVE,&second) && !aes_menu_registered(&second));
    VERIFY(aes_resources_reset(&second) && !bar_height && !nesting && !mouse_nesting);
    bar_mode = bar_stream = FALSE;
    return 0;
}

static BOOL nested_bounds_rejected;
static WORD nested_bounds_callback(PARMBLK *parameters)
{
    FORM_CONTEXT call = { 0 };
    OBJECT bad = { NIL,NIL,NIL,G_BOX,LASTOB|FL3DACT,OUTLINED,{0x00001100L},-32768,-32768,16,16 };
    GRECT rect;
    (void)parameters;
    call.ok = TRUE;
    aes_form_rect(&call,&bad,0,&rect);
    nested_bounds_rejected = !call.ok && !rect.g_w && !rect.g_h;
    return 0;
}
static int nested_bounds_checks(void)
{
    USERBLK user = { nested_bounds_callback,0 };
    OBJECT object = { NIL,NIL,NIL,G_USERDEF,LASTOB,NORMAL,{0},0,0,16,16 };
    object.ob_spec.userblk = &user; nested_bounds_rejected = FALSE;
    VERIFY(objc_draw(&object,0,0,0,0,16,16) && nested_bounds_rejected);
    return 0;
}

int main(void)
{
    AES_APP_CONTEXT context = {0};
    OBJECT tree[4] = { { 0 } }, large = { 0 }, labels[3] = { { 0 } };
    WORD x,y;
    int before, axis, style;
    OBSPEC indirect;
    TEDINFO ted = { 0 };
    USERBLK user;
    TEDINFO changed = { 0 };
    char raw[] = "AB", pattern[] = "__.__", big[258];
    aes_global = (AESGLOBAL){ 0 };
    aes_global.ap_3resv = &context;
    context.windows.redraw_scopes = 1; /* A mapped root for the painter oracle. */
    (void)mt_graf_surface_handle(&aes_global);
    VERIFY(tracking_checks() == 0);
    VERIFY(frame_metric_checks() == 0);
    VERIFY(frame_paint_checks() == 0);
    VERIFY(move_paint_checks() == 0);
    VERIFY(size_paint_checks() == 0);
    VERIFY(size_frame_limits_checks() == 0);
    VERIFY(arrow_frame_checks() == 0);
    VERIFY(slider_paint_checks() == 0);
    tree[0].ob_next = -1; tree[0].ob_head = 1; tree[0].ob_tail = 3;
    tree[0].ob_type = G_BOX; tree[0].ob_spec.index = 0x1100;
    tree[0].ob_x = 10; tree[0].ob_y = 12; tree[0].ob_width = 100; tree[0].ob_height = 80;
    for (x = 1; x < 4; x++) {
        tree[x].ob_head = tree[x].ob_tail = -1; tree[x].ob_next = x == 3 ? 0 : x+1;
        tree[x].ob_type = G_BOX; tree[x].ob_spec.index = 0x1172;
        tree[x].ob_x = 5; tree[x].ob_y = 6; tree[x].ob_width = tree[x].ob_height = 20;
    }
    tree[3].ob_type = G_ICON; tree[3].ob_flags = HIDETREE;
    VERIFY(objc_draw(tree,0,1,20,20,10,10) == 1 && opens == closes && !nesting);
    for (y = 0; y < 120; y++) for (x = 0; x < 160; x++)
        VERIFY(image[y][x] == (x >= 20 && x < 30 && y >= 20 && y < 30 ? RED : WHITE));
    tree[3].ob_type = G_TEXT; tree[3].ob_spec.tedinfo = NULL;
    VERIFY(objc_draw(tree,0,1,0,0,160,120) == 1);
    tree[3].ob_flags |= INDIRECT; tree[3].ob_spec.indirect = NULL;
    VERIFY(objc_draw(tree,0,1,0,0,160,120) == 1);
    VERIFY(objc_draw(tree,3,0,0,0,160,120) == 1);
    tree[3].ob_type = G_ICON; tree[3].ob_flags = HIDETREE;
    /* Restore the original clip's backdrop for selection round trips. */
    __builtin_memset(image,0,sizeof(image));
    VERIFY(objc_draw(tree,0,1,20,20,10,10) == 1);
    VERIFY(objc_change(tree,1,99,0,0,160,120,SELECTED,1) == 1 && tree[1].ob_state == SELECTED);
    VERIFY(image[20][20] == (RED ^ 15));
    VERIFY(objc_change(tree,1,0,0,0,160,120,0,1) == 1 && image[20][20] == RED);
    tree[2].ob_type = G_IBOX;
    before = image[32][32];
    VERIFY(objc_change(tree,2,0,0,0,160,120,SELECTED,1) == 1 && image[32][32] == (before ^ 15));
    VERIFY(objc_change(tree,2,0,0,0,160,120,CHECKED,1) == 1 && image[32][32] == before);
    tree[2].ob_state = 0;
    window_update = TRUE; before = releases;
    VERIFY(objc_draw(tree,1,0,0,0,160,120) == 1 && !nesting && releases == before);
    VERIFY(objc_change(tree,1,0,0,0,160,120,SELECTED,1) == 1 && !nesting && releases == before);
    VERIFY(objc_change(tree,1,0,0,0,160,120,0,1) == 1 && !nesting && releases == before);
    graphics_error = EINVFN;
    VERIFY(objc_draw(tree,1,0,0,0,160,120) == 0 && releases == before);
    graphics_error = 0; draw_error = TRUE;
    VERIFY(objc_change(tree,1,0,0,0,160,120,SELECTED,1) == 0 && !tree[1].ob_state && releases == before);
    draw_error = FALSE; window_update = FALSE;
    before = opens;
    VERIFY(mt_objc_change(tree,1,0,0,0,160,120,DISABLED,0,NULL) == 1 && opens == before);
    tree[1].ob_state = 0;
    session_error = EACCDN;
    VERIFY(objc_change(tree,1,0,0,0,160,120,SELECTED,1) == 0 && !tree[1].ob_state);
    session_error = 0; graphics_error = EINVFN;
    VERIFY(objc_draw(tree,0,1,0,0,160,120) == 0 && !nesting); graphics_error = 0;
    before = opens;
    VERIFY(mt_objc_change(tree,3,0,0,0,160,120,SELECTED,1,NULL) == 1 && opens == before);
    tree[3].ob_state = 0;
    draw_error = TRUE; before = opens;
    VERIFY(objc_draw(tree,0,1,0,0,160,120) == 0 && opens == before+1 && opens == closes && !nesting);
    draw_error = FALSE;
    tree[3].ob_flags = 0; before = opens;
    VERIFY(objc_draw(tree,0,1,0,0,160,120) == 0 && opens == before);
    tree[3].ob_flags = HIDETREE;
    VERIFY(objc_draw(tree,0,0,0,0,160,120) == 1 && image[20][20] == WHITE);
    indirect.index = 0x1174; tree[1].ob_flags = INDIRECT; tree[1].ob_spec.indirect = &indirect;
    VERIFY(mt_objc_draw(tree,1,0,0,0,160,120,&aes_global) == 1 && image[20][20] == BLUE);
    tree[1].ob_width = 80;
    tree[1].ob_flags = 0; tree[1].ob_type = G_FTEXT; tree[1].ob_spec.tedinfo = &ted;
    ted.te_ptext = raw; ted.te_ptmplt = pattern; ted.te_font = IBM; ted.te_color = 0x1100;
    VERIFY(objc_draw(tree,1,0,0,0,160,120) == 1 && last_count == 5);
    VERIFY(last_text[0] == 'A' && last_text[1] == 'B' && last_text[2] == '.' && last_text[3] == '_');
    ted.te_just = 1;
    VERIFY(objc_draw(tree,1,0,0,0,160,120) == 1 && last_text[0] == '_' && last_text[3] == 'A' && last_text[4] == 'B');
    __builtin_memset(big,'_',257); big[257] = 0; ted.te_ptmplt = big; before = opens;
    VERIFY(objc_draw(tree,1,0,0,0,160,120) == 0 && opens == before);
    tree[1].ob_width = 20;
    tree[1].ob_type = G_USERDEF; tree[1].ob_spec.userblk = &user;
    user.ub_code = callback; user.ub_parm = 123;
    VERIFY(objc_draw(tree,1,0,20,20,10,10) == 1 && callback_parameters.pb_tree == tree);
    VERIFY(callback_parameters.pb_obj == 1 && callback_parameters.pb_x == 15 && callback_parameters.pb_y == 18 &&
           callback_parameters.pb_xc == 20 && callback_parameters.pb_wc == 10 && callback_parameters.pb_parm == 123);
    invalidate_global = TRUE;
    VERIFY(mt_objc_change(tree,1,0,20,20,10,10,DISABLED,1,&aes_global) == 1 && !nesting);
    session_error = 0; invalidate_global = FALSE;
    VERIFY(callback_parameters.pb_prevstate == 0 && callback_parameters.pb_currstate == DISABLED);
    before = callbacks;
    VERIFY(objc_draw(tree,1,0,100,100,10,10) == 1 && callbacks == (ULONG)before);
    before = opens;
    VERIFY(objc_draw(tree,0,-1,0,0,160,120) == 0 && objc_draw(tree,0,MAX_DEPTH+1,0,0,160,120) == 0);
    VERIFY(objc_draw(tree,0,1,0,0,0,120) == 1 && opens == before);
    VERIFY(objc_change(tree,2,0,0,0,0,0,DISABLED,1) == 1 && tree[2].ob_state == DISABLED);
    VERIFY(objc_change(tree,2,0,200,200,10,10,CROSSED,1) == 1 && tree[2].ob_state == CROSSED);
    large.ob_next = large.ob_head = large.ob_tail = -1;
    large.ob_x = large.ob_y = 10; large.ob_width = 10000; large.ob_height = 20;
    large.ob_type = G_BOX; large.ob_spec.index = 0x1172;
    __builtin_memset(image,0,sizeof(image));
    VERIFY(objc_draw(&large,0,0,0,0,160,120) == 1);
    VERIFY(image[10][159] == RED && image[29][159] == RED && image[30][159] == WHITE);
    large.ob_type = G_IBOX; large.ob_spec.index = 0x11100;
    __builtin_memset(image,0,sizeof(image));
    VERIFY(objc_draw(&large,0,0,0,0,160,120) == 1);
    VERIFY(image[10][159] == BLACK && image[29][159] == BLACK && image[20][10] == BLACK);
    VERIFY(image[20][159] == WHITE && image[20][11] == WHITE);
    large.ob_width = 20; large.ob_height = 10000;
    __builtin_memset(image,0,sizeof(image));
    VERIFY(objc_draw(&large,0,0,0,0,160,120) == 1);
    VERIFY(image[119][10] == BLACK && image[119][29] == BLACK && image[10][20] == BLACK);
    VERIFY(image[119][20] == WHITE);
    large.ob_type = G_BOX; large.ob_spec.index = 0x1172;
    large.ob_width = 32767; large.ob_height = 20;
    __builtin_memset(image,0,sizeof(image));
    VERIFY(objc_draw(&large,0,0,0,0,160,120) == 1 && image[20][159] == RED);
    large.ob_width = 20; large.ob_height = 32767;
    VERIFY(objc_draw(&large,0,0,0,0,160,120) == 1 && image[119][20] == RED);
    for (axis = 0; axis < 2; axis++) for (style = 0; style < 5; style++) {
        large.ob_width = axis ? 20 : 32767; large.ob_height = axis ? 32767 : 20;
        large.ob_state = style == 2 ? OUTLINED : style == 3 ? CROSSED : style == 4 ? SHADOWED : 0;
        large.ob_spec.index = style == 0 ? 0x11172 : (style == 1 || style == 4) ? 0xff1172 : 0x1172;
        __builtin_memset(image,0,sizeof(image));
        VERIFY(objc_draw(&large,0,0,0,0,160,120) == 1 && image[15][15] == RED);
        if (style == 3) {
            VERIFY((axis ? image[100][10] : image[10][100]) == WHITE);
            VERIFY((axis ? image[100][29] : image[29][100]) == WHITE);
        } else if (style == 4) {
            VERIFY((axis ? image[100][31] : image[31][100]) == BLACK);
            VERIFY((axis ? image[100][33] : image[33][100]) == WHITE);
        } else if (style == 2) {
            VERIFY((axis ? image[100][7] : image[7][100]) == BLACK);
            VERIFY((axis ? image[100][8] : image[8][100]) == WHITE);
        } else {
            int edge = style == 0 ? 10 : 9;
            VERIFY((axis ? image[100][edge] : image[edge][100]) == BLACK);
        }
        VERIFY((axis ? image[119][15] : image[15][159]) == RED);
    }
    large.ob_state = 0;
    for (x = 0; x < 3; x++) labels[x].ob_next = labels[x].ob_head = labels[x].ob_tail = -1;
    labels[0].ob_type = G_IBOX; labels[0].ob_width = 160; labels[0].ob_height = 120;
    labels[1].ob_type = G_BUTTON; labels[1].ob_spec.free_string = "Wide";
    labels[1].ob_x = labels[1].ob_y = 10; labels[1].ob_width = 25000; labels[1].ob_height = 20;
    labels[2].ob_type = G_BOX; labels[2].ob_spec.index = 0x1174;
    labels[2].ob_x = 40; labels[2].ob_y = 60; labels[2].ob_width = labels[2].ob_height = 8;
    VERIFY(objc_add(labels,0,1) == 1 && objc_add(labels,0,2) == 1);
    before = texts;
    VERIFY(objc_draw(labels,0,1,0,0,160,120) == 1 && texts == before && image[60][40] == BLUE);
    labels[1].ob_width = 40; labels[1].ob_height = 25000;
    VERIFY(objc_draw(labels,0,1,0,0,160,120) == 1 && texts == before && image[60][40] == BLUE);
    large.ob_type = G_STRING; large.ob_spec.free_string = "ABCDE";
    large.ob_x = -10; large.ob_y = 20; large.ob_width = 80; large.ob_height = 16;
    VERIFY(objc_draw(&large,0,0,0,0,17,120) == 1);
    VERIFY(last_count == 3 && last_text[0] == 'B' && last_text[2] == 'D');
    VERIFY(last_text_x == -2 && last_text_y == 33);
    __builtin_memset(mutation_text,'X',sizeof(mutation_text)-1);
    labels[1].ob_type = G_USERDEF; labels[1].ob_spec.userblk = &user;
    labels[1].ob_width = labels[1].ob_height = 20; user.ub_code = callback;
    mutation_target = &labels[2];
    changed.te_font = IBM; changed.te_color = 0x1100;
    for (mutation_kind = 0; mutation_kind < 3; mutation_kind++) {
        changed.te_ptext = "ok"; changed.te_ptmplt = "__";
        labels[2].ob_type = mutation_kind == 0 ? G_STRING : mutation_kind == 1 ? G_TEXT : G_FTEXT;
        labels[2].ob_spec.tedinfo = &changed;
        if (!mutation_kind) labels[2].ob_spec.free_string = "ok";
        VERIFY(objc_draw(labels,0,1,0,0,160,120) == 0 && opens == closes && !nesting);
    }
    mutation_target = NULL;
    before = gem_form_key_checks(0);
    if (before) __builtin_printf("form keyboard failure: %x\n",before);
    VERIFY(before == 0);
    VERIFY(form_interactions() == 0);
    before = gem_form_checks(1);
    if (before) __builtin_printf("GEM forms failure: %x\n",before);
    VERIFY(before == 0);
    VERIFY(modal_checks() == 0);
    VERIFY(animation_checks() == 0);
    before = gem_button_checks(1);
    if (before) __builtin_printf("GEM button failure: %x\n",before);
    VERIFY(before == 0);
    graphics_error = EINVFN;
    VERIFY(gem_button_checks(0) == 0);
    graphics_error = 0;
    VERIFY(layout_failures() == 0);
    before = gem_layout_checks(0,160,120);
    if (before) __builtin_printf("GEM layout failure: %x\n",before);
    VERIFY(before == 0);
    VERIFY(preflight_scaling() == 0);
    {
        PAINTER painter = { 0 };
        CICONBLK colour = { 0 };
        CICON variants[4] = { { 0 } };
        void *temporary;
        variants[0].num_planes = 1; variants[0].next_res = variants+1;
        variants[1].num_planes = 8; variants[1].next_res = variants+2;
        variants[2].num_planes = 4; variants[2].next_res = variants+3;
        variants[3].num_planes = 8;
        colour.mainlist = variants;
        VERIFY(rs_cicon_best(&colour,0) == NULL && rs_cicon_best(&colour,1) == variants);
        VERIFY(rs_cicon_best(&colour,3) == variants && rs_cicon_best(&colour,4) == variants+2);
        VERIFY(rs_cicon_best(&colour,8) == variants+1 && rs_cicon_best(&colour,32) == variants+1);
        painter.global = &aes_global;
        temporary = aes_render_alloc(&painter,70000); VERIFY(temporary != NULL);
        release_error = TRUE; VERIFY(aes_render_free(temporary) == EACCDN);
        release_error = FALSE; aes_resources_reset(&aes_global);
        allocation_error = TRUE; VERIFY(aes_render_alloc(&painter,16) == NULL); allocation_error = FALSE;
    }
    screen_planes = 16;
    before = gem_colour_checks(0); VERIFY(before == 0);
    screen_planes = 32;
    release_error = TRUE;
    before = gem_colour_checks(0);
    release_error = FALSE; aes_resources_reset(&aes_global);
    VERIFY(before == 0);
    before = gem_colour_checks(0);
    if (before) __builtin_printf("colour object failure: %x\n",before);
    VERIFY(before == 0);
    {
        OBJECT popup[2] = { { 0 } };
        MENU menu, output;
        int mode, reads, writes, mouse_ends, display_ends;
        WORD previous_pixel, saved[120][160];
        popup[0].ob_next = NIL; popup[0].ob_head = popup[0].ob_tail = 1;
        popup[0].ob_type = G_BOX; popup[0].ob_spec.index = 0x1170;
        popup[0].ob_width = 80; popup[0].ob_height = 20;
        popup[1].ob_next = 0; popup[1].ob_head = popup[1].ob_tail = NIL;
        popup[1].ob_type = G_STRING; popup[1].ob_spec.free_string = "Item";
        popup[1].ob_width = 80; popup[1].ob_height = 20;
        menu.mn_tree = popup; menu.mn_menu = 0; menu.mn_item = 1;
        menu.mn_scroll = menu.mn_keystate = 0;
        output = menu;
        popup_mode = TRUE; gesture_count = gesture_at = 0;
        for (mode = 0; mode < 6; mode++) {
            allocation_error = mode == 0; mouse_error = mode == 1;
            layer_error = mode == 2; popup_paint_failure = mode == 3;
            popup_paints = 0; popup_changed_before_failure = FALSE;
            reads = scopes_opened; writes = scopes_closed;
            mouse_ends = mouse_releases; display_ends = releases;
            previous_pixel = image[35][25];
            if (mode == 3) {
                /* The popup paints WHITE over this independent BLACK pixel. */
                image[35][25] = 1;
                __builtin_memcpy(saved,image,sizeof(image));
            }
            input_error = mode == 4; release_error = mode == 5;
            if (mode == 5) input_error = TRUE;
            VERIFY(menu_popup(&menu,20,30,&output) == 0);
            VERIFY(!nesting && !mouse_nesting && !popup[1].ob_state);
            if (mode == 3) {
                VERIFY(popup_paints == 2 && popup_changed_before_failure);
                VERIFY(scopes_opened == reads+1 && scopes_closed == writes+1);
                VERIFY(mouse_releases == mouse_ends+1 && releases > display_ends);
                VERIFY(!__builtin_memcmp(saved,image,sizeof(image)));
                image[35][25] = previous_pixel;
            }
            popup_paint_failure = FALSE;
            allocation_error = mouse_error = layer_error = draw_error = input_error = release_error = FALSE;
            aes_resources_reset(&aes_global);
        }
        popup_mode = FALSE;
    }
    before = gem_popup_checks(0);
    popup_mode = FALSE; gesture_count = gesture_at = 0;
    if (before) __builtin_printf("popup menu failure: %x\n",before);
    VERIFY(before == 0);
    {
        WORD saved[120][160];
        int reads = scopes_opened, writes = scopes_closed;
        __builtin_memcpy(saved,image,sizeof(image));
        bar_line_error = TRUE;
        VERIFY(gem_menubar_install(0,2) == 0);
        bar_line_error = FALSE;
        VERIFY(!nesting && !mouse_nesting && !bar_height && !aes_menu_registered(&aes_global));
        VERIFY(scopes_opened == reads+1 && scopes_closed == writes+1);
        VERIFY(!__builtin_memcmp(saved,image,sizeof(image)));
        reads = scopes_opened; writes = scopes_closed;
        bar_close_error = TRUE;
        VERIFY(gem_menubar_install(0,3) == 0);
        VERIFY(bar_failed_closes == 1 && !bar_close_error && !bar_trial_height);
        VERIFY(!bar_height && !aes_menu_registered(&aes_global) && !nesting && !mouse_nesting);
        VERIFY(scopes_opened == reads+1 && scopes_closed == writes+1);
        VERIFY(!__builtin_memcmp(saved,image,sizeof(image)));
    }
    {
        int mode;
        for (mode = 0; mode < 2; mode++) {
            VERIFY(gem_menubar_install(0,2) == 1);
            gem_menubar_input_stage(0);
            bar_write_block = TRUE;
            VERIFY(aes_menu_dispatch(&aes_global) == E_OK && !aes_menu_listening(&aes_global));
            before = bar_writes;
            bar_write_block = FALSE;
            if (mode) { bar_close_error = TRUE; }
            else bar_line_error = TRUE;
            VERIFY(gem_menubar_install(0,3) == 0);
            bar_line_error = FALSE;
            VERIFY(bar_writes == before+1 && aes_menu_listening(&aes_global));
            VERIFY(aes_menu_flush(&aes_global) == E_OK && bar_writes == before+1);
            VERIFY(menu_bar(NULL,MENU_REMOVE) == 1);
            bar_stream = bar_mode = FALSE;
        }
    }
    VERIFY(gem_menubar_install(0,2) == 1);
    {
        OBJECT *tree = aes_app_context(&aes_global)->menu.tree;
        int scopes = scopes_opened;
        WORD item = (WORD)0x8009;
        VERIFY(mt_menu_ienable(tree,item,DISABLE,&aes_global) && (tree[9].ob_state & OS_DISABLED));
        VERIFY(mt_menu_ienable(tree,item,ENABLE,&aes_global) && !(tree[9].ob_state & OS_DISABLED));
        VERIFY(scopes_opened == scopes);
    }
    VERIFY(cuis_call6(CUIS_DISPLAY_LOCK,7,1,1,0,0,0) == E_OK);
    bar_finish_error = TRUE;
    VERIFY(menu_bar(NULL,MENU_REMOVE) == 0 && !bar_trial && nesting == 1 && aes_menu_registered(&aes_global));
    bar_finish_error = FALSE;
    VERIFY(cuis_call6(CUIS_DISPLAY_LOCK,7,0,0,0,0,0) == E_OK);
    gem_menubar_mutate();
    before = scopes_opened;
    VERIFY(aes_menu_dispatch(&aes_global) < 0 && scopes_opened == before);
    VERIFY(menu_bar(NULL,MENU_REMOVE) == 1 && !aes_menu_registered(&aes_global));
    check_dropdown_redraw = TRUE;
    before = gem_menubar_checks(0);
    bar_mode = FALSE; gesture_count = gesture_at = 0;
    if (before) __builtin_printf("menu bar failure: %x\n",before);
    VERIFY(before == 0);
    VERIFY(dropdown_redraw_ok);
    VERIFY(!nesting && !mouse_nesting && !bar_height);
    {
        int mode;
        for (mode = 0; mode < 3; mode++) {
            accessory_entry = TRUE;
            VERIFY(gem_menubar_install(0,2) == 1);
            gem_menubar_input_stage(1);
            bar_write_block = mode == 1; accessory_gone = mode == 2;
            before = bar_writes;
            VERIFY(aes_menu_dispatch(&aes_global) == E_OK);
            VERIFY(!nesting && !mouse_nesting && gem_menubar_unchanged());
            VERIFY(bar_recipient == 99);
            if (mode == 1) {
                VERIFY(bar_writes == before && !aes_menu_listening(&aes_global));
                VERIFY(aes_menu_flush(&aes_global) == E_OK && !aes_menu_listening(&aes_global));
                bar_write_block = FALSE;
                VERIFY(aes_menu_flush(&aes_global) == E_OK && aes_menu_listening(&aes_global));
            }
            if (mode != 2) {
                VERIFY(bar_writes == before+1 && bar_message[0] == AC_OPEN && bar_message[4] == 4);
                VERIFY(bar_message[1] == aes_global.ap_id && !bar_message[2] && !bar_message[3]);
                VERIFY(!bar_message[5] && !bar_message[6] && !bar_message[7]);
            } else VERIFY(bar_writes == before && aes_menu_listening(&aes_global));
            VERIFY(menu_bar(NULL,MENU_REMOVE) == 1);
            bar_stream = bar_mode = accessory_entry = accessory_gone = FALSE;
        }
        /* A registered application may select its own Desk entry. With a
         * full self queue, consume the earlier message before retrying the
         * pending AC_OPEN, without ever issuing a blocking self write. */
        {
            WORD message[8];
            accessory_entry = accessory_self = TRUE;
            VERIFY(gem_menubar_install(0,2) == 1);
            gem_menubar_input_stage(1);
            bar_write_block = bar_stream = TRUE;
            bar_message[0] = WM_REDRAW;
            before = bar_writes;
            VERIFY(aes_menu_dispatch(&aes_global) == E_OK && !self_blocked);
            VERIFY(bar_recipient == 7 && bar_writes == before && !aes_menu_listening(&aes_global));
            VERIFY(evnt_multi(MU_MESAG|MU_TIMER,0,0,0,0,0,0,0,0,0,0,0,0,0,message,0,
                              NULL,NULL,NULL,NULL,NULL,NULL) == MU_MESAG);
            VERIFY(message[0] == WM_REDRAW && !self_blocked && !aes_menu_listening(&aes_global));
            bar_write_block = FALSE;
            VERIFY(aes_menu_flush(&aes_global) == E_OK && bar_writes == before+1);
            mouse_x = 30; mouse_y = 59; /* The completed gesture left the menu bar. */
            VERIFY(evnt_multi(MU_MESAG|MU_TIMER,0,0,0,0,0,0,0,0,0,0,0,0,0,message,0,
                              NULL,NULL,NULL,NULL,NULL,NULL) == MU_MESAG);
            VERIFY(message[0] == AC_OPEN && message[4] == 4 && !self_blocked);
            VERIFY(aes_menu_listening(&aes_global) && gem_menubar_unchanged());
            VERIFY(menu_bar(NULL,MENU_REMOVE) == 1 && !nesting && !mouse_nesting);
            bar_stream = bar_mode = accessory_entry = accessory_self = FALSE;
        }
        /* A separate native client can publish binary data in a directory
         * slot. Skip invalid/stale labels, retain the later valid slot and
         * preserve unrelated File-menu selections. Genuine read failures
         * still fail the dispatch and release its display/mouse resources. */
        for (opaque_entry = 1; opaque_entry <= 8; opaque_entry++) {
            accessory_entry = TRUE;
            VERIFY(gem_menubar_install(0,2) == 1);
            gem_menubar_input_stage(1);
            before = bar_writes;
            if (opaque_entry == 8) {
                VERIFY(aes_menu_dispatch(&aes_global) == EACCDN && bar_writes == before);
            } else {
                VERIFY(aes_menu_dispatch(&aes_global) == E_OK && bar_writes == before+1);
                VERIFY(bar_recipient == 99 && bar_message[0] == AC_OPEN && bar_message[4] == 4);
            }
            VERIFY(gem_menubar_unchanged() && !nesting && !mouse_nesting);
            VERIFY(menu_bar(NULL,MENU_REMOVE) == 1);
            bar_stream = bar_mode = accessory_entry = FALSE;
            if (opaque_entry != 8) VERIFY(gem_menubar_checks(0) == 0);
        }
        opaque_entry = 0;
        bar_stream = bar_mode = FALSE; gesture_count = gesture_at = 0;
    }
    before = gem_menu_checks(0);
    if (before) __builtin_printf("menu item failure: %x\n",before);
    VERIFY(before == 0);
    {
        OBJECT title = { 0 };
        char label[16] = "Title";
        title.ob_next = title.ob_head = title.ob_tail = NIL;
        title.ob_type = G_TITLE; title.ob_spec.free_string = label;
        title.ob_x = title.ob_y = 20; title.ob_width = 60; title.ob_height = 20;
        title.ob_state = CHECKED;
        draw_error = TRUE;
        VERIFY(menu_tnormal(&title,0,HIGHLIGHT) == 0 && title.ob_state == CHECKED);
        VERIFY(menu_ienable(&title,(WORD)0x8000,DISABLE) == 0 && title.ob_state == CHECKED);
        before = opens;
        VERIFY(menu_icheck(&title,0,UNCHECK) == 1 && !title.ob_state);
        VERIFY(menu_ienable(&title,0,DISABLE) == 1 && title.ob_state == DISABLED);
        VERIFY(menu_text(&title,0,"Changed") == 1 && label[0] == 'C');
        VERIFY(opens == before);
        draw_error = FALSE;
    }
    before = gem_3d_checks(0);
    if (before) __builtin_printf("3D object failure: %x\n",before);
    VERIFY(before == 0);
    {
        OBJECT button = { 0 };
        WORD x, y, move = -1, change = -1;
        button.ob_next = button.ob_head = button.ob_tail = NIL;
        button.ob_type = G_BUTTON; button.ob_flags = FL3DACT | LASTOB;
        button.ob_x = button.ob_y = 20; button.ob_width = 80; button.ob_height = 30;
        button.ob_spec.free_string = "Move";
        VERIFY(objc_draw(&button,0,0,0,0,160,120) == 1);
        x = last_text_x; y = last_text_y;
        VERIFY(objc_change(&button,0,0,0,0,160,120,SELECTED,1) == 1);
        VERIFY(last_text_x == x+1 && last_text_y == y+1);
        VERIFY(objc_sysvar(SV_SET,LK3DACT,0,-1,NULL,NULL) == 1);
        VERIFY(objc_draw(&button,0,0,0,0,160,120) == 1);
        VERIFY(last_text_x == x+1 && last_text_y == y+1);
        VERIFY(objc_change(&button,0,0,0,0,160,120,0,1) == 1);
        VERIFY(last_text_x == x+1 && last_text_y == y+1);
        display_error = EACCDN;
        VERIFY(objc_sysvar(SV_SET,LK3DACT,1,1,NULL,NULL) == 0);
        display_error = E_OK;
        VERIFY(objc_sysvar(SV_INQUIRE,LK3DACT,0,0,&move,&change) == 1);
        VERIFY(move == 0 && change == 0);
        VERIFY(objc_sysvar(SV_SET,LK3DACT,1,0,NULL,NULL) == 1);
    }
    before = gem_mono_checks(0);
    if (before) __builtin_printf("mono object failure: %x\n",before);
    VERIFY(before == 0);
    VERIFY(desktop_drawing_checks() == 0);
    VERIFY(opens == closes && !nesting && calls > 0 && texts >= 2);
    VERIFY(!frame_overlay_depth && !frame_dialog_depth && !bad_overlay_scope);
    VERIFY(style_context_checks() == 0);
    VERIFY(menu_context_checks() == 0);
    VERIFY(nested_bounds_checks() == 0);
    return 0;
}
