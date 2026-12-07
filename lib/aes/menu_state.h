/* Retained menu-bar metadata and delivery state for one AES context. */
#ifndef LIBAES_MENU_STATE_H
#define LIBAES_MENU_STATE_H
#include "libaes.h"
#include "layout.h"
#include "vdi_binding.h"
#include "../../aes/shared/gemmenubar.h"
typedef struct {
    OBJECT *tree;
    OBJECT *tracking_source;
    MENU_BAR_ENTRY *entries;
    VDI_SURFACE *surface;
    WORD count, pairs, height, dropdown;
    LAYOUT_METRICS metrics;
    GRECT dropdown_clip;
    BOOL busy, pending;
    LONG recipient;
    WORD message[8];
} AES_MENU_STATE;
#endif
