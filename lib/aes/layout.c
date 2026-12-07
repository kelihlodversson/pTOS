/* Standard GEM layout over private, read-only workstation queries.
 * Copyright (C) 2026 The pTOS development team. GPL version 2 or later. */
#include "libaes.h"
#include "gemerror.h"
#include "application.h"
#include "gemlayout.h"
#include "layout.h"
#include "gemobjop.h"

BOOL aes_cell_metrics(const VDI_DISPLAY_METRICS *display, LAYOUT_METRICS *m, WORD *wbox)
{
    LONG width;
    if (display->width <= 0 || display->height <= 0 || display->cell_width <= 0 ||
        display->cell_height <= 0 || display->cell_height > 32764) return FALSE;
    m->width = display->width; m->height = display->height;
    m->wchar = display->cell_width; m->hchar = display->cell_height; m->hbox = m->hchar+3;
    if (wbox) {
        if (display->pixel_width <= 0 || display->pixel_height <= 0) return FALSE;
        width = (LONG)m->hbox*display->pixel_height/display->pixel_width;
        if (width < (LONG)m->wchar+4) width = (LONG)m->wchar+4;
        if (width > 32767) return FALSE;
        *wbox = width;
    }
    return TRUE;
}

static BOOL layout_metrics(LAYOUT_METRICS *m, WORD *wbox, AESGLOBAL *global)
{
    VDI_DISPLAY_METRICS display;
    return aes_application_session(global) >= 0 && vdi_display_metrics(&display) == E_OK &&
           aes_cell_metrics(&display,m,wbox);
}

BOOL aes_layout_metrics(LAYOUT_METRICS *m, AESGLOBAL *global)
{
    return layout_metrics(m,NULL,global);
}
BOOL aes_frame_metrics(WORD *wbox, WORD *hbox, WORD *screen_width, WORD *screen_height, AESGLOBAL *global)
{
    LAYOUT_METRICS m;
    WORD width;
    if (!layout_metrics(&m,&width,global)) return FALSE;
    *wbox = width; *hbox = m.hbox;
    if (screen_width) *screen_width = m.width;
    if (screen_height) *screen_height = m.height;
    return TRUE;
}

short mt_rsrc_obfix(OBJECT *tree, short object, AESGLOBAL *global)
{
    LAYOUT_METRICS m;
    if (!tree || object < 0 || !aes_layout_metrics(&m,global)) return 0;
    rs_obfix_metrics(tree,object,m.wchar,m.hchar,m.width);
    return 1;
}


/* Overflow rejection belongs to the userspace adapter. The native shared
 * painter keeps its original WORD behavior and pays no ROM cost for this. */
static BOOL center_extent(OBJECT *root)
{
    LONG extra = root->ob_state & OUTLINED ? 6 : 0;
    WORD thickness, dummy;
    OBSPEC spec;
    GRECT rect;
    if (root->ob_state & SHADOWED) {
        ob_sst(root,ROOT,&spec,&dummy,&dummy,&dummy,&rect,&thickness);
        extra += thickness < 0 ? -2L*thickness : 2L*thickness;
    }
    return (LONG)root->ob_width+extra <= 32767 && (LONG)root->ob_height+extra <= 32767;
}

short mt_form_center_grect(OBJECT *tree, GRECT *rect, AESGLOBAL *global)
{
    LAYOUT_METRICS m;
    OBJECT root;
    GRECT bounds;
    if (!tree || !rect || tree[0].ob_width < 0 || tree[0].ob_height < 0 || !aes_layout_metrics(&m,global)) return 0;
    root = tree[0];
    if (!center_extent(&root)) return 0;
    ob_center_metrics(&root,&bounds,m.width,m.height,m.hbox);
    /* The native helper retains WORD geometry. Stage its result so an
     * unrepresentable outline/shadow extent cannot alter caller data. */
    if (bounds.g_w < 0 || bounds.g_h < 0) return 0;
    tree[0].ob_x = root.ob_x; tree[0].ob_y = root.ob_y;
    *rect = bounds;
    return 1;
}

short mt_form_center(OBJECT *tree, short *x, short *y, short *w, short *h, AESGLOBAL *global)
{
    GRECT bounds;
    if (!x || !y || !w || !h || !mt_form_center_grect(tree,&bounds,global)) return 0;
    *x = bounds.g_x; *y = bounds.g_y; *w = bounds.g_w; *h = bounds.g_h;
    return 1;
}
