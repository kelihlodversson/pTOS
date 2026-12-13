/* Standard menu bars: caller-owned GEM trees, native painting and tracking.
 * Copyright (C) 2026 The pTOS development team. GPL version 2 or later. */
#include "libaes.h"
#include "object_helpers.h"
#include "gemerror.h"
#include "application.h"
#include "app_context.h"
#include "transport.h"
#include "layout.h"
#include "menu_bindings.h"
#include "resource_context.h"
#include "menubar.h"
#include "gemmenubar.h"
#include "gemobjbounds.h"
#include "gemobjtree.h"
#include "overlay.h"
#include "string.h"

static BOOL has_tree(AESGLOBAL *global)
{
    const AES_MENU_STATE *menu = &aes_app_context(global)->menu;
    if (!menu->entries) return FALSE;
    if (menu->tree) return TRUE;
#if !defined(__m68k__)
    return aes_classic_menu_registered(global);
#else
    return FALSE;
#endif
}

BOOL aes_menu_registered(AESGLOBAL *global)
{
    AES_MENU_STATE *retained = &aes_app_context(global)->menu;
    return has_tree(global) && !retained->busy;
}
BOOL aes_menu_listening(AESGLOBAL *global)
{
    AES_MENU_STATE *retained = &aes_app_context(global)->menu;
    return has_tree(global) && !retained->busy && !retained->pending;
}
static WORD draw_menu(OBJECT *tree, WORD start, WORD depth, const GRECT *clip, AESGLOBAL *global)
{
#if !defined(__m68k__)
    if (!tree) return aes_classic_menu_draw(global,start,depth,clip);
#endif
    return mt_objc_draw(tree,start,depth,clip->g_x,clip->g_y,clip->g_w,clip->g_h,global);
}

static BOOL paint(AESGLOBAL *global)
{
    AES_MENU_STATE *retained = &aes_app_context(global)->menu;
    LONG token = aes_paint_begin(global,retained->surface,0,0);
    OBJECT line = {-1,-1,-1,G_BOX,0,0,{0},0,0,0,1};
    BOOL ok;
    GRECT clip;
    if (token < 0) return FALSE;
    line.ob_spec.index = 0x71;
    line.ob_y = retained->height-1;
    line.ob_width = retained->metrics.width;
    clip = (GRECT){0,0,line.ob_width,retained->height};
    ok = draw_menu(retained->tree,1,2,&clip,global) &&
         mt_objc_draw(&line,0,0,0,line.ob_y,line.ob_width,1,global);
    return aes_paint_end(global,token) && ok;
}
static BOOL menu_read(AESGLOBAL *global, WORD index, OBJECT *object)
{
    AES_MENU_STATE *menu = &aes_app_context(global)->menu;
    if (index < 0 || index >= (LONG)menu->count+(menu->tracking_source ? 8 : 0)) return FALSE;
#if !defined(__m68k__)
    if (!menu->tree) return aes_classic_menu_read(global,index,object);
#endif
    *object = menu->tree[index];
    return TRUE;
}

static WORD menu_find(AESGLOBAL *global, WORD root, WORD depth, WORD x, WORD y)
{
    OBJECT *tree = aes_app_context(global)->menu.tree;
#if !defined(__m68k__)
    if (!tree) return aes_classic_menu_find(global,root,depth,x,y);
#endif
    return aes_object_find(tree,root,depth,x,y);
}

static BOOL menu_enabled(AESGLOBAL *global, WORD index)
{
    OBJECT object;
    return menu_read(global,index,&object) && !(object.ob_state & DISABLED) &&
           !(object.ob_flags & HIDETREE);
}

static BOOL menu_set_state(AESGLOBAL *global, WORD index, UWORD state, const GRECT *clip)
{
    OBJECT *tree = aes_app_context(global)->menu.tree;
#if !defined(__m68k__)
    if (!tree) return aes_classic_menu_state(global,index,state,clip);
#endif
    if (!clip) {
        tree[index].ob_state = state;
        return TRUE;
    }
    return mt_objc_change(tree,index,0,clip->g_x,clip->g_y,clip->g_w,clip->g_h,state,1,global);
}

static void clear_menu_selection(AESGLOBAL *global, WORD index)
{
    OBJECT object;
    if (menu_read(global,index,&object)) (void)menu_set_state(global,index,object.ob_state & ~SELECTED,NULL);
}

