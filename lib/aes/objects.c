/* Ordinary GEM C calls over the application's own OBJECT array.
 * Copyright (C) 2026 The pTOS development team. GPL version 2 or later.
 */
#include "libaes.h"
#include "object_helpers.h"

#include "string.h"

BOOL aes_object_map_parents_from(aes_object_links read, const void *context,
                                 unsigned int count, WORD *parents)
{
    unsigned int i;
    WORD child, last, next, head, tail;

    for (i = 0; i < count; i++) parents[i] = NIL;
    for (i = 0; i < count; i++) {
        if (!read(context,i,&next,&head,&tail) || next < NIL ||
            (next != NIL && (unsigned int)next >= count))
            return FALSE;
        child = head;
        last = NIL;
        if (child != NIL) {
            while (child != (WORD)i) {
                if (child <= ROOT || (unsigned int)child >= count || parents[child] != NIL ||
                    !read(context,child,&next,NULL,NULL))
                    return FALSE;
                parents[child] = (WORD)i;
                last = child;
                child = next;
            }
            if (last == NIL) return FALSE;
        }
        if (last != tail) return FALSE;
    }
    return TRUE;
}

static BOOL native_links(const void *context, WORD index, WORD *next, WORD *head, WORD *tail)
{
    const OBJECT *tree = context;
    *next = tree[index].ob_next;
    if (head) *head = tree[index].ob_head;
    if (tail) *tail = tree[index].ob_tail;
    return TRUE;
}

BOOL aes_object_map_parents(const OBJECT *tree, unsigned int count, WORD *parents)
{
    return aes_object_map_parents_from(native_links,tree,count,parents);
}

/* A tree may contain detached objects, which a later objc_add can attach.
 * Mark connected object indices and reject cycles in any detached subtree. */
BOOL aes_object_roots(const WORD *parents, UBYTE *state, unsigned int count)
{
    enum { VISITING = 1, CONNECTED, DETACHED };
    unsigned int i;
    WORD node;
    UBYTE result;

    memset(state,0,count);
    state[ROOT] = CONNECTED;
    for (i = 1; i < count; i++) {
        node = (WORD)i;
        while (node != NIL && !state[node]) {
            state[node] = VISITING;
            node = parents[node];
        }
        if (node != NIL && state[node] == VISITING) return FALSE;
        result = node != NIL && state[node] == CONNECTED ? CONNECTED : DETACHED;
        node = (WORD)i;
        while (node != NIL && state[node] == VISITING) {
            state[node] = result;
            node = parents[node];
        }
    }
    /* Normalize to booleans for operation-specific index checks. */
    for (i = 1; i < count; i++) state[i] = state[i] == CONNECTED;
    state[ROOT] = TRUE;
    return TRUE;
}
