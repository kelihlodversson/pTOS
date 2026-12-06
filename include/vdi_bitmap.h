/* Caller-local VDI raster buffers. SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef PTOS_VDI_BITMAP_H
#define PTOS_VDI_BITMAP_H
#include <stdint.h>

enum vdi_bitmap_format { VDI_PLANAR_DEVICE, VDI_PLANAR_STANDARD, VDI_PACKED_LE, VDI_PACKED_MASKED_LE };

struct vdi_bitmap {
    unsigned char *data;
    uint32_t stride;
    uint16_t height, planes;
    enum vdi_bitmap_format format;
};

struct vdi_blit {
    int sx, sy, dx, dy, width, height;
    int mode, transparent;
    uint32_t foreground, background;
};

void vdi_bitmap_copy(const struct vdi_bitmap *src, const struct vdi_bitmap *dst,
                     const struct vdi_blit *blit);
void vdi_bitmap_transform(const struct vdi_bitmap *src, const struct vdi_bitmap *dst);
#endif
