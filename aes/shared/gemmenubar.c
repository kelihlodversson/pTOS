/* Standard GEM title/dropdown correspondence, derived from menu_sub().
 * Copyright 1999, Caldera Thin Clients, Inc.
 * Copyright 2002-2026 The EmuTOS development team. GPL version 2 or later. */
#include "gemmenubar.h"

/* Native menu trees reserve objects 0/1/2 for screen/bar/active titles.
 * Unlike the original title-number arithmetic, sibling traversal also
 * handles non-contiguous title and dropdown IDs without quadratic scans. */
#define MENU_BAR 1
#define MENU_ACTIVE 2
static BOOL node(WORD object, WORD count)
{
    return object >= 0 && object < count;
}
static BOOL box(const OBJECT *object)
{
    WORD type = object->ob_type & 255;
    return type == G_BOX || type == G_IBOX;
}
static BOOL read_node(MENU_BAR_READ read, void *context, WORD index, WORD count, OBJECT *object)
{
    return node(index,count) && read(context,index,object);
}

static WORD pairs(MENU_BAR_READ read, void *context, WORD count, MENU_BAR_ENTRY *output, WORD capacity)
{
    OBJECT root, bar, active, container, t, m;
    WORD menus, title, menu;
    LONG steps;
    if (count <= MENU_ACTIVE || !read(context,ROOT,&root) ||
        !read(context,MENU_BAR,&bar) || !read(context,MENU_ACTIVE,&active) ||
        root.ob_head != MENU_BAR || bar.ob_head != MENU_ACTIVE || bar.ob_tail != MENU_ACTIVE ||
        active.ob_next != MENU_BAR) return 0;
    menus = root.ob_tail;
    if (menus <= MENU_ACTIVE || !read_node(read,context,menus,count,&container) ||
        bar.ob_next != menus || container.ob_next != ROOT || !box(&container)) return 0;
    title = active.ob_head; menu = container.ob_head;
    /* A count bound also guarantees termination for malformed sibling chains. */
    for (steps = 1; steps <= count; steps++) {
        if (title <= MENU_ACTIVE || title == menus || menu <= MENU_ACTIVE || menu == menus ||
            !read_node(read,context,title,count,&t) || !read_node(read,context,menu,count,&m) ||
            (t.ob_type & 255) != G_TITLE || !box(&m) || t.ob_head != NIL || t.ob_tail != NIL) return 0;
        if (output) {
            if (steps > capacity) return 0;
            output[steps-1].title = title;
            output[steps-1].menu = menu;
        }
        if (t.ob_next == MENU_ACTIVE || m.ob_next == menus) {
            if (t.ob_next != MENU_ACTIVE || m.ob_next != menus ||
                active.ob_tail != title || container.ob_tail != menu) return 0;
            return steps;
        }
        title = t.ob_next; menu = m.ob_next;
    }
    return 0;
}

static BOOL read_native(void *context, WORD index, OBJECT *object)
{
    *object = ((const OBJECT *)context)[index];
    return TRUE;
}

WORD mn_bar_index_from(MENU_BAR_READ read, void *context, WORD count,
                       MENU_BAR_ENTRY *output, WORD capacity)
{
    WORD total = pairs(read,context,count,NULL,0);
    if (!total || capacity < 0 || (output && capacity < total)) return 0;
    return output ? pairs(read,context,count,output,capacity) : total;
}

WORD mn_bar_index(const OBJECT *tree, WORD count, MENU_BAR_ENTRY *output, WORD capacity)
{
    return tree ? mn_bar_index_from(read_native,(void *)tree,count,output,capacity) : 0;
}

/* A bounded bitset makes each reachable node unique without rescanning
 * parents or siblings. Orphan objects are allowed, as with objc_delete(). */
static BOOL claim(UBYTE *seen, WORD object, WORD count)
{
    UBYTE bit;
    if (!node(object,count)) return FALSE;
    bit = 1U << (object & 7);
    if (seen[object >> 3] & bit) return FALSE;
    seen[object >> 3] |= bit;
    return TRUE;
}
static BOOL item_payload(const OBJECT *object)
{
    OBSPEC spec;
    WORD n;
    /* Native drawing skips hidden objects, including their payloads. */
    if (object->ob_flags & HIDETREE) return TRUE;
    if ((object->ob_flags & INDIRECT) && !object->ob_spec.indirect) return FALSE;
    spec = object->ob_flags & INDIRECT ? *object->ob_spec.indirect : object->ob_spec;
    if (!spec.free_string || spec.index == -1L) return FALSE;
    if ((object->ob_type & 255) == G_USERDEF)
        return spec.userblk->ub_code != NULL;
    for (n = 0; n <= 127; n++) if (!spec.free_string[n]) return TRUE;
    return FALSE;
}
static BOOL box_spec(const OBJECT *object)
{
    return (object->ob_flags & HIDETREE) || !(object->ob_flags & INDIRECT) || object->ob_spec.indirect;
}
WORD mn_bar_admit_from(MENU_BAR_READ read, void *context, WORD count, UBYTE *scratch, ULONG bytes)
{
    WORD total, title, menu, container, i, item, last, type;
    OBJECT root, bar, active, boxes, node_data, drop;
    ULONG needed, n;
    if (!scratch || count <= MENU_ACTIVE) return 0;
    needed = ((ULONG)count+7)/8;
    if (bytes < needed || !(total = pairs(read,context,count,NULL,0)) ||
        !read(context,ROOT,&root) || !read(context,MENU_BAR,&bar) ||
        !read(context,MENU_ACTIVE,&active) ||
        !read_node(read,context,root.ob_tail,count,&boxes) ||
        !box(&root) || !box(&bar) || !box(&active) ||
        !box_spec(&root) || !box_spec(&bar) || !box_spec(&active) || !box_spec(&boxes)) return 0;
    for (n = 0; n < needed; n++) scratch[n] = 0;
    container = root.ob_tail;
    claim(scratch,ROOT,count); claim(scratch,MENU_BAR,count);
    claim(scratch,MENU_ACTIVE,count); claim(scratch,container,count);
    title = active.ob_head; menu = boxes.ob_head;
    for (i = 0; i < total; i++) {
        WORD next_title;
        if (!claim(scratch,title,count) || !claim(scratch,menu,count) ||
            !read(context,title,&node_data) || !item_payload(&node_data) ||
            (node_data.ob_flags & SUBMENU)) return 0;
        next_title = node_data.ob_next;
        if (!read(context,menu,&drop) || !box_spec(&drop)) return 0;
        item = drop.ob_head; last = NIL;
        while (item != menu && item != NIL) {
            if (!claim(scratch,item,count) || !read(context,item,&node_data)) return 0;
            type = node_data.ob_type & 255;
            /* Libraries such as CF-Lib draw separators with a USERBLK. */
            if ((type != G_STRING && type != G_TITLE && type != G_USERDEF) ||
                node_data.ob_head != NIL || node_data.ob_tail != NIL ||
                (node_data.ob_flags & SUBMENU) || !item_payload(&node_data)) return 0;
            last = item; item = node_data.ob_next;
        }
        if (drop.ob_tail != last || (last != NIL && item != menu) ||
            (last == NIL && item != NIL)) return 0;
        title = next_title; menu = drop.ob_next;
    }
    return total;
}

WORD mn_bar_admit(const OBJECT *tree, WORD count, UBYTE *scratch, ULONG bytes)
{
    return tree ? mn_bar_admit_from(read_native,(void *)tree,count,scratch,bytes) : 0;
}