static BOOL dropdown_rectangle(AESGLOBAL *global, const OBJECT *o, WORD sx, WORD sy, GRECT *rect)
{
    AES_MENU_STATE *retained = &aes_app_context(global)->menu;
    OBSPEC spec;
    LONG x = sx, y = sy, right, bottom, pad;
    if ((o->ob_flags & INDIRECT) && !o->ob_spec.indirect) return FALSE;
    spec = o->ob_flags & INDIRECT ? *o->ob_spec.indirect : o->ob_spec;
    pad = spec.obspec.framesize;
    if (pad > 127) pad -= 256;
    if (pad < 0) pad = -pad;
    pad = 8+3*pad;
    right = x+o->ob_width+pad; bottom = y+o->ob_height+pad;
    x -= pad; y -= pad;
    if (x < 0) x = 0;
    if (y < retained->height) y = retained->height;
    if (right > retained->metrics.width) right = retained->metrics.width;
    if (bottom > retained->metrics.height) bottom = retained->metrics.height;
    if (x >= right || y >= bottom) return FALSE;
    rect->g_x = x; rect->g_y = y; rect->g_w = right-x; rect->g_h = bottom-y;
    return TRUE;
}

static BOOL dropdown_bounds(WORD object, GRECT *rect, AESGLOBAL *global)
{
    AES_MENU_STATE *retained = &aes_app_context(global)->menu;
    OBJECT item;
    WORD x, y;
    if (!menu_read(global,object,&item)) return FALSE;
#if !defined(__m68k__)
    if (!retained->tree) {
        if (!aes_classic_menu_offset(global,object,&x,&y)) return FALSE;
    } else
#endif
    ob_offset(retained->tree,object,&x,&y);
    return dropdown_rectangle(global,&item,x,y,rect);
}

static WORD paint_state(AESGLOBAL *global, WORD item, UWORD state, const GRECT *clip)
{
    AES_MENU_STATE *menu = &aes_app_context(global)->menu;
    GRECT strip = {0,0,menu->metrics.width,menu->height};
    LONG token = 0;
    WORD ok;
    if (!clip) {
        token = aes_paint_begin(global,menu->surface,0,0);
        if (token <= 0) return 0;
        clip = &strip;
    }
    ok = menu_set_state(global,item,state,clip);
    return (!token || aes_paint_end(global,token)) && ok;
}

static BOOL is_strip_object(const AES_MENU_STATE *menu, WORD item)
{
    WORD i;
    if (item <= 2) return TRUE;
    for (i = 0; i < menu->pairs; i++)
        if (menu->entries[i].title == item) return TRUE;
    return FALSE;
}

static BOOL is_active_dropdown_object(const AES_MENU_STATE *menu, WORD item, AESGLOBAL *global)
{
    WORD child, i;
    OBJECT object;
    if (!menu->dropdown) return FALSE;
    if (menu->dropdown == item) return TRUE;
    if (!menu_read(global,menu->dropdown,&object)) return FALSE;
    child = object.ob_head;
    for (i = 0; i < menu->count && child >= 0 && child < menu->count && child != menu->dropdown; i++) {
        if (child == item) return TRUE;
        if (!menu_read(global,child,&object)) return FALSE;
        child = object.ob_next;
    }
    return FALSE;
}

#if !defined(__m68k__)
BOOL aes_classic_menu_repaint(AESGLOBAL *global, WORD item, aes_classic_menu_change change, void *context)
{
    AES_MENU_STATE *menu = &aes_app_context(global)->menu;
    const GRECT strip = {0,0,menu->metrics.width,menu->height};
    LONG session, token = 0;
    BOOL ok;
    const GRECT *clip = NULL;

    if (!menu->entries || menu->tree) return change(context,NULL);
    if (!is_strip_object(menu,item) &&
        (menu->entries[0].menu == menu->dropdown || !is_active_dropdown_object(menu,item,global))) return change(context,NULL);
    session = aes_application_session(global);
    if (session < 0 || cuis_call6(CUIS_DISPLAY_LOCK,session,1,1,0,0,0) != E_OK) return FALSE;
    if (is_strip_object(menu,item)) {
        token = aes_paint_begin(global,menu->surface,0,0);
        if (token > 0) clip = &strip;
    } else {
        clip = &menu->dropdown_clip;
    }
    ok = clip && change(context,clip);
    if (token > 0 && !aes_paint_end(global,token)) ok = FALSE;
    if (cuis_call6(CUIS_DISPLAY_LOCK,session,0,0,0,0,0) != E_OK) ok = FALSE;
    return ok;
}
#endif

