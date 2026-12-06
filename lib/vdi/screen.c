/* Packed truecolor workstation driver. SPDX-License-Identifier: GPL-2.0-or-later */
#include "libvdi_driver.h"
#include "cdisbind.h"
#include <mint/osbind.h>

#include "raster.h"
#include "portab.h"
#include "fonthdr.h"
extern const Fonthead fnt_st_8x16;

const uint32_t vdi_pens[] = {
    0xffffff, 0x000000, 0xff0000, 0x00ff00, 0x0000ff, 0x00ffff, 0xffff00, 0xff00ff,
    0xbbbbbb, 0x888888, 0xaa0000, 0x00aa00, 0x0000aa, 0x00aaaa, 0xaaaa00, 0xaa00aa
};

static void *allocate(unsigned long n)
{
    long address = Malloc(n);
    return address > 0 ? (void *)address : 0;
}

void vdi_raster_clip(struct screen *w)
{
    w->clip[0] = w->clip[1] = 0;
    w->clip[2] = w->width - 1;
    w->clip[3] = w->height - 1;
}

static int bitmap(struct screen *w, VDIPB *pb)
{
    MFDB *form;
    short words;
    unsigned long size;
    const short *in = pb->intin;

    if (pb->control[3] < 20 || !in || in[11] < 0 || in[11] >= 32767 ||
        in[12] < 0 || in[12] >= 32767 || in[15] || in[16] || in[17] || in[18] || in[19])
        return 0;
    /* GEM encodes pointers at control[7], including on strict-alignment CPUs. */
    __builtin_memcpy(&form, &pb->control[7], sizeof(form));
    if (!form || (form->fd_nplanes && form->fd_nplanes != 32)) return 0;
    w->width = in[11] + 1;
    w->height = in[12] + 1;
    words = (short)(((unsigned long)w->width + 15) / 16);
    if (form->fd_addr && (form->fd_stand || form->fd_w != w->width ||
        form->fd_h != w->height || form->fd_wdwidth < words || form->fd_nplanes != 32))
        return 0;
    if (form->fd_addr) words = form->fd_wdwidth;
    w->stride = (unsigned long)words * 2 * 32;
    if ((unsigned long)w->height > INT32_MAX / w->stride) return 0;
    size = w->stride * w->height;
    w->pixels = form->fd_addr;
    if (!w->pixels) {
        unsigned long i;
        w->pixels = allocate(size);
        if (!w->pixels) return 0;
        for (i = 0; i < size; i++) w->pixels[i] = 0;
        w->owned = 1;
    }
    form->fd_addr = w->pixels;
    form->fd_w = w->width;
    form->fd_h = w->height;
    form->fd_wdwidth = words;
    form->fd_stand = 0;
    form->fd_nplanes = 32;
    return 1;
}

static void capabilities(const struct screen *w, VDIPB *pb, int extended)
{
    int i;
    for (i = 0; i < 45; i++) pb->intout[i] = 0;
    for (i = 0; i < 12; i++) pb->ptsout[i] = 0;
    if (extended) {
        pb->intout[4] = 32;
        for (i = 0; i < 4; i++) pb->ptsout[i] = w->clip[i];
    } else {
        pb->intout[0] = w->width - 1;
        pb->intout[1] = w->height - 1;
        pb->intout[6] = 1;      /* solid line */
        pb->intout[10] = 1;      /* one bitmap font */
        pb->intout[13] = 16;    /* selectable colour indices */
        pb->intout[35] = 1;     /* colour display */
    }
    pb->control[4] = 45;
    pb->control[2] = 6;
}

static void *screen_open(void *parent, VDIPB *pb)
{
    struct screen *w, *p = parent;
    CDIS_DISPLAY display;
    if (!pb->intout || !pb->ptsout || !pb->intin || pb->control[3] < 11)
        return 0;
    w = allocate(sizeof(*w));
    if (!w) return 0;
    *w = (struct screen){0};
    if (p && pb->control[5] == 1) {
        if (!bitmap(w, pb)) goto fail;
    } else if (p && !pb->control[5] && !p->pixels) {
        w->width = p->width;
        w->height = p->height;
    } else {
        if (p || pb->control[5] || cdis_call(CDIS_DISPLAY_INFO, &display, sizeof(display), 0) ||
            display.width > INT16_MAX || display.height > INT16_MAX) goto fail;
        w->width = display.width;
        w->height = display.height;
    }
    w->mode = 1;
    w->line_pen = (unsigned short)pb->intin[2] < 16 ? pb->intin[2] : 1;
    w->text_pen = (unsigned short)pb->intin[6] < 16 ? pb->intin[6] : 1;
    w->fill_pen = (unsigned short)pb->intin[9] < 16 ? pb->intin[9] : 1;
    vdi_raster_clip(w);
    capabilities(w, pb, 0);
    return w;
fail:
    Mfree(w);
    return 0;
}

static void screen_close(void *state)
{
    struct screen *w = state;
    if (w->owned) Mfree(w->pixels);
    Mfree(w);
}

static int contains(const struct screen *w, int x, int y)
{
    return w->pixels && x >= w->clip[0] && y >= w->clip[1] &&
           x <= w->clip[2] && y <= w->clip[3];
}

uint32_t vdi_raster_read(const struct screen *w, int x, int y)
{
    const unsigned char *p;
    if (!contains(w, x, y)) return 0;
    p = w->pixels + y * w->stride + x * 4;
    return (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0];
}

