/* A file selector owns all of its writable resource and search state. */
#ifndef LIBAES_FSEL_CONTEXT_H
#define LIBAES_FSEL_CONTEXT_H
#include "emutos.h"
#include "libaes.h"
#include "bdosdefs.h"
#include "layout.h"
#include "overlay.h"
#include "gem_rsc.h"
/* The private selector tree ends at FSCANCEL in the resource. */
#define FS_SORT (FSCANCEL+1)
typedef struct aes_fsel_call {
    AESGLOBAL *global;
    AES_OVERLAY layer;
    LONG session;
    BOOL ok, display, mouse, keyboard, overlay;
    OBJECT objects[RS_NOBS], *trees[1];
    TEDINFO teds[RS_NTED], sort_text;
    char text[RS_TEXT_BYTES];
    GRECT bounds;
    LAYOUT_METRICS metrics;
    LONG drives;
} FSEL_CONTEXT;
BOOL aes_fsel_prepare(FSEL_CONTEXT *c, AESGLOBAL *global);
BOOL aes_fsel_begin(FSEL_CONTEXT *c);
void aes_fsel_end(FSEL_CONTEXT *c);
void aes_fsel_start(FSEL_CONTEXT *aes_fsel);
#endif