WORD aes_menu_apply(OBJECT *tree, WORD item, UWORD state, WORD draw, AESGLOBAL *global)
{
    AES_MENU_STATE *menu = &aes_app_context(global)->menu;
    LONG session;
    WORD ok;
    if (!draw || (tree != menu->tree && tree != menu->tracking_source))
        return mt_objc_change(tree,item,0,0,0,32767,32767,state,draw,global);
    session = aes_application_session(global);
    if (session < 0 || cuis_call6(CUIS_DISPLAY_LOCK,session,1,1,0,0,0) != E_OK) return 0;
    if (tree != menu->tree && tree != menu->tracking_source)
        ok = mt_objc_change(tree,item,0,0,0,32767,32767,state,draw,global);
    else {
        if (is_strip_object(menu,item))
            ok = paint_state(global,item,state,NULL);
        else if (is_active_dropdown_object(menu,item,global))
            ok = paint_state(global,item,state,&menu->dropdown_clip);
        else
            ok = mt_objc_change(menu->tree,item,0,0,0,0,0,state,0,global);
        if (ok && tree != menu->tree) tree[item].ob_state = state;
    }
    return cuis_call6(CUIS_DISPLAY_LOCK,session,0,0,0,0,0) == E_OK && ok;
}

static BOOL change(WORD object, BOOL selected, AESGLOBAL *global, const GRECT *clip)
{
    OBJECT item;
    UWORD state;
    if (!menu_read(global,object,&item)) return FALSE;
    state = item.ob_state;
    if (selected) state |= SELECTED; else state &= ~SELECTED;
    return paint_state(global,object,state,clip);
}
static WORD title_at(WORD x, WORD y, AESGLOBAL *global)
{
    AES_MENU_STATE *retained = &aes_app_context(global)->menu;
    WORD i, title;
    if (y < 0 || y >= retained->height) return NIL;
    title = menu_find(global,2,1,x,y);
    for (i = 0; i < retained->pairs; i++)
        if (retained->entries[i].title == title && menu_enabled(global,title)) return i;
    return NIL;
}
static BOOL flush(LONG session, BOOL block, AESGLOBAL *global)
{
    AES_MENU_STATE *retained = &aes_app_context(global)->menu;
    LONG result;
    if (!retained->pending) return TRUE;
    result = cuis_call6(CUIS_STREAM_WRITE,retained->message[0] == AC_OPEN ? retained->recipient : session,
                        (uintptr_t)retained->message,CUIS_STREAM_WORDS | sizeof(retained->message),
                        retained->message[0] == AC_OPEN && retained->recipient != session && block,(UQUAD)session+1,0);
    if (result == 16) { retained->pending = FALSE; return TRUE; }
    /* A selected accessory may exit while its queue is full. Its session
     * handle is never recycled; discard instead of opening a replacement. */
    if (retained->message[0] == AC_OPEN && result == EACCDN) {
        CUIS_PEER_STATE target;
        if (cuis_call6(CUIS_PEER_QUERY,session,retained->recipient,CUIS_PEER_BY_ENDPOINT,(uintptr_t)&target,0,0) == EFILNF) {
            retained->pending = FALSE;
            return TRUE;
        }
    }
    return result == EAGAIN;
}
static BOOL refresh(AESGLOBAL *global)
{
    AES_MENU_STATE *retained = &aes_app_context(global)->menu;
    WORD pairs;
#if !defined(__m68k__)
    if (!retained->tree) pairs = aes_classic_menu_index(global,NULL,0);
    else
#endif
    pairs = mn_bar_index(retained->tree,retained->count,NULL,0);
    MENU_BAR_ENTRY *entries = retained->entries;
    UBYTE *seen;
    BOOL valid;
    if (!pairs) return FALSE;
    if (pairs != retained->pairs) {
        entries = aes_temporary_alloc((LONG)pairs*sizeof(*entries)+(retained->count+7L)/8,global);
        if (!entries) return FALSE;
    }
    seen = (UBYTE *)(entries+pairs);
#if !defined(__m68k__)
    if (!retained->tree)
        valid = aes_classic_menu_admit(global,seen,(retained->count+7L)/8) &&
                aes_classic_menu_index(global,entries,pairs) == pairs;
    else
#endif
    valid = mn_bar_admit(retained->tree,retained->count,seen,(retained->count+7L)/8) &&
            mn_bar_index(retained->tree,retained->count,entries,pairs) == pairs;
    if (!valid) {
        if (entries != retained->entries) (void)aes_resource_discard(entries);
        return FALSE;
    }
    if (entries != retained->entries) (void)aes_resource_discard(retained->entries);
    retained->entries = entries; retained->pairs = pairs;
    return TRUE;
}
LONG aes_menu_flush(AESGLOBAL *global)
{
    LONG session = aes_application_session(global);
    if (session < 0) return EACCDN;
    return !has_tree(global) || flush(session,FALSE,global) ? E_OK : EACCDN;
}
void aes_menu_reset(AESGLOBAL *global)
{
    AES_MENU_STATE *retained = &aes_app_context(global)->menu;
    if (retained->entries) (void)aes_resource_discard(retained->entries);
    if (retained->surface) aes_vdi_surface_unmap(retained->surface);
    memset(retained,0,sizeof(*retained));
}

