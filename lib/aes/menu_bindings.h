/* Compile the native menu state routine against ordinary GEM calls. */
#ifndef LIBAES_MENU_BINDINGS_H
#define LIBAES_MENU_BINDINGS_H
#include "libaes.h"
#define do_chg aes_menu_change_core
/* The public draw adapter supplies the full screen clip itself. */
#define gsx_sclip(rect) ((void)0)
#define MENU_APPLY(tree,item,state,draw) \
    aes_menu_apply(tree,item,state,draw,aes_menu_global)
WORD aes_menu_apply(OBJECT *tree, WORD item, UWORD state, WORD draw, AESGLOBAL *global);
BOOL aes_menu_change_core(AESGLOBAL *aes_menu_global, OBJECT *tree, WORD item, UWORD bit,
                         WORD set, WORD draw, WORD check_disabled);
#endif
