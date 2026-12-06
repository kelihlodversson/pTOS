/* GEM desktop backgrounds stay in application memory and use the AES painter.
 * Copyright (C) 2026 The pTOS development team. GPL version 2 or later. */
#include "desktop.h"
#include "application.h"
#include "app_context.h"
#include "transport.h"
#include "resource_context.h"
#include "layout.h"
#include "gemerror.h"
#include "gemobjtree.h"

static __inline__ AES_DESKTOP_STATE *desktop_state(AESGLOBAL *global)
{
    return &aes_app_context(global)->desktop;
}

typedef struct desktop_region {
    struct desktop_region *next;
    GRECT rect;
} DESKTOP_REGION;
static void free_regions(DESKTOP_REGION **head)
{
    DESKTOP_REGION *item;
    while ((item = *head) != NULL) {
        *head = item->next; (void)aes_resource_discard(item);
    }
}

/* A tree may be shared by the desktop and several windows. Identify the
 * registered subtree by ancestry and leave unrelated objects on scanout. */
VDI_SURFACE *aes_desktop_target(AESGLOBAL *global, OBJECT *tree, WORD object)
{
    AES_DESKTOP_STATE *retained = desktop_state(global);
    if (retained->surface && tree == retained->tree && !aes_frames_suspended(global)) {
        while (object != NIL) {
            if (object == retained->root) return retained->surface;
            object = get_par(tree,object);
        }
    }
    return NULL;
}

BOOL aes_desktop_detach_surface(AESGLOBAL *global)
{
    AES_DESKTOP_STATE *retained = desktop_state(global);
    if (!retained->surface) return TRUE;
    if (cuis_call6(CUIS_WINDOW_SURFACE,CUIS_REGION_BACKGROUND,CUIS_SURFACE_DETACH,0,0,0,0) != E_OK)
        return FALSE;
    vdi_context_revoke_surface(aes_app_context(global)->graphics.render_context,retained->surface);
    aes_vdi_surface_unmap(retained->surface);
    retained->surface = NULL;
    return TRUE;
}

BOOL aes_desktop_registered(AESGLOBAL *global)
{
    AES_DESKTOP_STATE *retained = desktop_state(global);
    return retained->installed && !retained->painting;
}
void aes_desktop_reset(AESGLOBAL *global)
{
    AES_DESKTOP_STATE *retained = desktop_state(global);
    free_regions(&retained->regions);
    if (retained->screen_buffer) (void)aes_resource_discard(retained->screen_buffer);
    retained->screen_buffer = NULL; retained->screen_bytes = 0;
    if (retained->surface) aes_vdi_surface_unmap(retained->surface);
    retained->surface = NULL;
    retained->tree = NULL; retained->root = 0; retained->installed = retained->painting = FALSE;
}

/* Keep the whole opaque desktop backing. The compositor clips the
 * presented pixels against visible windows, including unmapped windows
 * which still draw their own content onto scanout. */
