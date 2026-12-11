/* Ordinary GEM C calls over the application's own OBJECT array.
 * Copyright (C) 2026 The pTOS development team. GPL version 2 or later.
 */
#include "libaes.h"
#include "object_helpers.h"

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
