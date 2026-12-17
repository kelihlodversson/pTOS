/* Private application/session state, owned through the supplied AESGLOBAL.
 * Public AESGLOBAL fields are never copied or shadowed here. */
#ifndef LIBAES_APP_CONTEXT_H
#define LIBAES_APP_CONTEXT_H
#include "autoconf.h"
#include "aesglobal.h"
#include "aes_prg.h"
#include "graphics_state.h"
#include "window_state.h"
#include "desktop_state.h"
#include "resource_state.h"
#include "menu_state.h"
#include "shell_state.h"
#include "threadcalls.h"
#include "transport.h"
#include "classic_painter.h"
#define CLASSIC_CONTEXT_TAG 0x41455343L
typedef struct {
    BOOL accessory, coordinator, reset_wait_display;
    UQUAD stale_window_serial, reset_head;
    WORD capabilities;
    LONG reset_token, request_token, owner_token;
} AES_LIFECYCLE_STATE;
typedef struct aes_app_context {
    LONG session, search_after;
    LONG wait_fd, message_fd, redraw_payload_native;
    UQUAD message_binding, announced_message;
    UBYTE *legacy_messages;
    ULONG legacy_offset, legacy_bytes, legacy_control_first, legacy_controls, legacy_stale_bytes;
    BOOL prg_message_redraw, classic_be_words;
    WORD redraw_payload_bytes, redraw_payload_header[8];
    AES_LIFECYCLE_STATE lifecycle;
    AES_GRAPHICS_STATE graphics;
    AES_WINDOW_STATE windows;
    AES_DESKTOP_STATE desktop;
    AES_RESOURCE_STATE resources;
    AES_MENU_STATE menu;
    AES_SHELL_STATE shell;
    struct _fslx_dialog *selectors;
    struct _fnt_dialog *font_selectors;
    BOOL classic_fnts;
    ULONG selector_serial;
    WORD selector_busy;
    BOOL classic_fslx;
#if !defined(__m68k__)
    AES_CLASSIC_TREES classic_trees;
#endif
} AES_APP_CONTEXT;

void aes_shell_init(AES_APP_CONTEXT *context);
void aes_shell_init_prg(AES_APP_CONTEXT *context, const AES_PRG_LAUNCH *prg);
AES_SHELL_STATE *aes_shell_state(AESGLOBAL *global);

/* A live context is a caller precondition, just as for other heap objects.
 * There is no process/thread lookup or validation of arbitrary pointers. */
static __inline__ AES_APP_CONTEXT *aes_app_context(AESGLOBAL *global)
{
    return (AES_APP_CONTEXT *)global->ap_3resv;
}

static __inline__ BOOL aes_event_interrupted(AESGLOBAL *global)
{
#if !defined(__m68k__)
    return global && global->ap_4resv == CLASSIC_CONTEXT_TAG && aes_app_context(global) &&
           aes_app_context(global)->classic_trees.interrupted;
#else
    (void)global;
    return FALSE;
#endif
}

static __inline__ ULONG aes_redraw_tid(void)
{
    LONG tid = aes_gemdos_call(GEMDOS_PINFO,PINFO_CURRENT_TID,0,0);
    return tid > 0 ? (ULONG)tid : 0;
}

static __inline__ void aes_discard_redraws(AES_APP_CONTEXT *app)
{
    AES_WINDOW_STATE *windows = &app->windows;
    vdi_context_reset(app->graphics.render_context);
    windows->redraw_owner_tid = windows->update_depth = windows->redraw_scopes = windows->native_overlays = 0;
    __atomic_store_n(&windows->classic_target,0,__ATOMIC_RELEASE);
    windows->legacy_redraw = FALSE;
    windows->frame_dialogs = windows->frame_overlays = 0;
    __builtin_memset(windows->redraw_tokens,0,sizeof(windows->redraw_tokens));
#if CONF_WITH_AES_OPAQUE_MOVES
    __builtin_memset(windows->full_redraws,0,sizeof(windows->full_redraws));
#endif
    __builtin_memset(windows->dialogs,0,sizeof(windows->dialogs));
}

/* CUIS transfers the display grant only after its former THREAD released it
 * or was retired. Discard its incomplete userspace scopes on the next grant. */
static __inline__ void aes_claim_redraws(AES_APP_CONTEXT *app)
{
    ULONG tid;
    tid = aes_redraw_tid();
    if (app->windows.redraw_owner_tid != tid &&
        (__atomic_load_n(&app->windows.classic_target,__ATOMIC_ACQUIRE) || app->windows.redraw_scopes ||
         app->windows.update_depth || app->windows.frame_dialogs))
        aes_discard_redraws(app);
    app->windows.redraw_owner_tid = tid;
}
#endif
