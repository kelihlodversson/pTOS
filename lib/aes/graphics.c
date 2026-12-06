/* Standard GEM graphics setup and caller-local native cursor semantics.
 * Copyright (C) 2026 The pTOS development team. GPL version 2 or later. */
#include "emutos.h"
#include "libaes.h"
#include "gemerror.h"
#include "transport.h"
#include "application.h"
#include "app_context.h"
#include "layout.h"
#include "graphics.h"
#include "vdi_service.h"
#include "mforms.h"
static void cursor_init(AES_GRAPHICS_STATE *state)
{
    if (!state->cursor_initialized) {
        state->current = state->previous = state->saved = *mform_rs_data[ARROW];
        state->cursor_initialized = TRUE;
    }
}
void aes_graphics_reset(AESGLOBAL *global)
{
    AES_GRAPHICS_STATE *state = &aes_app_context(global)->graphics;
    if (state->handle > 0) (void)aes_graphics_call(VDI_SERVICE_CLOSE,state->handle,0,0,0);
    if (state->surface_handle > 0) aes_vdi_command(state->surface_handle,2,0,0,NULL,NULL,NULL,NULL);
    vdi_context_release(state->render_context);
    state->render_context = NULL;
    state->surface_handle = 0;
    state->handle = state->mouse_depth = 0; state->cursor_initialized = FALSE;
}
void aes_graphics_wind_new(AESGLOBAL *global)
{
    aes_app_context(global)->graphics.mouse_depth = 0;
}
static BOOL workstation_metrics(WORD handle, const WORD device[45], LAYOUT_METRICS *m, WORD *wbox)
{
    VDI_SERVICE_DRAW_REQUEST request = { 0 };
    VDI_SERVICE_DRAW_RESULT result = { 0 };
    VDI_DISPLAY_METRICS display;
    request.code = 38;
    if (aes_graphics_call(VDI_SERVICE_DRAW,handle,(uintptr_t)&request,(uintptr_t)&result,0) != E_OK ||
        device[0] < 0 || device[0] >= 32767 || device[1] < 0 || device[1] >= 32767) return FALSE;
    display = (VDI_DISPLAY_METRICS){device[0]+1, device[1]+1, device[3], device[4],
                                   result.ptsout[2], result.ptsout[3], device[13]};
    return aes_cell_metrics(&display,m,wbox);
}

short mt_graf_handle(short *wchar, short *hchar, short *wbox, short *hbox, AESGLOBAL *global)
{
    AES_GRAPHICS_STATE *state;
    VDI_SERVICE_WORKSTATION ws;
    WORD input[11] = { 1,1,1,1,1,1,1,0,1,1,2 };
    LAYOUT_METRICS metrics;
    WORD box;
    LONG checked;
    if (aes_application_session(global) < 0) return 0;
    state = &aes_app_context(global)->graphics;
#if CONF_WITH_CDIS_SURFACES && !CONF_WITH_X32_VDI
    if (!state->surface_handle && !mt_graf_surface_handle(global)) return 0;
#endif
    if (state->surface_handle) {
        if (wchar) *wchar = state->metrics.wchar;
        if (hchar) *hchar = state->metrics.hchar;
        if (wbox) *wbox = state->wbox;
        if (hbox) *hbox = state->metrics.hbox;
        return state->surface_handle;
    }
    if (state->handle) {
        checked = aes_graphics_call(VDI_SERVICE_CHECK,state->handle,0,0,0);
        if (checked == EIHNDL) state->handle = 0;
        else if (checked != E_OK) return 0;
    }
    if (!state->handle) {
        if (aes_graphics_call(VDI_SERVICE_OPEN,(uintptr_t)input,(uintptr_t)&ws,0,0) != E_OK) return 0;
        if (ws.handle <= 0 || !workstation_metrics(ws.handle,ws.intout,&metrics,&box)) {
            if (ws.handle > 0) (void)aes_graphics_call(VDI_SERVICE_CLOSE,ws.handle,0,0,0);
            return 0;
        }
        state->handle = ws.handle; state->metrics = metrics; state->wbox = box;
    }
    if (wchar) *wchar = state->metrics.wchar;
    if (hchar) *hchar = state->metrics.hchar;
    if (wbox) *wbox = state->wbox;
    if (hbox) *hbox = state->metrics.hbox;
    return state->handle;
}

short mt_graf_surface_handle(AESGLOBAL *global)
{
    AES_APP_CONTEXT *app;
    AES_GRAPHICS_STATE *state;
    VDI_RENDER_CONTEXT *context;
    VDI_DISPLAY_METRICS display;
    LAYOUT_METRICS metrics;
    WORD device[45], sizes[12], handle, wbox;
    unsigned int i;
    if (aes_application_session(global) < 0) return 0;
    app = aes_app_context(global);
    state = &app->graphics;
    if (state->surface_handle) return state->surface_handle;
    if (state->handle || app->windows.update_depth) return 0;
    for (i = 0; i < GEM_WINDOW_LIMIT; i++)
        if (app->windows.entries[i].id) return 0;
    if (vdi_display_metrics(&display) != E_OK || !aes_cell_metrics(&display,&metrics,&wbox)) return 0;
    context = vdi_context_create();
    if (!context) return 0;
    handle = aes_vdi_open_context(context,device,sizes);
    if (!handle) { vdi_context_release(context); return 0; }
    state->render_context = context;
    state->metrics = metrics;
    state->wbox = wbox;
    state->surface_handle = handle;
    return handle;
}

short mt_graf_mouse(short mode, const MFORM *form, AESGLOBAL *global)
{
    AES_GRAPHICS_STATE *state;
    LONG session = aes_application_session(global);
    MFORM next;
    WORD depth;
    BOOL change = FALSE;
    if (session < 0) return 0;
    state = &aes_app_context(global)->graphics;
    cursor_init(state); next = state->current; depth = state->mouse_depth;
    switch (mode) {
    case USER_DEF: if (!form) return 0; next = *form; change = TRUE; break;
    case M_OFF: if (depth == 32767) return 0; depth++; break;
    case M_ON: if (depth) depth--; break;
    case M_SAVE: state->saved = state->current; return 1;
    case M_RESTORE: next = state->saved; change = TRUE; break;
    case M_PREVIOUS: next = state->previous; change = TRUE; break;
    default:
        if (mode > USER_DEF) return 1; /* Native unknown high modes are ignored. */
        if (mode < ARROW || mode > OUTLN_CROSS) mode = ARROW;
        next = *mform_rs_data[mode]; change = TRUE;
        break;
    }
    /* Ensure VDI is initialized before publishing a style. A failed syscall
     * cannot replace the local current/previous forms or visibility count. */
    if (!mt_graf_handle(NULL,NULL,NULL,NULL,global) ||
        cuis_call6(CUIS_POINTER_STYLE,session,(uintptr_t)&next,depth,0,0,0) != E_OK) return 0;
    if (change) { state->previous = state->current; state->current = next; }
    state->mouse_depth = depth;
    return 1;
}
