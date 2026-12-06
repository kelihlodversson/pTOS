/* Standard GEM alerts using the shared native parser, geometry and icons.
 * Copyright (C) 2026 The pTOS development team. GPL version 2 or later. */
#include "libaes.h"
#include "gemerror.h"
#include "vdi_service.h"
#include "application.h"
#include "transport.h"
#include "alert_context.h"
#include "overlay.h"
#include "string.h"


WORD mt_form_alert(WORD button, const char *text, AESGLOBAL *global)
{
    ALERT_CONTEXT c = { 0 };
    ALERT_CONTEXT *aes_alert_context = &c;
    AES_OVERLAY layer = {0};
    VDI_SERVICE_WORKSTATION ws;
    WORD input[11] = { 1,1,1,1,1,1,1,0,1,1,2 }, i, selection = 0;
    GRECT rect;
    LONG session = aes_application_session(global);
    UQUAD memory = 0;
    ULONG bytes;
    BOOL opened = FALSE, display = FALSE, copied = FALSE, overlay = FALSE, ok = TRUE;
    if (session < 0 || button < 0 || button > MAX_BUTNUM || !text ||
        text[0] != '[' || text[1] < '0' || text[1] > '3' || text[2] != ']' || text[3] != '[' ||
        !aes_layout_metrics(&c.metrics,global)) return 0;
    c.screen.g_w = c.metrics.width; c.screen.g_h = c.metrics.height;
    c.trees[DIALERT] = c.objects;
    c.objects[0].ob_type = G_BOX; c.objects[0].ob_state = OUTLINED;
    c.objects[0].ob_flags = FL3DBAK; /* Original DIALERT resource flags. */
    c.objects[0].ob_spec.index = 0x00011100L;
    for (i = 0; i < MAX_LINENUM; i++) {
        c.objects[MSGOFF+i].ob_type = G_STRING;
        c.objects[MSGOFF+i].ob_spec.free_string = c.lines[i];
    }
    for (i = 0; i < MAX_BUTNUM; i++) {
        c.objects[BUTOFF+i].ob_type = G_BUTTON;
        c.objects[BUTOFF+i].ob_spec.free_string = c.buttons[i];
    }
    aes_alert_tree(aes_alert_context, button,(char *)text,&rect);
    if (rect.g_w <= 0 || rect.g_h <= 0 || rect.g_w > 32752) goto done;
    bytes = (ULONG)((rect.g_w+15)&~15) * rect.g_h * 4;
    if (bytes > VDI_SERVICE_MAX_BITMAP) goto done;
    if (cuis_call6(CUIS_DISPLAY_LOCK,session,1,1,0,0,0) != E_OK) goto done;
    display = TRUE;
    if (!aes_frames_suspend(global)) goto done;
    overlay = TRUE;
    if (aes_overlay_open(global,&rect,&layer)) {
        if (mt_objc_draw(c.objects,0,MAX_DEPTH,rect.g_x,rect.g_y,rect.g_w,rect.g_h,global) &&
            aes_overlay_show(&layer)) goto interact;
        if (!aes_overlay_close(global,&layer)) goto done;
    }
    memory = aes_memory_call(0x48,bytes);
    if ((QUAD)memory <= 0) { memory = 0; goto done; }
    if (aes_graphics_call(VDI_SERVICE_OPEN,(uintptr_t)input,(uintptr_t)&ws,0,0) != E_OK) goto done;
    opened = TRUE;
    if (aes_graphics_call(VDI_SERVICE_SCREEN_BUFFER,ws.handle,(uintptr_t)&rect,memory,0) != E_OK) goto done;
    copied = TRUE;
    if (!mt_objc_draw(c.objects,0,MAX_DEPTH,rect.g_x,rect.g_y,rect.g_w,rect.g_h,global)) goto done;
interact:
    selection = mt_form_do(c.objects,0,global);
    if (selection >= BUTOFF && selection < BUTOFF+MAX_BUTNUM) selection -= BUTOFF-1;
    else selection = 0;
done:
    if (!aes_overlay_close(global,&layer)) ok = FALSE;
    if (copied && aes_graphics_call(VDI_SERVICE_SCREEN_BUFFER,ws.handle,(uintptr_t)&rect,memory,1) != E_OK) ok = FALSE;
    if (opened && aes_graphics_call(VDI_SERVICE_CLOSE,ws.handle,0,0,0) != E_OK) ok = FALSE;
    if (display && cuis_call6(CUIS_DISPLAY_LOCK,session,0,0,0,0,0) != E_OK) ok = FALSE;
    if (memory && (LONG)aes_memory_call(0x49,memory) != E_OK) ok = FALSE;
    if (overlay) aes_frames_resume(global);
    return ok ? selection : 0;
}


WORD aes_error_show(ERROR_CONTEXT *aes_error, WORD string, WORD *number, WORD button)
{
    char text[64], digits[6];
    const char *source;
    char *out = text;
    WORD n = 0, result;
    UWORD value;
    if (string < AL18ERR || string > ALXXERR) return 0;
    source = rs_fstr[string];
    if (!number) {
        result = mt_form_alert(button,source,aes_error->global);
        aes_error->ok = result != 0;
        return result;
    }
    /* The original generic alert has a single %u, with a WORD argument. */
    value = (UWORD)*number;
    do { digits[n++] = '0'+value%10; value /= 10; } while (value);
    while (*source && out < text+sizeof(text)-1) {
        if (source[0] == '%' && source[1] == 'u') {
            while (n) *out++ = digits[--n];
            source += 2;
        } else *out++ = *source++;
    }
    *out = 0;
    result = mt_form_alert(button,text,aes_error->global);
    aes_error->ok = result != 0;
    return result;
}
WORD mt_form_error(WORD error, AESGLOBAL *global)
{
    ERROR_CONTEXT c = { 0 }, *aes_error = &c;
    WORD result;
    if (aes_application_session(global) < 0) return 0;
    c.global = global; c.ok = TRUE;
    result = aes_error_core(aes_error, error);
    return c.ok ? result : 0;
}