static BOOL native_menu_read(void *context, WORD index, OBJECT *object)
{
    *object = ((const OBJECT *)context)[index];
    return TRUE;
}

static BOOL menu_width(OBJECT *tree, WORD width, AESGLOBAL *global)
{
#if !defined(__m68k__)
    if (!tree) return aes_classic_menu_width(global,width);
#else
    (void)global;
#endif
    tree[1].ob_width = width;
    return TRUE;
}

static WORD menu_bar(OBJECT *tree, WORD show, AESGLOBAL *global, WORD entries_count,
                     MENU_BAR_READ read, void *context, BOOL *changed)
{
    AES_MENU_STATE *retained;
    LONG session = aes_application_session(global);
    AES_MENU_STATE next = { 0 }, old;
    LONG count, bytes, ticket = 0;
    WORD original_width = 0, i;
    UBYTE *seen;
    OBJECT root, bar, active;
    const GRECT check = {0,0,0,0};
    GRECT rect;
    int fd = -1;
    BOOL locked = FALSE, staged = FALSE, installed = FALSE, ok = FALSE;
    *changed = FALSE;
    if (session < 0 || (show != 0 && show != 1)) return 0;
    retained = &aes_app_context(global)->menu;
    if (retained->busy) return 0;
    if (!flush(session,FALSE,global) || retained->pending) return 0;
    old = *retained;
    if (!show) {
        if (cuis_call6(CUIS_DISPLAY_LOCK,session,1,0,0,0,0) != E_OK) return 0;
        ticket = cuis_call6(CUIS_SURFACE_BEGIN,session,0,0,0,0,0);
        ok = ticket > 0 && cuis_call6(CUIS_SURFACE_END,session,ticket,1,0,0,0) == E_OK;
        if (ok) { aes_menu_reset(global); *changed = TRUE; }
        else if (ticket > 0) (void)cuis_call6(CUIS_SURFACE_END,session,ticket,0,0,0,0);
        return cuis_call6(CUIS_DISPLAY_LOCK,session,0,0,0,0,0) == E_OK && ok;
    }
    if (!aes_layout_metrics(&next.metrics,global)) return 0;
    count = entries_count;
    if (tree) {
        for (count = 0; count < 32767; count++) if (tree[count].ob_flags & LASTOB) break;
        if (count == 32767) return 0;
        count++;
    }
    next.count = count; next.tree = tree; next.height = next.metrics.hbox;
    next.pairs = mn_bar_index_from(read,context,next.count,NULL,0);
    if (!next.pairs) return 0;
    bytes = (LONG)next.pairs*sizeof(MENU_BAR_ENTRY)+(next.count+7L)/8;
    next.entries = aes_temporary_alloc(bytes,global);
    if (!next.entries) return 0;
    seen = (UBYTE *)(next.entries+next.pairs);
    if (!mn_bar_admit_from(read,context,next.count,seen,(next.count+7L)/8) ||
        !mn_bar_index_from(read,context,next.count,next.entries,next.pairs)) goto done;
    /* Native menu_bar extends object 1 to the right screen edge. Keep all
     * accumulated origins representable before the shared WORD painter. */
    if (!read(context,0,&root) || !read(context,1,&bar) || !read(context,2,&active) ||
        root.ob_x || root.ob_y || bar.ob_x < 0 || bar.ob_y ||
        bar.ob_x >= next.metrics.width || bar.ob_height <= 0 || bar.ob_height > next.height ||
        active.ob_x < 0 || active.ob_y < 0 || active.ob_width <= 0 || active.ob_height <= 0 ||
        (LONG)bar.ob_x+active.ob_x+active.ob_width > next.metrics.width ||
        (LONG)active.ob_y+active.ob_height > next.height) goto done;
    original_width = bar.ob_width;
    if (!menu_width(tree,next.metrics.width-bar.ob_x,global)) goto done;
    if (!draw_menu(tree,1,2,&check,global)) goto rollback_width;
    for (i = 0; i < next.pairs; i++) if (!draw_menu(tree,next.entries[i].menu,1,&check,global))
        goto rollback_width;
    rect.g_x = rect.g_y = 0; rect.g_w = next.metrics.width; rect.g_h = next.height;
    if (aes_vdi_surface_create(rect.g_w,rect.g_h,CDIS_XRGB8888_LE,&fd,&next.surface) != E_OK) goto rollback_width;
    if (cuis_call6(CUIS_DISPLAY_LOCK,session,1,1,0,0,0) != E_OK) goto rollback_width;
    locked = TRUE;
    ticket = cuis_call6(CUIS_SURFACE_BEGIN,session,next.height,0,0,0,0);
    if (ticket <= 0) goto rollback_width;
    staged = TRUE;
    if (cuis_call6(CUIS_WINDOW_SURFACE,CUIS_REGION_MENU_BAR,fd,0,0,0,0) != E_OK) goto rollback_width;
    aes_vdi_surface_close(fd);
    fd = -1;
    *retained = next; retained->busy = TRUE;
    ok = paint(global);
    if (ok) {
        if (cuis_call6(CUIS_SURFACE_END,session,ticket,1,0,0,0) != E_OK) ok = FALSE;
        else { staged = FALSE; installed = TRUE; *changed = TRUE; retained->busy = FALSE; }
    }
    if (!ok) {
        (void)cuis_call6(CUIS_SURFACE_END,session,ticket,0,0,0,0);
        staged = FALSE; *retained = old;
        (void)menu_width(tree,original_width,global);
    }
    goto done;
rollback_width:
    (void)menu_width(tree,original_width,global);
done:
    if (staged) (void)cuis_call6(CUIS_SURFACE_END,session,ticket,0,0,0,0);
    if (locked && cuis_call6(CUIS_DISPLAY_LOCK,session,0,0,0,0,0) != E_OK) ok = FALSE;
    if (installed && retained->entries == next.entries) {
        if (old.entries) (void)aes_resource_discard(old.entries);
        if (old.surface) aes_vdi_surface_unmap(old.surface);
        next.entries = NULL;
        next.surface = NULL;
    }
    if (next.entries) (void)aes_resource_discard(next.entries);
    if (next.surface) aes_vdi_surface_unmap(next.surface);
    if (fd >= 0) aes_vdi_surface_close(fd);
    return ok;
}

