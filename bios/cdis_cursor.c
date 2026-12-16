/* Cursor sprite over packed CDIS scanout. SPDX-License-Identifier: GPL-2.0-or-later */
#include "emutos.h"
#include "cdis_cursor.h"
#include "mform.h"
#include "default_cursor.h"
#include "kowner.h"
#include "screen.h"
#include "string.h"
#include "vdi_palette.h"
#include "vdi_colmap.h"

static struct {
    MFORM form;
    LONG x, y;
    ULONG paused;
    BOOL visible, pending;
    UBYTE *base;
    ULONG pitch;
    UWORD width, height;
    UWORD left, top, right, bottom;
    UBYTE bytes;
    UBYTE saved[16*16*4];
} cursor;

static UBYTE pixel_bytes(const SCREEN_MODE_DESC *mode)
{
    if (mode->layout != SCREEN_LAYOUT_PACKED || mode->color_model != SCREEN_COLOR_TRUECOLOR) return 0;
    if (mode->pixel_format == SCREEN_PIXEL_XRGB8888) return 4;
    return mode->pixel_format == SCREEN_PIXEL_RGB565 ? 2 : 0;
}

static void restore(void)
{
    SCREEN_MODE_DESC mode;
    UWORD y;
    ULONG bytes;
    if (!cursor.base) return;
    screen_get_current_mode_desc(&mode);
    bytes = (cursor.right-cursor.left)*cursor.bytes;
    if (cursor.base == screen_scanout_base() && cursor.pitch == mode.pitch &&
        cursor.width == mode.width && cursor.height == mode.height && cursor.bytes == pixel_bytes(&mode)) {
        for (y = cursor.top; y < cursor.bottom; y++)
            memcpy(cursor.base + (ULONG)y*cursor.pitch + cursor.left*cursor.bytes,
                   cursor.saved + (y-cursor.top)*bytes,bytes);
#if CONF_WITH_VIRTIO_GPU
        virtio_gpu_damage(cursor.left, cursor.top, cursor.right, cursor.bottom);
#endif
    }
    cursor.base = NULL;
}

static ULONG cursor_colour(WORD pen, UBYTE bytes)
{
    ULONG pixel;
    if ((UWORD)pen >= 256) pen = 1;
    pixel = default_prgb_palette[vdi_palette_index(pen)];
    if (bytes == 2) return ((pixel & 248U) << 8) | ((pixel & 0x00fc00U) >> 5) | (pixel >> 19);
    return ((pixel & 255U) << 16) | (pixel & 0x00ff00U) | (pixel >> 16);
}

static void present(void)
{
    SCREEN_MODE_DESC mode;
    LONG x, y, left, top, right, bottom;
    ULONG fg, bg, colour;
    UBYTE *saved;
    UBYTE bytes;
    if (!cursor.visible || cursor.paused) return;
    screen_get_current_mode_desc(&mode);
    bytes = pixel_bytes(&mode);
    if (!bytes || !screen_scanout_base()) return;
    left = cursor.x - (cursor.form.mf_xhot & 15);
    top = cursor.y - (cursor.form.mf_yhot & 15);
    right = left+16; bottom = top+16;
    if (right > mode.width) right = mode.width;
    if (bottom > mode.height) bottom = mode.height;
    if (right <= 0 || bottom <= 0 || left >= right || top >= bottom) return;
    cursor.left = left < 0 ? 0 : left;
    cursor.top = top < 0 ? 0 : top;
    cursor.right = right; cursor.bottom = bottom;
    cursor.base = (UBYTE *)screen_scanout_base();
    cursor.width = mode.width; cursor.height = mode.height;
    cursor.pitch = mode.pitch; cursor.bytes = bytes;
    fg = cursor_colour(cursor.form.mf_fg,bytes);
    bg = cursor_colour(cursor.form.mf_bg,bytes);
    saved = cursor.saved;
    for (y = cursor.top; y < bottom; y++) {
        UBYTE *p = cursor.base + (ULONG)y*mode.pitch + cursor.left*bytes;
        UWORD mask = cursor.form.mf_mask[y-top], data = cursor.form.mf_data[y-top];
        for (x = cursor.left; x < right; x++, p += bytes, saved += bytes) {
            UWORD bit = 0x8000U >> (x-left);
            memcpy(saved,p,bytes);
            if (!((mask | data) & bit)) continue;
            colour = data & bit ? fg : bg;
            if (bytes == 2) {
                UWORD packed = colour;
                memcpy(p,&packed,sizeof(packed));
            } else memcpy(p,&colour,sizeof(colour));
        }
    }
#if CONF_WITH_VIRTIO_GPU
    virtio_gpu_damage(cursor.left, cursor.top, cursor.right, cursor.bottom);
#endif
}

BOOL cdis_cursor_intersects(LONG left, LONG top, LONG right, LONG bottom)
{
    return cursor.base && cursor.base == screen_scanout_base() && cursor.left < right &&
           cursor.right > left && cursor.top < bottom && cursor.bottom > top;
}

static void refresh(void)
{
    if (!cursor.pending || cursor.paused) return;
#if CONF_WITH_VIRTIO_GPU
    if (!virtio_gpu_transfer_idle()) return;
#endif
    cursor.pending = FALSE;
    restore();
    present();
}

#if CONF_WITH_VIRTIO_GPU
void cdis_cursor_refresh(void)
{
    uintptr_t irq = kowner_irq_save();
    refresh();
    kowner_irq_restore(irq);
}
#endif

void cdis_cursor_set(LONG x, LONG y, const MFORM *form, BOOL hidden)
{
    uintptr_t irq = kowner_irq_save();
    if (!form) form = &arrow_mform;
    if (cursor.visible != !hidden || (!hidden && (cursor.x != x || cursor.y != y ||
        memcmp(&cursor.form,form,sizeof(*form)) || (!cursor.base && !cursor.paused)))) {
        cursor.visible = !hidden;
        cursor.x = x; cursor.y = y; cursor.form = *form;
        cursor.pending = TRUE;
    }
    refresh();
    kowner_irq_restore(irq);
}

void cdis_cursor_pause(BOOL pause)
{
    uintptr_t irq = kowner_irq_save();
    if (pause) {
        if (!cursor.paused++) restore();
    } else if (cursor.paused && !--cursor.paused) {
        cursor.pending = TRUE;
        refresh();
    }
    kowner_irq_restore(irq);
}
