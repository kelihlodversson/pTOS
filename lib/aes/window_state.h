/* Retained window metadata and control state for one userspace AES context. */
#ifndef LIBAES_WINDOW_STATE_H
#define LIBAES_WINDOW_STATE_H
#include "libaes.h"
#include "overlay.h"
#include "../../aes/shared/gemslidegeom.h"
#define GEM_WINDOW_LIMIT 64
#define GEM_UPDATE_LIMIT 16
struct window_backing {
    VDI_SURFACE *surface;
    int fd;
    WORD x, y, width, height;         /* Backing rectangle relative to the window. */
};
struct gem_window {
    short id;
    WORD top_colours[NUM_ELEM], bottom_colours[NUM_ELEM];
    UWORD kind;
    char *name, *info;
    LONG native, drag_x, drag_y, arrow_tick;
    BOOL open, control_selected, redraw_queued;
#if CONF_WITH_AES_OPAQUE_MOVES
    BOOL full_redraw_requested;
#endif
    WORD control, control_message, control_action;
    WORD hslide, vslide, hslsiz, vslsiz;
    WM_SLIDER_GEOMETRY drag_slider;
    GRECT control_rectangle;
    struct visible_region *regions;
    struct window_backing backing;
    GRECT current, previous, full;
    ULONG pending_redraw;             /* Native window ID plus one, or zero. */
};
typedef struct {
    struct gem_window entries[GEM_WINDOW_LIMIT];
    BOOL frame_notice_blocked, frame_display_blocked;
    ULONG frame_overlays, frame_dialogs;
    unsigned int update_depth, redraw_scopes, native_overlays;
    BOOL legacy_redraw;
    ULONG redraw_owner_tid;
    LONG classic_target;              /* Base VDI token, independent of the display grant. */
    LONG redraw_tokens[GEM_UPDATE_LIMIT];
#if CONF_WITH_AES_OPAQUE_MOVES
    struct {
        struct gem_window *window;
        LONG native;
        VDI_SURFACE *surface;
        WORD width, height;
    } full_redraws[GEM_UPDATE_LIMIT];
#endif
    struct {
        AES_OVERLAY layer;
        unsigned int update_depth;
    } dialogs[GEM_UPDATE_LIMIT];
    BOOL control_display_blocked, control_pipe_blocked;
} AES_WINDOW_STATE;
#endif
