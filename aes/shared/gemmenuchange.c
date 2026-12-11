/* Native GEM menu state changes, shared with caller-local libaes.
 * Copyright 1999, Caldera Thin Clients, Inc.
 * Copyright 2002-2026 The EmuTOS development team. GPL version 2 or later. */
#include "aescontext.h"
#include "emutos.h"
#include "obdefs.h"
#include "gemmenu_state.h"
#include AES_MENU_BINDINGS

/*
 *  Routine to change the state of a particular object.  The change in
 *  state will not occur if the object is disabled and the chkdisabled
 *  parameter is set.  The object will be drawn with its new state only
 *  if the dodraw parameter is set.
 */
BOOL do_chg(AES_MENU_PARAM OBJECT *tree, WORD iitem, UWORD chgvalue,
             WORD dochg, WORD dodraw, WORD chkdisabled)
/* tree:         tree that holds item */
/* iitem:        item to affect       */
/* chgvalue:     bit value to change  */
/* dochg:        set or reset value   */
/* dodraw:       draw resulting change*/
/* chkdisabled:  only if item enabled */
{
    UWORD   curr_state;
    OBJECT  *obj;

    obj = tree + iitem;
    curr_state = obj->ob_state;
    if (chkdisabled && (curr_state & DISABLED) )
        return FALSE;

    curr_state = gem_menu_state(curr_state, chgvalue, dochg);

    if (dodraw)
        gsx_sclip(&gl_rzero);

    return MENU_APPLY(tree, iitem, curr_state, dodraw);
}


