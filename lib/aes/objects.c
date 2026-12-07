/* Ordinary GEM C calls over the application's own OBJECT array.
 * Copyright (C) 2026 The pTOS development team. GPL version 2 or later.
 */
#include "libaes.h"
#include "object_helpers.h"
#include "../../aes/shared/gemobjbounds.h"
#include "../../aes/shared/gemobjtree.h"

BOOL aes_object_map_parents(const OBJECT *tree, unsigned int count, WORD *parents)
{
    unsigned int i;
    WORD child, last;

    for (i = 0; i < count; i++) parents[i] = NIL;
    for (i = 0; i < count; i++) {
        if (tree[i].ob_next < NIL ||
            (tree[i].ob_next != NIL && (unsigned int)tree[i].ob_next >= count))
            return FALSE;
        child = tree[i].ob_head;
        last = NIL;
        if (child != NIL) {
            while (child != (WORD)i) {
                if (child <= ROOT || (unsigned int)child >= count || parents[child] != NIL)
                    return FALSE;
                parents[child] = (WORD)i;
                last = child;
                child = tree[child].ob_next;
            }
            if (last == NIL) return FALSE;
        }
        if (last != tree[i].ob_tail) return FALSE;
    }
    return TRUE;
}

static WORD objc_add_local(OBJECT *tree, WORD parent, WORD child)
{
    if (parent < ROOT || child <= ROOT || parent == child) return 0;
    ob_add(tree, parent, child);
    return 1;
}
static WORD objc_delete_local(OBJECT *tree, WORD object)
{
    if (object <= ROOT) return 0;
    return ob_delete_local(tree, object);
}
static WORD objc_order_local(OBJECT *tree, WORD object, WORD position)
{
    return ob_order(tree, object, position);
}
static WORD objc_offset_local(OBJECT *tree, WORD object, WORD *x, WORD *y)
{
    WORD local_x, local_y;

    if (object < ROOT) return 0;
    ob_offset(tree, object, &local_x, &local_y);
    *x = local_x;
    *y = local_y;
    return 1;
}

static BOOL object_contains(const OBJECT *object, WORD x, WORD y, WORD mx, WORD my)
{
    LONG bx = x, by = y, width, height;
    ob_3d_bounds(object,0,TRUE,&bx,&by,&width,&height);
    return !(object->ob_flags & HIDETREE) && mx >= bx && my >= by &&
           mx < bx+width && my < by+height;
}

/* Scan siblings forward once and descend into the last matching child:
 * later siblings are drawn on top. No recursion or per-object scratch space.
 * Native 3D/outline expansion applies; shadowed objects keep logical hits. */
WORD aes_object_find(OBJECT *tree, WORD start, WORD depth, WORD mx, WORD my)
{
    WORD object = start, child, found, x, y, child_x, child_y;

    if (start < ROOT || depth < 0) return NIL;
    ob_offset(tree, start, &x, &y);
    if (!object_contains(&tree[object], x, y, mx, my)) return NIL;
    while (depth && tree[object].ob_head != NIL) {
        found = NIL;
        for (child = tree[object].ob_head; child != object; child = tree[child].ob_next) {
            child_x = x + tree[child].ob_x;
            child_y = y + tree[child].ob_y;
            if (object_contains(&tree[child], child_x, child_y, mx, my)) found = child;
        }
        if (found == NIL) break;
        object = found;
        x += tree[object].ob_x;
        y += tree[object].ob_y;
        depth--;
    }
    return object;
}

WORD mt_objc_add(OBJECT *tree, WORD parent, WORD child, AESGLOBAL *global)
{
    (void)global;
    return objc_add_local(tree, parent, child);
}
WORD mt_objc_delete(OBJECT *tree, WORD object, AESGLOBAL *global)
{
    (void)global;
    return objc_delete_local(tree, object);
}
WORD mt_objc_order(OBJECT *tree, WORD object, WORD position, AESGLOBAL *global)
{
    (void)global;
    return objc_order_local(tree, object, position);
}
WORD mt_objc_offset(OBJECT *tree, WORD object, WORD *x, WORD *y, AESGLOBAL *global)
{
    (void)global;
    return objc_offset_local(tree, object, x, y);
}
WORD mt_objc_find(OBJECT *tree, WORD start, WORD depth, WORD mx, WORD my, AESGLOBAL *global)
{
    (void)global;
    return aes_object_find(tree, start, depth, mx, my);
}
