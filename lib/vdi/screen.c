/* Packed truecolor workstation driver. SPDX-License-Identifier: GPL-2.0-or-later */
#include "libvdi_driver.h"
#include "cdisbind.h"
#include "gemerror.h"
#include <mint/osbind.h>

#include "raster.h"
#include "portab.h"
#include "fonthdr.h"
extern const Fonthead fnt_st_8x16;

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
    w->target.stride = (unsigned long)words * 2 * 32;
    if ((unsigned long)w->height > INT32_MAX / w->target.stride) return 0;
    size = w->target.stride * w->height;
    w->target.pixels = form->fd_addr;
    if (!w->target.pixels) {
        unsigned long i;
        w->target.pixels = allocate(size);
        if (!w->target.pixels) return 0;
        for (i = 0; i < size; i++) w->target.pixels[i] = 0;
        w->owned = 1;
    }
    w->target.width = w->width;
    w->target.height = w->height;
    w->target.format = CDIS_XRGB8888_LE;
    form->fd_addr = w->target.pixels;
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
    } else if (p && !pb->control[5] && !p->target.pixels) {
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
    if (w->owned) Mfree(w->target.pixels);
    Mfree(w);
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

static int draw(struct screen *w, VDIPB *pb)
{
    short *c = pb->control;
    const short *p = pb->ptsin, *in = pb->intin;
    int i;
    switch (c[0]) {
    case 6: /* v_pline */
        if (w->target.pixels && p)
            for (i = 1; i < c[1]; i++) vdi_raster_line(w, p + 2 * (i - 1), w->mode != 3 || i == c[1] - 1, 0xffff);
        break;
    case 8: /* v_gtext, default left/baseline alignment */
        if (w->target.pixels && c[1] == 1 && p && in) text(w, p[0], p[1], in, c[3]);
        break;
    case 109: case 110: case 121:
        return vdi_raster_blit(w, pb);
    case 11: /* GDP bar */
        if (c[5] != 1) return EINVFN;
        /* fall through */
    case 114: /* vr_recfl */
        if (w->target.pixels && p && c[1] == 2) vdi_raster_rect(w, p, w->fill_pen);
        break;
    default:
        return EINVFN;
    }
    return 0;
}

static void attributes(struct screen *w, VDIPB *pb)
{
    short *c = pb->control;
    const short *p = pb->ptsin, *in = pb->intin;

    switch (c[0]) {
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
}

static void screen_dispatch(void *state, VDIPB *pb)
{
    struct screen *w = state;
    while (__atomic_test_and_set(&w->locked, __ATOMIC_ACQUIRE)) { }
    if (draw(w, pb) == EINVFN) attributes(w, pb);
    __atomic_clear(&w->locked, __ATOMIC_RELEASE);
}

int vdi_screen_draw(void *state, VDIPB *pb, const VDI_SURFACE *target,
                    const int16_t clip[4])
{
    struct screen *w = state;
    struct screen drawing;
    while (__atomic_test_and_set(&w->locked, __ATOMIC_ACQUIRE)) { }
    if (w->target.pixels) {
        __atomic_clear(&w->locked, __ATOMIC_RELEASE);
        return EINVFN;
    }
    /* Clip and target belong to this draw. Attributes belong to the station. */
    drawing = *w;
    __atomic_clear(&w->locked, __ATOMIC_RELEASE);
    drawing.target = *target;
    if (clip) {
        if (clip[0] > drawing.clip[0]) drawing.clip[0] = clip[0];
        if (clip[1] > drawing.clip[1]) drawing.clip[1] = clip[1];
        if (clip[2] < drawing.clip[2]) drawing.clip[2] = clip[2];
        if (clip[3] < drawing.clip[3]) drawing.clip[3] = clip[3];
    }
    return draw(&drawing, pb);
}

const VDI_DRIVER vdi_screen_driver = {
    VDI_DRIVER_ABI, sizeof(VDI_DRIVER), screen_open, screen_dispatch, screen_close
};