WORD mt_menu_bar(OBJECT *tree, WORD show, AESGLOBAL *global)
{
    BOOL changed;
    if (show && !tree) return 0;
    return menu_bar(tree,show,global,0,native_menu_read,tree,&changed);
}

#if !defined(__m68k__)
WORD aes_menu_bar_from(WORD count, AESGLOBAL *global, aes_menu_source read, void *context, BOOL *installed)
{
    return menu_bar(NULL,count != 0,global,count,read,context,installed);
}
#endif

typedef struct {
    OBJECT *tree;
#if !defined(__m68k__)
    void *classic_payload;
    OBJECT compact[9];
    WORD original_about;
#endif
    LONG owners[6];
    WORD slots[6], count, first;
    char labels[6][CUIS_ENTRY_BYTES];
} DESK_MENU;

static void release_desk(DESK_MENU *desk)
{
#if !defined(__m68k__)
    if (desk->classic_payload) aes_classic_desk_release(desk->classic_payload);
    if (desk->tree == desk->compact) {
        desk->classic_payload = NULL;
        desk->tree = NULL;
        return;
    }
#endif
    if (desk->tree) (void)aes_resource_discard(desk->tree);
    desk->tree = NULL;
}

static BOOL desk_menu(LONG session, DESK_MENU *desk, AESGLOBAL *global)
{
    AES_MENU_STATE *retained = &aes_app_context(global)->menu;
    WORD i, box = retained->entries[0].menu, about;
    OBJECT box_object;
    WORD separator, width, x, y;
    LONG needed;
    const char *labels[6];
    OBJECT *tree;
    memset(desk,0,sizeof(*desk));
    if (!menu_read(global,box,&box_object)) return FALSE;
    about = box_object.ob_head;
    if (about < 0 || about >= retained->count) return TRUE; /* Empty custom Desk menu. */
    for (i = 0; i < 6; i++) {
        CUIS_ENTRY_STATE entry;
        LONG result = cuis_call6(CUIS_ENTRY_INFO,session,i,0,(uintptr_t)&entry,0,0);
        if (result == EFILNF || result == EAGAIN) continue;
        if (result != E_OK) return FALSE;
        /* Native entries are opaque. The Desk menu displays nonempty,
         * terminated GEM titles and skips unrelated binary data. */
        if (entry.bytes <= 1 || entry.bytes > sizeof(entry.data) || entry.data[entry.bytes-1] ||
            strlen(entry.data) != entry.bytes-1) continue;
        memcpy(desk->labels[desk->count],entry.data,entry.bytes);
        desk->owners[desk->count] = entry.owner; desk->slots[desk->count++] = i;
    }
    if (retained->metrics.hchar <= 0 || retained->metrics.hchar > 4095) return FALSE;
#if !defined(__m68k__)
    if (!retained->tree) {
        if (!aes_classic_menu_offset(global,box,&x,&y)) return FALSE;
        desk->classic_payload = aes_classic_desk_item(global,about,&desk->compact[1]);
        if (!desk->classic_payload) return FALSE;
        desk->original_about = about;
        tree = desk->compact;
        tree[0] = box_object;
        tree[0].ob_next = NIL;
        tree[0].ob_x = x; tree[0].ob_y = y;
        tree[1].ob_head = tree[1].ob_tail = NIL;
        tree[1].ob_flags &= ~LASTOB;
        box = 0; about = 1; separator = 2;
    } else
#endif
    {
        if (retained->count > 32759) return FALSE;
        tree = aes_temporary_alloc(((LONG)retained->count+8)*sizeof(*tree),global);
        if (!tree) return FALSE;
        memcpy(tree,retained->tree,(LONG)retained->count*sizeof(*tree));
        ob_offset(tree,box,&x,&y);
        separator = retained->count;
        tree[retained->count-1].ob_flags &= ~LASTOB;
    }
    desk->tree = tree;
    desk->first = separator+1;
    width = tree[box].ob_width;
    if (x < 0 || x >= retained->metrics.width) return FALSE;
    for (i = 0; i < desk->count; i++) {
        needed = ((LONG)strlen(desk->labels[i])+1)*retained->metrics.wchar;
        if (needed > width) width = needed < retained->metrics.width-x ? needed : retained->metrics.width-x;
    }
    tree[about].ob_height = retained->metrics.hchar;
    for (i = 0; i <= desk->count; i++) {
        tree[separator+i] = tree[about];
        tree[separator+i].ob_flags = 0;
        tree[separator+i].ob_type = G_STRING;
        tree[separator+i].ob_state = i ? 0 : DISABLED;
        tree[separator+i].ob_x = tree[about].ob_x;
        tree[separator+i].ob_y = (i+1)*retained->metrics.hchar;
        tree[separator+i].ob_width = width;
        tree[separator+i].ob_spec.free_string = "--------------------";
        if (i) labels[i-1] = desk->labels[i-1];
    }
    tree[box].ob_width = width;
    tree[separator+desk->count].ob_flags |= LASTOB;
    mn_desk_items(tree,box,about,separator,labels,desk->count,retained->metrics.hchar);
    return TRUE;
}