static LONG paint_desktop_surface(OBJECT *tree, WORD root, AESGLOBAL *global)
{
    AES_DESKTOP_STATE *retained = desktop_state(global);
    VDI_SURFACE *target = retained->surface;
    GRECT full;
    int fd = -1;
    LONG result = EINVFN;
    if (!aes_desktop_geometry(&full,FALSE,global)) return EINVFN;
    if (!target || retained->surface_width != full.g_w || retained->surface_height != full.g_h) {
        if (aes_vdi_surface_create(full.g_w,full.g_h,CDIS_XRGB8888_LE,&fd,&target) != E_OK) target = NULL;
    }
    if (target && aes_objc_draw_surface(tree,root,&full,global,target)) {
        if (fd < 0) return E_OK;
        if (cuis_call6(CUIS_WINDOW_SURFACE,CUIS_REGION_BACKGROUND,fd,0,0,0,0) == E_OK) {
            if (retained->surface) {
                vdi_context_revoke_surface(aes_app_context(global)->graphics.render_context,retained->surface);
                aes_vdi_surface_unmap(retained->surface);
            }
            retained->surface = target;
            retained->surface_width = full.g_w;
            retained->surface_height = full.g_h;
#if CONF_WITH_X32_DESKTOP_TEST
            aes_gemdos_call(9,(uintptr_t)"x32 desktop CDIS background mapped\r\n",0,0);
#endif
            result = E_OK;
        }
    }
    if (fd >= 0) {
        aes_vdi_surface_close(fd);
        if (result != E_OK) aes_vdi_surface_unmap(target);
    }
    if (result != E_OK && !aes_desktop_detach_surface(global)) return EACCDN;
    return result;
}
BOOL aes_desktop_geometry(GRECT *rect, BOOL work, AESGLOBAL *global)
{
    CUIS_DISPLAY_STATE state;
    LONG top;
    if (aes_application_session(global) < 0 ||
        cuis_call6(CUIS_DISPLAY_INFO,(uintptr_t)&state,0,0,0,0,0) != E_OK) return FALSE;
    top = work ? state.menu_height : 0;
    if (work && !top) {
        WORD wbox, hbox;
        /* GEM reserves its menu strip before the first menu_bar() call.
         * Desktops query this area while placing their initial objects. */
        if (!aes_frame_metrics(&wbox,&hbox,NULL,NULL,global)) return FALSE;
        top = hbox;
    }
    if (state.width <= 0 || state.width > 32767 || state.height <= 0 || state.height > 32767 ||
        top < 0 || top > state.height) return FALSE;
    rect->g_x = 0; rect->g_y = top; rect->g_w = state.width; rect->g_h = state.height-top;
    return TRUE;
}
/* Capture the complete native list before replacing the caller's iterator. */
static BOOL collect_regions(DESKTOP_REGION **head, AESGLOBAL *global)
{
    LONG session = aes_application_session(global), state[4], result;
    ULONG index;
    DESKTOP_REGION *item, **tail = head;
    if (session < 0) return FALSE;
    for (index = 0; ; index++) {
        result = cuis_call6(CUIS_REGION_INFO,CUIS_REGION_BACKGROUND,index,(uintptr_t)state,0,0,0);
        if (!result) return TRUE;
        if (result < 0 || state[0] < 0 || state[0] > 32767 || state[1] < 0 || state[1] > 32767 ||
            state[2] <= 0 || state[2] > 32767 || state[3] <= 0 || state[3] > 32767 ||
            state[0]+state[2] > 32767 || state[1]+state[3] > 32767) return FALSE;
        item = aes_temporary_alloc(sizeof(*item),global);
        if (!item) return FALSE;
        item->next = NULL;
        item->rect.g_x = state[0]; item->rect.g_y = state[1];
        item->rect.g_w = state[2]; item->rect.g_h = state[3];
        *tail = item; tail = &item->next;
    }
}
WORD aes_desktop_region(BOOL first, GRECT *rect, AESGLOBAL *global)
{
    AES_DESKTOP_STATE *retained = desktop_state(global);
    DESKTOP_REGION *snapshot = NULL, *item;
    if (first) {
        BOOL ok;
        if (!mt_wind_update(BEG_UPDATE,global)) return 0;
        ok = collect_regions(&snapshot,global);
        if (!mt_wind_update(END_UPDATE,global)) ok = FALSE;
        if (!ok) { free_regions(&snapshot); return 0; }
        free_regions(&retained->regions); retained->regions = snapshot;
    }
    item = retained->regions;
    if (item) {
        *rect = item->rect; retained->regions = item->next;
        (void)aes_resource_discard(item);
    } else rect->g_x = rect->g_y = rect->g_w = rect->g_h = 0;
    return 1;
}
LONG aes_desktop_dispatch(AESGLOBAL *global)
{
    AES_DESKTOP_STATE *retained;
    LONG session = aes_application_session(global), status, result = E_OK;
    DESKTOP_REGION *snapshot = NULL, *item;
    OBJECT fallback = { NIL,NIL,NIL,G_BOX,LASTOB,NORMAL,{ 0x00001143L },0,0,0,0 };
    OBJECT *tree;
    GRECT full;
    if (session < 0) return session;
    retained = desktop_state(global);
    tree = retained->tree;
    if (!retained->installed || retained->painting || aes_frames_suspended(global)) return E_OK;
    status = cuis_call6(CUIS_BACKGROUND,session,2,0,0,0,0);
    if (status < 0) return status;
    if ((status & 3) != 3) return E_OK;
    result = cuis_call6(CUIS_DISPLAY_LOCK,session,1,0,0,0,0);
    if (result != E_OK) return result;
    retained->painting = TRUE;
    /* Recheck after acquiring ownership: a peer may have installed a tree. */
    status = cuis_call6(CUIS_BACKGROUND,session,2,0,0,0,0);
    if (status < 0) result = status;
    else if ((status & 3) == 3) {
        if (!tree) {
            if (!aes_desktop_geometry(&full,FALSE,global)) result = EINVFN;
            else { fallback.ob_width = full.g_w; fallback.ob_height = full.g_h; tree = &fallback; }
        }
        /* Clear before callbacks can invalidate the background again. */
        if (result == E_OK) result = cuis_call6(CUIS_BACKGROUND,session,3,0,0,0,0);
        if (result == E_OK) {
            result = paint_desktop_surface(tree,retained->tree ? retained->root : ROOT,global);
            if (result == EINVFN) {
                result = collect_regions(&snapshot,global) ? E_OK : ENSMEM;
                for (item = snapshot; item && result == E_OK; item = item->next)
                    if (!mt_objc_draw(tree,retained->tree ? retained->root : ROOT,8,
                        item->rect.g_x,item->rect.g_y,item->rect.g_w,item->rect.g_h,global)) result = EACCDN;
            }
        }
        if (result != E_OK) (void)cuis_call6(CUIS_BACKGROUND,session,4,0,0,0,0);
    }
    free_regions(&snapshot); retained->painting = FALSE;
    if (cuis_call6(CUIS_DISPLAY_LOCK,session,0,0,0,0,0) != E_OK) result = EACCDN;
    return result;
}
WORD aes_desktop_set(OBJECT *tree, WORD root, AESGLOBAL *global)
{
    AES_DESKTOP_STATE *retained;
    LONG session = aes_application_session(global), result;
    if (session < 0) return 0;
    retained = desktop_state(global);
    if (retained->painting || (tree && root < 0) ||
        (tree && !mt_objc_draw(tree,root,8,0,0,0,0,global)) ||
        !mt_wind_update(BEG_UPDATE,global)) return 0;
    result = cuis_call6(CUIS_BACKGROUND,session,1,0,0,0,0);
    if (result == E_OK) {
        retained->tree = tree; retained->root = tree ? root : ROOT; retained->installed = TRUE;
        free_regions(&retained->regions);
    }
    if (!mt_wind_update(END_UPDATE,global)) result = EACCDN;
    return result == E_OK;
}
WORD aes_desktop_get(OBJECT **tree, WORD *root, AESGLOBAL *global)
{
    AES_DESKTOP_STATE *retained;
    LONG session = aes_application_session(global), status;
    if (session < 0) return 0;
    retained = desktop_state(global);
    status = cuis_call6(CUIS_BACKGROUND,session,2,0,0,0,0);
    if (status < 0 || (retained->installed && !(status & 1))) return 0;
    if (!retained->installed) {
        CUIS_DISPLAY_STATE state;
        if (cuis_call6(CUIS_DISPLAY_INFO,(uintptr_t)&state,0,0,0,0,0) != E_OK ||
            !state.width || !state.height || state.background) return 0;
    }
    if (tree) *tree = retained->tree;
    if (root) *root = retained->root;
    return 1;
}
void *aes_screen_buffer(LONG *bytes, AESGLOBAL *global)
{
    AES_DESKTOP_STATE *retained;
    LAYOUT_METRICS m;
    LONG size;
    void *replacement;
    if (!aes_layout_metrics(&m,global) || m.wchar <= 0 || m.hchar <= 0 ||
        (LONG)m.wchar*m.hchar > 1024L*1024L/(640*4)) return NULL;
    retained = desktop_state(global);
    /* Native AES reserves 640 character cells for menu/alert saves. This
     * private buffer permits four bytes per pixel, including true colour. */
    size = 640L*m.wchar*m.hchar*4;
    if (size > retained->screen_bytes) {
        replacement = aes_temporary_alloc(size,global);
        if (!replacement) return NULL;
        if (retained->screen_buffer) (void)aes_resource_discard(retained->screen_buffer);
        retained->screen_buffer = replacement; retained->screen_bytes = size;
    }
    *bytes = retained->screen_bytes;
    return retained->screen_buffer;
}
