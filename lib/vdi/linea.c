/* Atari Line-A process-local compatibility on packed CDIS surfaces.
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include <mint/linea.h>
#include <mint/osbind.h>
#include <stddef.h>
#include "vdi_linea.h"
#include "raster.h"
#include "cdisbind.h"
#include "runtime.h"
#include "../../include/mman.h"
#include "portab.h"
#include "fonthdr.h"
#include "gemerror.h"
#include "vdi_colmap.h"

extern const Fonthead fnt_st_8x16;
struct linea_state {
    struct screen target;
    short control[15], intin[128], ptsin[256], intout[128], ptsout[256];
    const Fonthead *fonts[4];
    /* Negative offsets are part of the original Atari A000 ABI. */
    short negative[455];
    __LINEA table;
};
typedef char linea_pointer_offsets[offsetof(__LINEA, _PTSIN) == 12 ? 1 : -1];
typedef char linea_clip_offsets[offsetof(__LINEA, _XMAXCL) == 60 ? 1 : -1];
typedef char linea_negative_offsets[offsetof(struct linea_state, table) ==
    offsetof(struct linea_state, negative) + 910 ? 1 : -1];

static struct linea_state *create(int fd)
{
    CDIS_SURFACE surface;
    CDIS_DISPLAY display;
    struct linea_state *s;
    struct screen *w;
    short *end;
    int64_t memory;
    unsigned long stride = 0;
    int64_t mapped = 0;
    if (fd >= 0) {
        if (cdis_call(CDIS_SURFACE_INFO, &surface, sizeof(surface), fd) ||
            surface.layout.format != CDIS_XRGB8888_LE) return 0;
        display.width = surface.layout.width;
        display.height = surface.layout.height;
        stride = surface.layout.stride;
    } else if (cdis_call(CDIS_DISPLAY_INFO, &display, sizeof(display), 0)) {
        return 0;
    }
    if (display.width > INT16_MAX || display.height > INT16_MAX || stride > UINT16_MAX)
        return 0;
    memory = dl_syscall(GEMDOS_MMAP, 0, sizeof(*s), PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS | MAP_SCOPED, UINT64_MAX, 0);
    if (memory <= 0) return 0;
    s = (struct linea_state *)(uintptr_t)memory;
    w = &s->target;
    if (fd >= 0) {
        mapped = dl_syscall(GEMDOS_MMAP, 0, surface.bytes, PROT_READ | PROT_WRITE,
                            MAP_SHARED | MAP_SCOPED, fd, 0);
        if (mapped <= 0) {
            dl_syscall(GEMDOS_MUNMAP, (uintptr_t)s, sizeof(*s), 0, 0, 0, 0);
            return 0;
        }
    }
    w->width = display.width; w->height = display.height;
    w->pixels = (void *)(uintptr_t)mapped; w->stride = stride;
    vdi_raster_clip(w);
    s->table._VPLANES = 32; s->table._VWRAP = stride;
    s->table._CONTRL = s->control; s->table._INTIN = s->intin;
    s->table._PTSIN = s->ptsin; s->table._INTOUT = s->intout;
    s->table._PTSOUT = s->ptsout;
    s->table._LNMASK = -1;
    s->fonts[0] = &fnt_st_8x16;
    end = s->negative + sizeof(s->negative) / sizeof(*end);
    end[-1] = stride; end[-2] = w->height; end[-6] = w->width;
    end[-23] = 16;
    end[-22] = w->width >= 8 ? w->width / 8 - 1 : 0;
    end[-21] = w->height >= 16 ? w->height / 16 - 1 : 0;
    return s;
}

/* COLBIT0..3 name a device palette index, while the raster uses VDI pens. */
static short linea_pen(const __LINEA *v)
{
    short index = (!!v->_COLBIT0) | (!!v->_COLBIT1 << 1) |
                  (!!v->_COLBIT2 << 2) | (!!v->_COLBIT3 << 3);
    unsigned int pen;

    for (pen = 0; pen < ARRAY_SIZE(vdi_pen_order); pen++)
        if (vdi_pen_order[pen] == index)
            return pen;
    return 0;
}

