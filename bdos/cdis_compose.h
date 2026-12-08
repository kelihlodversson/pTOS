/* Privileged scene snapshot supplied by the window manager. */
#ifndef PTOS_CDIS_COMPOSE_H
#define PTOS_CDIS_COMPOSE_H
#include "cdis_service.h"
#include "screen_mode.h"

typedef struct {
    CDIS_IMAGE *image;
    LONG x, y, width, height;
} CDIS_LAYER;

/* All rectangles are half open. The final layer covers the desktop. An
 * opaque window with no image reserves its pixels for a legacy client. */
typedef struct {
    LONG left, top, right, bottom;
} CDIS_RECT;
void cdis_copy_rows(UBYTE *destination, const UBYTE *source, ULONG pitch,
                    ULONG row_bytes, ULONG rows);
void cdis_compose_rows(const SCREEN_MODE_DESC *mode, UBYTE *base,
                       const CDIS_LAYER *layers, ULONG count, const CDIS_RECT *area);
#endif