void vdi_raster_plot(struct screen *w, int x, int y, uint32_t rgb, int bit)
{
    unsigned char *dst;
    if (!contains(w, x, y)) return;
    dst = w->pixels + y * w->stride + x * 4;
    if (w->mode == 3) {
        if (bit) { dst[0] ^= 255; dst[1] ^= 255; dst[2] ^= 255; }
        return;
    }
    if (w->mode == 4 ? bit : (!bit && w->mode == 2)) return;
    if (!bit && w->mode == 1) rgb = vdi_pens[0];
    dst[0] = rgb; dst[1] = rgb >> 8; dst[2] = rgb >> 16;
}

void vdi_raster_rect(struct screen *w, const short *p, short pen)
{
    int x, y, left = p[0], top = p[1], right = p[2], bottom = p[3];
    if (left > right) { left = p[2]; right = p[0]; }
    if (top > bottom) { top = p[3]; bottom = p[1]; }
    if (left < w->clip[0]) left = w->clip[0];
    if (top < w->clip[1]) top = w->clip[1];
    if (right > w->clip[2]) right = w->clip[2];
    if (bottom > w->clip[3]) bottom = w->clip[3];
    for (y = top; y <= bottom; y++)
        for (x = left; x <= right; x++) vdi_raster_plot(w, x, y, vdi_pens[pen], 1);
}

uint16_t vdi_raster_line(struct screen *w, const short *p, int last, uint16_t pattern)
{
    int x = p[0], y = p[1], endx = p[2], endy = p[3];
    int sx = endx > x ? 1 : -1, sy = endy > y ? 1 : -1;
    int dx = (endx - x) * sx, dy = (y - endy) * sy;
    int error = dx + dy;
    for (;;) {
        int twice;
        if (x == endx && y == endy) break;
        vdi_raster_plot(w, x, y, vdi_pens[w->line_pen], pattern & 0x8000);
        pattern = (uint16_t)((pattern << 1) | (pattern >> 15));
        twice = error * 2;
        if (twice >= dy) { error += dy; x += sx; }
        if (twice <= dx) { error += dx; y += sy; }
    }
    if (last) {
        vdi_raster_plot(w, x, y, vdi_pens[w->line_pen], pattern & 0x8000);
        pattern = (uint16_t)((pattern << 1) | (pattern >> 15));
    }
    return pattern;
}

static void text(struct screen *w, int x, int baseline, const short *chars, int count)
{
    int c, row, col;
    const Fonthead *font = &fnt_st_8x16;
    for (c = 0; c < count && x <= w->clip[2]; c++, x += 8) {
        unsigned int ch = (unsigned short)chars[c];
        if (ch > font->last_ade) ch = '?';
        for (row = 0; row < font->form_height; row++) {
            unsigned char bits = font->dat_table[row * font->form_width + ch];
            for (col = 0; col < 8; col++)
                vdi_raster_plot(w, x + col, baseline - font->top + row,
                                vdi_pens[w->text_pen], bits & (0x80 >> col));
        }
    }
}

static void screen_dispatch(void *state, VDIPB *pb)
{
    struct screen *w = state;
    short *c = pb->control;
    const short *p = pb->ptsin, *in = pb->intin;
    int i;
    while (__atomic_test_and_set(&w->locked, __ATOMIC_ACQUIRE)) { }
    switch (c[0]) {
    case 6: /* v_pline */
        if (w->pixels && p)
            for (i = 1; i < c[1]; i++) vdi_raster_line(w, p + 2 * (i - 1), w->mode != 3 || i == c[1] - 1, 0xffff);
        break;
    case 8: /* v_gtext, default left/baseline alignment */
        if (w->pixels && c[1] == 1 && p && in) text(w, p[0], p[1], in, c[3]);
        break;
    case 11: /* GDP bar */
        if (c[5] != 1) break;
        /* fall through */
    case 114: /* vr_recfl */
        if (w->pixels && p && c[1] == 2) vdi_raster_rect(w, p, w->fill_pen);
        break;
    case 17: /* vsl_color */
    case 22: /* vst_color */
    case 25: /* vsf_color */
    case 32: /* vswr_mode */
        if (in && c[3] == 1 && pb->intout) {
            short *attr = c[0] == 17 ? &w->line_pen : c[0] == 25 ? &w->fill_pen :
                          c[0] == 22 ? &w->text_pen : &w->mode;
            if (c[0] == 32) *attr = in[0] >= 1 && in[0] <= 4 ? in[0] : 1;
            else *attr = (unsigned short)in[0] < 16 ? in[0] : 1;
            pb->intout[0] = *attr;
            c[4] = 1;
        }
        break;
    case 102: /* vq_extnd */
        if (in && c[3] == 1 && pb->intout && pb->ptsout)
            capabilities(w, pb, in[0] != 0);
        break;
    case 129: /* vs_clip */
        if (in && c[3] == 1 && (!in[0] || (p && c[1] == 2))) {
            vdi_raster_clip(w);
            if (in[0]) {
                short left = p[0] < p[2] ? p[0] : p[2];
                short right = p[0] < p[2] ? p[2] : p[0];
                short top = p[1] < p[3] ? p[1] : p[3];
                short bottom = p[1] < p[3] ? p[3] : p[1];
                if (w->clip[0] < left) w->clip[0] = left;
                if (w->clip[1] < top) w->clip[1] = top;
                if (w->clip[2] > right) w->clip[2] = right;
                if (w->clip[3] > bottom) w->clip[3] = bottom;
            }
        }
        break;
    }
    __atomic_clear(&w->locked, __ATOMIC_RELEASE);
}

const VDI_DRIVER vdi_screen_driver = {
    VDI_DRIVER_ABI, sizeof(VDI_DRIVER), screen_open, screen_dispatch, screen_close
};
