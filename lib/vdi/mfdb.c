/*
 * Caller-local raster operations, adapted from vdi/vdi_user_raster.c.
 * Copyright (C) 2026 The pTOS development team.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "vdi_bitmap.h"

static unsigned char *plane_word(const struct vdi_bitmap *form, int x, int y, int plane)
{
    uint32_t offset;
    if (form->format == VDI_PLANAR_STANDARD)
        offset = (plane * (uint32_t)form->height + y) * form->stride + x * 2;
    else
        offset = y * form->stride + (x * form->planes + plane) * 2;
    return form->data + offset;
}

static uint16_t load_word(const unsigned char *address)
{
    uint16_t value;
    __builtin_memcpy(&value, address, sizeof(value));
    return value;
}

static void store_word(unsigned char *address, uint16_t value)
{
    __builtin_memcpy(address, &value, sizeof(value));
}

static int packed(const struct vdi_bitmap *form)
{
    return form->format == VDI_PACKED_LE || form->format == VDI_PACKED_MASKED_LE;
}

static uint32_t pixel(const struct vdi_bitmap *form, int x, int y)
{
    int plane;
    uint32_t value = 0;
    if (packed(form)) {
        int bytes = form->planes / 8;
        const unsigned char *p = form->data + y * form->stride + x * bytes;
        for (plane = 0; plane < bytes; plane++)
            value |= (uint32_t)p[plane] << (plane * 8);
    } else {
        for (plane = 0; plane < form->planes; plane++)
            if (load_word(plane_word(form, x / 16, y, plane)) & (0x8000U >> (x & 15)))
                value |= 1UL << plane;
    }
    return value;
}

static void put_pixel(const struct vdi_bitmap *form, int x, int y, uint32_t value)
{
    int plane;
    if (packed(form)) {
        int bytes = form->planes / 8;
        unsigned char *p = form->data + y * form->stride + x * bytes;
        for (plane = 0; plane < bytes; plane++)
            p[plane] = value >> (plane * 8);
    } else {
        uint16_t bit = 0x8000U >> (x & 15);
        for (plane = 0; plane < form->planes; plane++) {
            unsigned char *p = plane_word(form, x / 16, y, plane);
            uint16_t word = load_word(p);
            store_word(p, (value & (1UL << plane)) ? word | bit : word & ~bit);
        }
    }
}

void vdi_bitmap_copy(const struct vdi_bitmap *src, const struct vdi_bitmap *dst,
                     const struct vdi_blit *b)
{
    int x, y;
    int coverage = dst->format == VDI_PACKED_MASKED_LE;
    uint32_t mask = dst->planes == 32 ? UINT32_MAX : (1UL << dst->planes) - 1;
    for (y = 0; y < b->height; y++) {
        for (x = 0; x < b->width; x++) {
            uint32_t s = pixel(src, b->sx + x, b->sy + y);
            uint32_t d, value;
            if (!b->transparent && b->mode == 3) {
                value = s;
            } else if (!b->transparent) {
                d = pixel(dst, b->dx + x, b->dy + y);
                value = ((b->mode & 1) ? s & d : 0) |
                        ((b->mode & 2) ? s & ~d : 0) |
                        ((b->mode & 4) ? ~s & d : 0) |
                        ((b->mode & 8) ? ~s & ~d : 0);
            } else {
                if (b->mode == 4 ? s != 0 : (b->mode != 1 && !s))
                    continue;
                value = s ? b->foreground : b->background;
                if (b->mode == 3)
                    value = pixel(dst, b->dx + x, b->dy + y) ^ mask;
            }
            if (coverage) {
                if (b->transparent && b->mode == 3) {
                    value ^= 0xff000000U;
                    if (!(value >> 24)) continue;
                } else if (b->transparent || b->mode != 3 || src->format != VDI_PACKED_MASKED_LE) {
                    value |= 0xff000000U;
                }
            }
            put_pixel(dst, b->dx + x, b->dy + y, value & mask);
        }
    }
}

void vdi_bitmap_transform(const struct vdi_bitmap *src, const struct vdi_bitmap *dst)
{
    int x, y, plane;
    unsigned long width = src->format == VDI_PLANAR_STANDARD ? src->stride : dst->stride;
    if (packed(src) || packed(dst)) {
        for (y = 0; y < src->height; y++)
            for (x = 0; (unsigned long)x < width * 8; x++)
                put_pixel(dst, x, y, pixel(src, x, y));
    } else {
        for (plane = 0; plane < src->planes; plane++)
            for (y = 0; y < src->height; y++)
                for (x = 0; (unsigned long)x < width / 2; x++)
                    store_word(plane_word(dst, x, y, plane),
                               load_word(plane_word(src, x, y, plane)));
    }
}
