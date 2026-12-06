/* Temporary CDIS layers for AES modal drawing. */
#ifndef LIBAES_OVERLAY_H
#define LIBAES_OVERLAY_H
#include "libaes.h"
#include "vdi_binding.h"

typedef struct {
    LONG window, token;
} AES_OVERLAY;

/* Requires the display lock. The caller draws before showing the overlay. */
BOOL aes_overlay_open(AESGLOBAL *global, const GRECT *rect, AES_OVERLAY *overlay);
BOOL aes_overlay_show(const AES_OVERLAY *overlay);
BOOL aes_overlay_close(AESGLOBAL *global, AES_OVERLAY *overlay);

LONG aes_paint_begin(AESGLOBAL *global, VDI_SURFACE *surface, WORD x, WORD y);
BOOL aes_paint_end(AESGLOBAL *global, LONG token);

#endif