static BOOL dropdown_change(AESGLOBAL *global, OBJECT *compact, WORD index, BOOL selected,
                             const GRECT *clip)
{
    UWORD state;
    if (!compact) {
        if (clip) return change(index,selected,global,clip);
        clear_menu_selection(global,index);
        return TRUE;
    }
    state = compact[index].ob_state;
    state = selected ? state | SELECTED : state & ~SELECTED;
    if (!clip) {
        compact[index].ob_state = state;
        return TRUE;
    }
    return mt_objc_change(compact,index,0,clip->g_x,clip->g_y,clip->g_w,clip->g_h,state,1,global);
}

static WORD dropdown_find(AESGLOBAL *global, OBJECT *compact, WORD root, WORD x, WORD y)
{
    WORD item = compact ? aes_object_find(compact,0,1,x,y) : menu_find(global,root,1,x,y);
    if (item <= ROOT || (!compact && item == root)) return NIL;
    if (compact)
        return (compact[item].ob_state & DISABLED) || (compact[item].ob_flags & HIDETREE) ? NIL : item;
    return menu_enabled(global,item) ? item : NIL;
}

LONG aes_menu_dispatch(AESGLOBAL *global)
{
    AES_MENU_STATE *retained;
    LONG session = aes_application_session(global), flags;
    WORD pair, current = NIL, active = NIL, candidate, title, item, mx, my, buttons, modifiers;
    WORD events, mouse[4];
    BOOL locked = FALSE, grabbed = FALSE, overlay = FALSE;
    BOOL claimed = FALSE, ok = TRUE, pressed;
    GRECT rect;
    AES_OVERLAY layer = {0};
    DESK_MENU desk = { 0 };
    OBJECT *original, *compact = NULL;
#if !defined(__m68k__)
    BOOL classic = FALSE;
#endif
    if (session < 0) return E_OK;
    retained = &aes_app_context(global)->menu;
    if (!has_tree(global) || retained->busy) return E_OK;
    if (!flush(session,FALSE,global)) return EACCDN;
    if (retained->pending) return E_OK;
    flags = cuis_call6(CUIS_SURFACE_STATUS,session,CUIS_SURFACE_PEEK,0,0,0,0);
    if (flags < 0) return flags;
    if (!(flags & CUIS_SURFACE_OWNED) || !(flags & (CUIS_SURFACE_DIRTY|CUIS_SURFACE_POINTER))) return E_OK;
    /* Recheck caller edits before any drawing can invoke an unsupported
     * payload or use stale title/dropdown correspondence. */
#if !defined(__m68k__)
    classic = !retained->tree;
#endif
    if (!refresh(global)) return EACCDN;
    original = retained->tree;
    retained->busy = TRUE;
    if (cuis_call6(CUIS_DISPLAY_LOCK,session,1,1,0,0,0) != E_OK) { ok = FALSE; goto done; }
    locked = TRUE;
    if (!aes_frames_suspend(global)) { ok = FALSE; goto done; }
    overlay = TRUE;
    flags = cuis_call6(CUIS_SURFACE_STATUS,session,CUIS_SURFACE_CLAIM,0,0,0,0);
    if (flags < 0) { ok = FALSE; goto done; }
    claimed = (flags & (CUIS_SURFACE_DIRTY|CUIS_SURFACE_POINTER)) != 0;
    if (!claimed) goto done;
    if ((flags & CUIS_SURFACE_DIRTY) && !paint(global)) { ok = FALSE; goto done; }
    if (!(flags & CUIS_SURFACE_POINTER)) goto done;
#if !defined(__m68k__)
    if (!classic)
#endif
    if (!desk_menu(session,&desk,global)) { ok = FALSE; goto done; }
    if (desk.tree) {
        retained->tracking_source = original;
        retained->tree = desk.tree;
    }
    if (!mt_graf_mkstate(&mx,&my,&buttons,&modifiers,global)) { ok = FALSE; goto done; }
    pair = title_at(mx,my,global);
    if (pair == NIL) goto done;
    if (cuis_call6(CUIS_MOUSE_LOCK,session,CUIS_MOUSE_FRESH,1,0,0,0) != E_OK) { ok = FALSE; goto done; }
    grabbed = TRUE; pressed = (buttons & 1) != 0;
    for (;;) {
        if (pair != NIL && pair != current) {
            retained->dropdown = 0;
            if (!aes_overlay_close(global,&layer)) { ok = FALSE; break; }
            if (active != NIL) { (void)dropdown_change(global,compact,active,FALSE,NULL); active = NIL; }
            if (current != NIL && !change(retained->entries[current].title,FALSE,global,NULL)) { ok = FALSE; break; }
#if !defined(__m68k__)
            if (classic) {
                release_desk(&desk);
                compact = NULL;
                if (pair == 0) {
                    if (!desk_menu(session,&desk,global)) { ok = FALSE; break; }
                    compact = desk.tree;
                }
            }
#endif
            current = pair;
            if (!change(retained->entries[current].title,TRUE,global,NULL) ||
                !(compact ? dropdown_rectangle(global,compact,compact->ob_x,compact->ob_y,&rect)
                          : dropdown_bounds(retained->entries[current].menu,&rect,global))) { ok = FALSE; break; }
            if (!aes_overlay_open(global,&rect,&layer)) { ok = FALSE; break; }
            retained->dropdown = retained->entries[current].menu;
            retained->dropdown_clip = rect;
            if (!(compact ? draw_menu(compact,ROOT,1,&rect,global)
                          : draw_menu(retained->tree,retained->dropdown,1,&rect,global)) ||
                !aes_overlay_show(&layer)) { ok = FALSE; break; }
        }
        candidate = dropdown_find(global,compact,retained->entries[current].menu,mx,my);
        if (candidate != active) {
            if (active != NIL && !dropdown_change(global,compact,active,FALSE,&rect)) { ok = FALSE; break; }
            active = NIL;
            if (candidate != NIL) {
                if (!dropdown_change(global,compact,candidate,TRUE,&rect)) { ok = FALSE; break; }
                active = candidate;
            }
        }
        events = mt_evnt_multi_16(MU_M1|MU_BUTTON,1,255,pressed ? 0 : 1,1,mx,my,1,1,
                               0,0,0,0,0,NULL,0,mouse,mouse+1,mouse+2,mouse+3,NULL,NULL,global);
        if (!events) { ok = FALSE; break; }
        mx = mouse[0]; my = mouse[1]; modifiers = mouse[3];
        pair = title_at(mx,my,global);
        if (events & MU_BUTTON) {
            if (!pressed) { pressed = TRUE; continue; }
            pressed = FALSE;
            item = dropdown_find(global,compact,retained->entries[current].menu,mx,my);
            if (pair != NIL) continue;
            if (item > 0) {
                title = retained->entries[current].title;
                memset(retained->message,0,sizeof(retained->message));
                retained->message[0] = MN_SELECTED; retained->message[3] = title; retained->message[4] = item;
                {
                    uintptr_t tree_address = (uintptr_t)original;
#if !defined(__m68k__)
                    if (classic) tree_address = aes_classic_menu_address(global);
#endif
                    retained->message[5] = tree_address >> 16;
                    retained->message[6] = tree_address;
                }
#if !defined(__m68k__)
                if (compact && item == 1) retained->message[4] = desk.original_about;
#endif
                retained->message[7] = retained->entries[current].menu;
                if (current == 0 && desk.tree && item >= desk.first && item < desk.first+desk.count) {
                    retained->message[0] = AC_OPEN; retained->message[1] = global->ap_id;
                    retained->message[3] = 0; retained->message[4] = desk.slots[item-desk.first];
                    retained->message[5] = retained->message[6] = retained->message[7] = 0;
                    retained->recipient = desk.owners[item-desk.first];
                }
                retained->pending = TRUE;
            }
            break;
        }
    }
done:
    if (active != NIL) (void)dropdown_change(global,compact,active,FALSE,NULL);
    retained->dropdown = 0;
    if (!aes_overlay_close(global,&layer)) ok = FALSE;
    if (current != NIL && (!retained->pending || !ok || retained->message[0] == AC_OPEN) && !change(retained->entries[current].title,FALSE,global,NULL)) ok = FALSE;
    if (grabbed && cuis_call6(CUIS_MOUSE_LOCK,session,0,0,0,0,0) != E_OK) ok = FALSE;
    if (claimed && cuis_call6(CUIS_SURFACE_STATUS,session,CUIS_SURFACE_SETTLE,ok,0,0,0) != E_OK) ok = FALSE;
    if (overlay) aes_frames_resume(global);
    retained->tree = original;
    retained->tracking_source = NULL;
    if (locked && cuis_call6(CUIS_DISPLAY_LOCK,session,0,0,0,0,0) != E_OK) ok = FALSE;
    release_desk(&desk);
    retained->busy = FALSE;
    if (!ok) {
        retained->pending = FALSE;
        if (current != NIL) clear_menu_selection(global,retained->entries[current].title);
        return EACCDN;
    }
    if (current != NIL && retained->pending && retained->message[0] == MN_SELECTED) {
        WORD index = retained->entries[current].title;
        OBJECT title_object;
        if (menu_read(global,index,&title_object))
            (void)menu_set_state(global,index,title_object.ob_state | SELECTED,NULL);
    }
    return flush(session,TRUE,global) ? E_OK : EACCDN;
}
