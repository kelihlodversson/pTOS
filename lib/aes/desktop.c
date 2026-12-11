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
 * registered subtree by ancestry so other drawing requires its own scope. */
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

#if !defined(__m68k__)
VDI_SURFACE *aes_desktop_classic_target(AESGLOBAL *global, uint32_t tree, WORD start)
{
    AES_DESKTOP_STATE *retained = desktop_state(global);
    return retained->surface && !aes_frames_suspended(global) &&
           aes_classic_desktop_contains(global,tree,start,retained->root) ? retained->surface : NULL;
}
#endif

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

/* The compositor clips the opaque desktop against visible surfaces. */
static WORD paint_desktop_tree(OBJECT *tree, WORD root, const GRECT *clip,
                               AESGLOBAL *global, VDI_SURFACE *target)
{
#if !defined(__m68k__)
    if (aes_classic_desktop_address(global)) return aes_classic_desktop_draw(global,target,root,clip);
#endif
    return aes_objc_draw_surface(tree,root,clip,global,target);
}

static LONG paint_desktop_surface(OBJECT *tree, WORD root, AESGLOBAL *global)
{
    AES_DESKTOP_STATE *retained = desktop_state(global);
    VDI_SURFACE *target;
    GRECT full;
    int fd;
    LONG result;

    if (!aes_desktop_geometry(&full,FALSE,global)) return EINVFN;
    if (retained->surface && retained->surface_width == full.g_w && retained->surface_height == full.g_h)
        return paint_desktop_tree(tree,root,&full,global,retained->surface) ? E_OK : EACCDN;

    result = aes_vdi_surface_create(full.g_w,full.g_h,CDIS_XRGB8888_LE,&fd,&target);
    if (result != E_OK) return result;
    retained->paint_fd = fd;
    result = paint_desktop_tree(tree,root,&full,global,target) ?
        cuis_call6(CUIS_WINDOW_SURFACE,CUIS_REGION_BACKGROUND,fd,0,0,CUIS_SURFACE_DRAWN,0) : EACCDN;
    aes_vdi_surface_close(fd);
    retained->paint_fd = 0;
    if (result != E_OK) {
        aes_vdi_surface_unmap(target);
        return result;
    }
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
    return E_OK;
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
    CUIS_RECT state;
    LONG session = aes_application_session(global), result;
    ULONG index;
    DESKTOP_REGION *item, **tail = head;
    if (session < 0) return FALSE;
    for (index = 0; ; index++) {
        result = cuis_call6(CUIS_REGION_INFO,CUIS_REGION_BACKGROUND,index,(uintptr_t)&state,0,0,0);
        if (!result) return TRUE;
        if (result < 0 || state.x < 0 || state.x > 32767 || state.y < 0 || state.y > 32767 ||
            state.width <= 0 || state.width > 32767 || state.height <= 0 || state.height > 32767 ||
            state.x+state.width > 32767 || state.y+state.height > 32767) return FALSE;
        item = aes_temporary_alloc(sizeof(*item),global);
        if (!item) return FALSE;
        item->next = NULL;
        item->rect.g_x = state.x; item->rect.g_y = state.y;
        item->rect.g_w = state.width; item->rect.g_h = state.height;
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
        if (!tree
#if !defined(__m68k__)
            && !aes_classic_desktop_address(global)
#endif
           ) {
            if (!aes_desktop_geometry(&full,FALSE,global)) result = EINVFN;
            else { fallback.ob_width = full.g_w; fallback.ob_height = full.g_h; tree = &fallback; }
        }
        /* Clear before callbacks can invalidate the background again. */
        if (result == E_OK) result = cuis_call6(CUIS_BACKGROUND,session,3,0,0,0,0);
        if (result == E_OK)
            result = paint_desktop_surface(tree,retained->root,global);
        if (result != E_OK) (void)cuis_call6(CUIS_BACKGROUND,session,4,0,0,0,0);
    }
    retained->painting = FALSE;
    if (cuis_call6(CUIS_DISPLAY_LOCK,session,0,0,0,0,0) != E_OK) result = EACCDN;
    return result;
}
/* Consume the prepared classic descriptor even when installation fails. */
static WORD set_desktop(OBJECT *tree, void *classic, WORD root, AESGLOBAL *global)
{
    AES_DESKTOP_STATE *retained;
    LONG session = aes_application_session(global), result = EACCDN;
    if (session >= 0) {
        retained = desktop_state(global);
        if (!retained->painting && mt_wind_update(BEG_UPDATE,global)) {
            result = cuis_call6(CUIS_BACKGROUND,session,1,0,0,0,0);
            if (result == E_OK) {
                retained->tree = tree;
                retained->root = tree || classic ? root : ROOT;
                retained->installed = TRUE;
                free_regions(&retained->regions);
#if !defined(__m68k__)
                {
                    AES_CLASSIC_TREES *trees = aes_classic_trees(global);
                    void *previous = trees->desktop;
                    trees->desktop = classic;
                    classic = previous;
                }
#endif
            }
            if (!mt_wind_update(END_UPDATE,global)) result = EACCDN;
        }
    }
    if (classic) (void)aes_resource_discard(classic);
    return result == E_OK;
}

WORD aes_desktop_set(OBJECT *tree, WORD root, AESGLOBAL *global)
{
    if (aes_application_session(global) < 0 || desktop_state(global)->painting ||
        (tree && (root < 0 || !mt_objc_draw(tree,root,8,0,0,0,0,global)))) return 0;
    return set_desktop(tree,NULL,root,global);
}

#if !defined(__m68k__)
WORD aes_desktop_set_classic(void *classic, WORD root, AESGLOBAL *global)
{
    return set_desktop(NULL,classic,root,global);
}
#endif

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
    if (tree) {
        *tree = retained->tree;
#if !defined(__m68k__)
        if (!*tree) *tree = (OBJECT *)(uintptr_t)aes_classic_desktop_address(global);
#endif
    }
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
