/* Native GEM MFDB adapter for the shared caller-local raster routines.
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "raster.h"
#include "cdis.h"
#include "vdi_bitmap.h"
#include "gemerror.h"
#include <mint/osbind.h>

struct form {
    struct vdi_bitmap bitmap;
    int x, y, width, height;
    unsigned long bytes;
};

static int bitmap_form(struct form *result, const MFDB *form, int standard)
{
    struct vdi_bitmap *bitmap = &result->bitmap;
    unsigned long words = (unsigned short)form->fd_wdwidth;
    if (form->fd_w <= 0 || form->fd_h <= 0 || form->fd_wdwidth <= 0 ||
        (unsigned short)form->fd_w > words * 16 || form->fd_nplanes <= 0 ||
        form->fd_nplanes > 32 || (standard != 0 && standard != 1))
        return EINVAL;
    bitmap->data = form->fd_addr;
    bitmap->height = form->fd_h;
    bitmap->planes = form->fd_nplanes;
    if (standard) {
        bitmap->format = VDI_PLANAR_STANDARD;
        bitmap->stride = words * 2;
    } else {
        bitmap->format = bitmap->planes == 32 || bitmap->planes == 16 ?
                         VDI_PACKED_LE : VDI_PLANAR_DEVICE;
        bitmap->stride = words * 2 * bitmap->planes;
    }
    result->x = result->y = 0;
    result->width = form->fd_w;
    result->height = form->fd_h;
    if (bitmap->stride > INT32_MAX / (unsigned long)form->fd_h / (standard ? bitmap->planes : 1))
        return EINVAL;
    result->bytes = bitmap->stride * form->fd_h * (standard ? bitmap->planes : 1);
    return 0;
}

static int raster_form(struct form *result, const MFDB *form, const VDI_SURFACE *target)
{
    if (!form) return EINVAL;
    if (form->fd_addr) return bitmap_form(result, form, form->fd_stand);
    if (!target->pixels) return EACCDN;
    *result = (struct form){
        { target->pixels, target->stride, target->height, 32,
          target->format == CDIS_MASKED_RGB8888_LE ? VDI_PACKED_MASKED_LE : VDI_PACKED_LE },
        target->x, target->y, target->width, target->height, 0
    };
    return 0;
}

static int lesser(int a, int b) { return a < b ? a : b; }
static int greater(int a, int b) { return a > b ? a : b; }

static void clip_pair(int *src, int *dst, int *count,
                      int src_min, int src_max, int dst_min, int dst_max)
{
    int skip = greater(0, greater(src_min - *src, dst_min - *dst));
    *src += skip;
    *dst += skip;
    *count = lesser(*count - skip, lesser(src_max - *src, dst_max - *dst));
}

/* Snapshot source pixels because the two addresses may alias even when
 * their virtual ranges differ. Only the clipped source rectangle is read. */
static int copy(const struct form *src, const struct form *dst, struct vdi_blit *blit)
{
    struct vdi_bitmap scratch;
    struct vdi_blit take = *blit;
    long address;
    if ((unsigned long)blit->width > INT32_MAX / 4 / (unsigned long)blit->height ||
        blit->height > UINT16_MAX)
        return ENSMEM;
    scratch.stride = blit->width * 4UL;
    address = Malloc(scratch.stride * blit->height);
    if (address <= 0) return ENSMEM;
    scratch.data = (void *)address;
    scratch.height = blit->height;
    scratch.planes = 32;
    scratch.format = src->bitmap.format == VDI_PACKED_MASKED_LE ? VDI_PACKED_MASKED_LE : VDI_PACKED_LE;
    take.dx = take.dy = 0;
    take.mode = 3;   /* S_ONLY */
    take.transparent = 0;
    vdi_bitmap_copy(&src->bitmap, &scratch, &take);
    blit->sx = blit->sy = 0;
    vdi_bitmap_copy(&scratch, &dst->bitmap, blit);
    Mfree(scratch.data);
    return 0;
}

/* Both rectangles are clipped and name the same packed surface mapping. */
static void copy_within_surface(const VDI_SURFACE *target, const struct vdi_blit *blit)
{
    int backwards = blit->dy > blit->sy;
    int row;

    for (row = 0; row < blit->height; row++) {
        int offset = backwards ? blit->height - 1 - row : row;
        __builtin_memmove(target->pixels + (blit->dy + offset) * target->stride + blit->dx * 4UL,
                          target->pixels + (blit->sy + offset) * target->stride + blit->sx * 4UL,
                          blit->width * 4UL);
    }
}

