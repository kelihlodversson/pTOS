/* Packed surface compositor. SPDX-License-Identifier: GPL-2.0-or-later */
#include "emutos.h"
#include "cdis_compose.h"
#include "string.h"

void cdis_copy_rows(UBYTE *destination, const UBYTE *source, ULONG pitch,
                    ULONG row_bytes, ULONG rows)
{
    ULONG row;

    if (row_bytes == pitch) {
        memcpy(destination, source, rows * pitch);
        return;
    }
    for (row = 0; row < rows; row++)
        memcpy(destination + row * pitch, source + row * pitch, row_bytes);
}

void cdis_compose_rows(const SCREEN_MODE_DESC *mode, UBYTE *base,
                       const CDIS_LAYER *layers, ULONG count, const CDIS_RECT *area)
{
    LONG x, y, left = area->left, top = area->top;
    LONG right = area->right, bottom = area->bottom;
    ULONG i, unit;

    if (!base || mode->layout != SCREEN_LAYOUT_PACKED ||
        mode->color_model != SCREEN_COLOR_TRUECOLOR) return;
    if (mode->pixel_format == SCREEN_PIXEL_XRGB8888) unit = 4;
    else if (mode->pixel_format == SCREEN_PIXEL_RGB565) unit = 2;
    else return;
    if (left < 0) left = 0;
    if (top < 0) top = 0;
    if (right > mode->width) right = mode->width;
    if (bottom > mode->height) bottom = mode->height;
    for (y = top; y < bottom; y++) {
        UBYTE *row = base + (ULONG)y * mode->pitch;
        for (x = left; x < right; ) {
            LONG end = right;
            BOOL invert = FALSE;
            UBYTE *pixels = row + (ULONG)x*unit;
            for (i = 0; i < count; i++) {
                const CDIS_LAYER *layer = &layers[i];
                /* CUIS validates each exclusive edge before publishing. */
                if (y < layer->y || y >= layer->y + layer->height ||
                    x >= layer->x + layer->width) continue;
                if (x < layer->x) {
                    if (end > layer->x) end = layer->x;
                    continue;
                }
                if (end > layer->x + layer->width) end = layer->x + layer->width;
                if (layer->image) {
                    ULONG lx = (ULONG)x - (ULONG)layer->x;
                    ULONG ly = (ULONG)y - (ULONG)layer->y;
                    BOOL opaque;
                    ULONG span = cdis_image_coverage(layer->image,lx,ly,end-x,&opaque);
                    end = x + span;
                    if (!opaque) continue;
                    if (cdis_image_is_invert(layer->image)) {
                        invert = !invert;
                        continue;
                    }
                    cdis_image_span(layer->image,lx,ly,span,pixels,mode->pixel_format);
                }
                break;
            }
            /* An exposed span still contains the retained console backdrop. */
            if (invert) {
                LONG pixel;
                ULONG channel, channels = unit == 4 ? 3 : unit;
                for (pixel = x; pixel < end; pixel++, pixels += unit)
                    for (channel = 0; channel < channels; channel++)
                        pixels[channel] ^= 0xff;
            }
            x = end;
        }
    }
}
