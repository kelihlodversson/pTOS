/* Packed surface compositor. SPDX-License-Identifier: GPL-2.0-or-later */
#include "emutos.h"
#include "cdis_compose.h"
#include "string.h"

static void invert_span(UBYTE *pixels, ULONG count, ULONG unit)
{
    ULONG pixel, channel, channels = unit == 4 ? 3 : unit;

    for (pixel = 0; pixel < count; pixel++, pixels += unit)
        for (channel = 0; channel < channels; channel++)
            pixels[channel] ^= 0xff;
}

static ULONG blend_channel(ULONG source, ULONG background)
{
    return (7 * source + 3 * background + 5) / 10;
}

static void blend_preview(const CDIS_LAYER *layer, LONG x, LONG y, ULONG count,
                          UBYTE *pixels, UBYTE format, ULONG unit)
{
    UBYTE source[64 * 4];
    ULONG lx = (ULONG)x - (ULONG)layer->x;
    ULONG ly = (ULONG)y - (ULONG)layer->y;

    while (count) {
        ULONG i, n = count < 64 ? count : 64;

        cdis_image_span(layer->image, lx, ly, n, source, format);
        for (i = 0; i < n; i++, pixels += unit) {
            UBYTE *src = source + i * unit;

            if (format == SCREEN_PIXEL_XRGB8888) {
                ULONG channel;
                for (channel = 0; channel < 3; channel++)
                    pixels[channel] = blend_channel(src[channel], pixels[channel]);
            } else {
                UWORD fg, bg, result;
                memcpy(&fg, src, sizeof(fg));
                memcpy(&bg, pixels, sizeof(bg));
                result = (blend_channel(fg >> 11, bg >> 11) << 11) |
                         (blend_channel((fg >> 5) & 63, (bg >> 5) & 63) << 5) |
                         blend_channel(fg & 31, bg & 31);
                memcpy(pixels, &result, sizeof(result));
            }
        }
        count -= n;
        lx += n;
    }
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
            BOOL invert = FALSE, invert_above_preview = FALSE;
            const CDIS_LAYER *preview = NULL;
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
                    if (layer->move_preview) {
                        preview = layer;
                        invert_above_preview = invert;
                        invert = FALSE;
                        continue;
                    }
                    cdis_image_span(layer->image,lx,ly,span,pixels,mode->pixel_format);
                }
                break;
            }
            /* An exposed span still contains the retained console backdrop. */
            if (invert) invert_span(pixels, end - x, unit);
            if (preview) {
                blend_preview(preview, x, y, end - x, pixels, mode->pixel_format, unit);
                if (invert_above_preview) invert_span(pixels, end - x, unit);
            }
            x = end;
        }
    }
}