static int transform(const MFDB *source, MFDB *destination)
{
    struct form src, dst;
    struct vdi_bitmap snapshot;
    long address;
    if (!source || !destination || !source->fd_addr || !destination->fd_addr ||
        source->fd_w != destination->fd_w || source->fd_h != destination->fd_h ||
        source->fd_wdwidth != destination->fd_wdwidth ||
        source->fd_nplanes != destination->fd_nplanes ||
        bitmap_form(&src, source, source->fd_stand) ||
        bitmap_form(&dst, destination, !source->fd_stand))
        return EINVAL;
    address = Malloc(src.bytes);
    if (address <= 0) return ENSMEM;
    snapshot = src.bitmap;
    snapshot.data = (void *)address;
    __builtin_memcpy(snapshot.data, src.bitmap.data, src.bytes);
    vdi_bitmap_transform(&snapshot, &dst.bitmap);
    Mfree(snapshot.data);
    destination->fd_stand = !source->fd_stand;
    return 0;
}

int vdi_raster_blit(const struct screen *w, VDIPB *pb)
{
    MFDB *source, *destination;
    struct form src, dst;
    struct vdi_blit blit = {0};
    const short *c = pb->control, *p = pb->ptsin, *in = pb->intin;
    int err;
    int left, top, right, bottom;

    __builtin_memcpy(&source, c + 7, sizeof(source));
    __builtin_memcpy(&destination, c + 7 + sizeof(source) / sizeof(*c), sizeof(destination));
    if (c[0] == 110) return transform(source, destination);
    blit.transparent = c[0] == 121;
    if (c[1] != 4 || c[3] != (blit.transparent ? 3 : 1) || !p || !in)
        return EINVAL;
    err = raster_form(&src, source, &w->target);
    if (err) return err;
    err = raster_form(&dst, destination, &w->target);
    if (err) return err;
    blit.mode = in[0];
    if (blit.transparent) {
        if (src.bitmap.planes != 1 || blit.mode < 1 || blit.mode > 4)
            return EINVAL;
        if (dst.bitmap.planes == 32) {
            if ((unsigned short)in[1] >= 256 || (unsigned short)in[2] >= 256)
                return EINVAL;
            blit.foreground = vdi_raster_pen(w, in[1]);
            blit.background = vdi_raster_pen(w, in[2]);
        } else if (dst.bitmap.planes == 1) {
            blit.foreground = in[1] != 0;
            blit.background = in[2] != 0;
        } else {
            return EINVFN;
        }
    } else if (blit.mode < 0 || blit.mode > 15 || src.bitmap.planes != dst.bitmap.planes) {
        return EINVAL;
    }
    blit.sx = lesser(p[0], p[2]);
    blit.sy = lesser(p[1], p[3]);
    blit.dx = lesser(p[4], p[6]);
    blit.dy = lesser(p[5], p[7]);
    blit.width = lesser(greater(p[0], p[2]) - blit.sx, greater(p[4], p[6]) - blit.dx) + 1;
    blit.height = lesser(greater(p[1], p[3]) - blit.sy, greater(p[5], p[7]) - blit.dy) + 1;

    left = dst.x;
    top = dst.y;
    right = dst.x + dst.width;
    bottom = dst.y + dst.height;
    if (!destination->fd_addr) {
        left = greater(left, w->clip[0]);
        top = greater(top, w->clip[1]);
        right = lesser(right, w->clip[2] + 1);
        bottom = lesser(bottom, w->clip[3] + 1);
    }
    clip_pair(&blit.sx, &blit.dx, &blit.width,
              src.x, src.x + src.width, left, right);
    clip_pair(&blit.sy, &blit.dy, &blit.height,
              src.y, src.y + src.height, top, bottom);
    blit.sx -= src.x;
    blit.sy -= src.y;
    blit.dx -= dst.x;
    blit.dy -= dst.y;
    if (blit.width <= 0 || blit.height <= 0) return 0;
    if (!source->fd_addr && !destination->fd_addr &&
        w->target.format == CDIS_XRGB8888_LE && !blit.transparent && blit.mode == S_ONLY) {
        copy_within_surface(&w->target, &blit);
        return 0;
    }
    return copy(&src, &dst, &blit);
}
