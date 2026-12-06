/* Standard GEM menu item APIs over caller-owned object trees.
 * Copyright (C) 2026 The pTOS development team. GPL version 2 or later. */
#include "libaes.h"
#include "gemerror.h"
#include "application.h"
#include "menu_bindings.h"
#include "app_context.h"
#include "overlay.h"
#include "string.h"

WORD aes_menu_apply(OBJECT *tree, WORD item, UWORD state, WORD draw, AESGLOBAL *global)
{
    AES_MENU_STATE *menu = &aes_app_context(global)->menu;
    LONG token, session;
    WORD ok;
    if (!draw || tree != menu->tree || !menu->surface)
        return mt_objc_change(tree,item,0,0,0,32767,32767,state,draw,global);
    session = aes_application_session(global);
    if (session < 0 || cuis_call6(CUIS_DISPLAY_LOCK,session,1,1,0,0,0) != E_OK) return 0;
    token = aes_paint_begin(global,menu->surface,0,0);
    ok = 0;
    if (token > 0) {
        ok = mt_objc_change(tree,item,0,0,0,menu->metrics.width,menu->height,state,draw,global);
        ok = aes_paint_end(global,token) && ok;
    }
    return cuis_call6(CUIS_DISPLAY_LOCK,session,0,0,0,0,0) == E_OK && ok;
}


static WORD change(OBJECT *tree, WORD item, UWORD bit, WORD set,
                   WORD draw, WORD check_disabled, AESGLOBAL *global)
{
    AESGLOBAL *aes_menu_global = global;
    WORD result;
    if (!tree || item < 0 || aes_application_session(global) < 0) return 0;
    result = aes_menu_change_core(aes_menu_global, tree,item,bit,set,draw,check_disabled);
    return result;
}
WORD mt_menu_icheck(OBJECT *tree, WORD item, WORD check, AESGLOBAL *global)
{ return change(tree,item,CHECKED,check,FALSE,FALSE,global); }

WORD mt_menu_ienable(OBJECT *tree, WORD item, WORD enable, AESGLOBAL *global)
{ return change(tree,item & 0x7fff,DISABLED,!enable,((UWORD)item & 0x8000) != 0,FALSE,global); }

WORD mt_menu_tnormal(OBJECT *tree, WORD item, WORD normal, AESGLOBAL *global)
{ return change(tree,item,SELECTED,!normal,TRUE,TRUE,global); }

WORD mt_menu_text(OBJECT *tree, WORD item, const char *text, AESGLOBAL *global)
{
    OBSPEC *spec;
    if (!tree || item < 0 || !text || aes_application_session(global) < 0) return 0;
    spec = &tree[item].ob_spec;
    if (tree[item].ob_flags & OF_INDIRECT) spec = spec->indirect;
    if (!spec || !spec->free_string) return 0;
    /* Like native AES, copy into the existing caller-owned menu buffer.
     * The caller supplies enough room, including the terminating NUL. */
    strcpy(spec->free_string,text);
    return 1;
}
