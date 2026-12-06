/*
 * vdi_user_raster.c - bounded caller-local memory raster operations
 *
 * Copyright (C) 2026 The pTOS development team.
 * This file is distributed under the GPL, version 2 or any later version.
 */
#include "vdi_service.h"
#include "vdi_bitmap.h"
#include "gemerror.h"

static UWORD packed_bytes(const VDI_USER_FDB *form)
{
    return !form->fd_stand && form->fd_nplanes >= 16 ? form->fd_nplanes / 8 : 0;
}

static void order(WORD *a, WORD *b)
{
    WORD temporary;

    if (*a > *b) {
        temporary = *a;
        *a = *b;
        *b = temporary;
    }
}

LONG vdi_user_raster_shape(VDI_SERVICE_RASTER_REQUEST *r,
                           ULONG *source_bytes, ULONG *destination_bytes)
{
    int i;

    *source_bytes = *destination_bytes = 0;
    if (r->reserved)
        return EINVAL;
    if (r->operation != 109 && r->operation != 110 && r->operation != 121)
        return EINVFN;
    /* Framebuffer surfaces need a separate display-service contract. */
    if (!r->source.fd_addr || !r->destination.fd_addr)
        return EINVFN;
    if (r->operation == 110) {
        if (r->source.fd_nplanes > 8)
            return EINVFN;
        if (r->source.fd_w != r->destination.fd_w ||
            r->source.fd_h != r->destination.fd_h ||
            r->source.fd_wdwidth != r->destination.fd_wdwidth ||
            r->source.fd_nplanes != r->destination.fd_nplanes)
            return EINVAL;
    } else {
        if (r->operation == 109) {
            if (r->mode < 0 || r->mode > 15 ||
                r->source.fd_nplanes != r->destination.fd_nplanes)
                return EINVAL;
        } else {
            /* Monochrome transparent copies have an unambiguous native
             * pen representation. Colour conversion is not inferred. */
            if (r->source.fd_nplanes != 1 || r->destination.fd_nplanes != 1)
                return EINVFN;
            if (r->mode < 1 || r->mode > 4 || r->foreground < 0 ||
                r->foreground > 1 || r->background < 0 || r->background > 1)
                return EINVAL;
        }
        for (i = 0; i < 8; i += 4) {
            order(&r->xy[i], &r->xy[i + 2]);
            order(&r->xy[i + 1], &r->xy[i + 3]);
        }
        if (r->xy[0] < 0 || r->xy[1] < 0 || r->xy[4] < 0 || r->xy[5] < 0 ||
            r->xy[2] >= r->source.fd_w || r->xy[3] >= r->source.fd_h ||
            r->xy[6] >= r->destination.fd_w || r->xy[7] >= r->destination.fd_h ||
            r->xy[2] - r->xy[0] != r->xy[6] - r->xy[4] ||
            r->xy[3] - r->xy[1] != r->xy[7] - r->xy[5])
            return EINVAL;
    }
    if (!vdi_user_bitmap_bytes(&r->source, packed_bytes(&r->source), source_bytes) ||
        !vdi_user_bitmap_bytes(&r->destination, packed_bytes(&r->destination), destination_bytes) ||
        *source_bytes > VDI_SERVICE_MAX_BITMAP || *destination_bytes > VDI_SERVICE_MAX_BITMAP)
        return EINVAL;
    if (r->operation == 110)
        r->destination.fd_stand = !r->source.fd_stand;
    return E_OK;
}

static struct vdi_bitmap bitmap(const VDI_USER_FDB *form, UBYTE *data)
{
    UWORD bytes = packed_bytes(form);
    struct vdi_bitmap result = { data, 0, form->fd_h, form->fd_nplanes, VDI_PLANAR_DEVICE };

    if (bytes) {
        result.format = VDI_PACKED_LE;
        result.stride = (ULONG)form->fd_w * bytes;
    } else if (form->fd_stand) {
        result.format = VDI_PLANAR_STANDARD;
        result.stride = (ULONG)form->fd_wdwidth * 2;
    } else {
        result.stride = (ULONG)form->fd_wdwidth * 2 * form->fd_nplanes;
    }
    return result;
}

void vdi_user_raster_execute(const VDI_SERVICE_RASTER_REQUEST *r,
                             const UBYTE *source, UBYTE *destination)
{
    struct vdi_bitmap src = bitmap(&r->source, (UBYTE *)source);
    struct vdi_bitmap dst = bitmap(&r->destination, destination);

    if (r->operation == 110) {
        vdi_bitmap_transform(&src, &dst);
    } else {
        struct vdi_blit blit = {
            r->xy[0], r->xy[1], r->xy[4], r->xy[5],
            r->xy[2] - r->xy[0] + 1, r->xy[3] - r->xy[1] + 1,
            r->mode, r->operation == 121, r->foreground, r->background
        };
        vdi_bitmap_copy(&src, &dst, &blit);
    }
}