void vdi_linea(void **instance, int fd, unsigned int instruction,
               struct vdi_linea_regs *regs, const void *entries)
{
    struct linea_state *s;
    struct screen target, *w = &target;
    __LINEA *v;
    uint32_t rgb;
    short pen, points[4];
    if (instruction < 0xa000 || instruction > 0xa005) {
        regs->d0 = EINVFN;
        return;
    }
    s = __atomic_load_n(instance, __ATOMIC_ACQUIRE);
    if (!s) {
        struct linea_state *fresh = create(fd);
        void *empty = NULL;
        if (!fresh) { regs->d0 = EUNDEV; return; }
        if (__atomic_compare_exchange_n(instance, &empty, fresh, 0,
                                         __ATOMIC_RELEASE, __ATOMIC_ACQUIRE)) {
            s = fresh;
        } else {
            if (fresh->target.pixels)
                dl_syscall(GEMDOS_MUNMAP, (uintptr_t)fresh->target.pixels,
                           fresh->target.height * fresh->target.stride, 0, 0, 0, 0);
            dl_syscall(GEMDOS_MUNMAP, (uintptr_t)fresh, sizeof(*fresh), 0, 0, 0, 0);
            s = empty;
        }
    }
    target = s->target;
    v = &s->table;
    if (instruction == 0xa000) {
        regs->d0 = regs->a0 = (uintptr_t)v;
        regs->a1 = (uintptr_t)s->fonts;
        regs->a2 = (uintptr_t)entries;
        return;
    }
    if (!w->pixels) { regs->d0 = EACCDN; return; }
    w->mode = v->_WMODE + 1;
    vdi_raster_clip(w);
    if (instruction >= 0xa003 && v->_CLIP) {
        if (v->_XMINCL > w->clip[0]) w->clip[0] = v->_XMINCL;
        if (v->_YMINCL > w->clip[1]) w->clip[1] = v->_YMINCL;
        if (v->_XMAXCL < w->clip[2]) w->clip[2] = v->_XMAXCL;
        if (v->_YMAXCL < w->clip[3]) w->clip[3] = v->_YMAXCL;
    }
    pen = linea_pen(v);
    points[0] = v->_X1; points[1] = v->_Y1; points[2] = v->_X2; points[3] = v->_Y2;
    switch (instruction) {
    case 0xa001: { /* TOS truecolor pixel value is an RGB565 WORD. */
        uint16_t p = v->_INTIN[0];
        unsigned int r = p >> 11, g = (p >> 5) & 63, b = p & 31;
        rgb = ((r << 3 | r >> 2) << 16) | ((g << 2 | g >> 4) << 8) | (b << 3 | b >> 2);
        w->mode = 1;
        vdi_raster_plot(w, v->_PTSIN[0], v->_PTSIN[1], rgb, 1);
        break;
    }
    case 0xa002:
        rgb = vdi_raster_read(w, v->_PTSIN[0], v->_PTSIN[1]);
        regs->d0 = ((rgb >> 8) & 0xf800) | ((rgb >> 5) & 0x7e0) | ((rgb >> 3) & 31);
        break;
    case 0xa003:
        w->line_pen = pen;
        v->_LNMASK = vdi_raster_line(w, points, w->mode != 3 || v->_LSTLIN, v->_LNMASK);
        break;
    case 0xa004:
    case 0xa005: {
        int x, y, left = v->_X1, right = v->_X2;
        int top = v->_Y1, bottom = instruction == 0xa004 ? top : v->_Y2;
        if (left > right) { left = v->_X2; right = v->_X1; }
        if (top > bottom) { top = v->_Y2; bottom = v->_Y1; }
        if (left < w->clip[0]) left = w->clip[0];
        if (top < w->clip[1]) top = w->clip[1];
        if (right > w->clip[2]) right = w->clip[2];
        if (bottom > w->clip[3]) bottom = w->clip[3];
        if (v->_MFILL) { regs->d0 = EINVFN; break; }
        for (y = top; y <= bottom; y++) {
            uint16_t bits = v->_PATPTR ? v->_PATPTR[y & (uint16_t)v->_PATMSK] : 0xffff;
            for (x = left; x <= right; x++)
                vdi_raster_plot(w, x, y, vdi_pens[pen], bits & (0x8000 >> (x & 15)));
        }
        break;
    }
    default:
        regs->d0 = EINVFN;
    }
}
