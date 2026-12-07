/* Atari Line-A process-local compatibility on packed CDIS surfaces.
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include <mint/linea.h>
#include <mint/osbind.h>
#include <stddef.h>
#include "vdi_linea.h"
#include "raster.h"
#include "cdisbind.h"
#include "cuis.h"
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
    CDIS_DISPLAY display;
    struct linea_state *s;
    struct screen *w;
    short *end;
    int64_t memory;
    unsigned long stride;

    if (fd < 0 && (cdis_call(CDIS_DISPLAY_INFO, &display, sizeof(display), 0) ||
                   display.width > INT16_MAX || display.height > INT16_MAX))
        return 0;
    memory = dl_syscall(GEMDOS_MMAP, 0, sizeof(*s), PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS | MAP_SCOPED, UINT64_MAX, 0);
    if (memory <= 0) return 0;
    s = (struct linea_state *)(uintptr_t)memory;
    w = &s->target;
    if (fd >= 0) {
        if (vdi_target_map(&w->target, fd, 0, 0, UINT16_MAX)) {
            dl_syscall(GEMDOS_MUNMAP, (uintptr_t)s, sizeof(*s), 0, 0, 0, 0);
            return 0;
        }
        display.width = w->target.width;
        display.height = w->target.height;
    }
    stride = w->target.stride;
    w->width = display.width;
    w->height = display.height;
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
static short linea_pen(short index)
{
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
    if (instruction < 0xa000 || instruction > 0xa00f || instruction == 0xa007 ||
        instruction == 0xa00c || instruction == 0xa00d) {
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
            vdi_target_unmap(&fresh->target.target);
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
    if (instruction >= 0xa009 && instruction <= 0xa00b) {
        int error;

        if (instruction == 0xa00b)
            error = vdi_cuis_pointer(CUIS_POINTER_FORM,(uintptr_t)v->_INTIN);
        else if (instruction == 0xa00a)
            error = vdi_cuis_pointer(CUIS_POINTER_HIDE,0);
        else
            error = vdi_cuis_pointer(v->_INTIN[0] ? CUIS_POINTER_SHOW : CUIS_POINTER_SHOW_RESET,0);
        if (error) regs->d0 = error;
        return;
    }
    if (instruction == 0xa00e) {
        short control[15] = {0, 4};
        short input[3] = {v->_INTIN[0] & ~16,v->_INTIN[1],v->_INTIN[2]};
        VDIPB pb = {control, input, v->_PTSIN, NULL, NULL};
        int error;
        /* CPYRASTER ignores the Line-A clip and resolves screen MFDBs
         * against the delegated surface. The shared ROP clips to both
         * backings and snapshots overlapping copies. The legacy packed
         * backend applied the raster operation without a pattern. */
        control[0] = v->_COPYTRAN ? 121 : 109;
        control[3] = v->_COPYTRAN ? 3 : 1;
        __builtin_memcpy(control+7, v->_CONTRL+7, 2*sizeof(MFDB *));
        error = vdi_raster_blit(w,&pb);
        if (error) regs->d0 = error;
        return;
    }
    if (!w->target.pixels) { regs->d0 = EACCDN; return; }
    w->mode = v->_WMODE + 1;
    vdi_raster_clip(w);
    if (instruction >= 0xa003 && v->_CLIP) {
        if (v->_XMINCL > w->clip[0]) w->clip[0] = v->_XMINCL;
        if (v->_XMAXCL < w->clip[2]) w->clip[2] = v->_XMAXCL;
        /* A006 receives a single selected row. TOS only clips its X span. */
        if (instruction != 0xa006) {
            if (v->_YMINCL > w->clip[1]) w->clip[1] = v->_YMINCL;
            if (v->_YMAXCL < w->clip[3]) w->clip[3] = v->_YMAXCL;
        }
    }
    pen = linea_pen((!!v->_COLBIT0) | (!!v->_COLBIT1 << 1) |
                    (!!v->_COLBIT2 << 2) | (!!v->_COLBIT3 << 3));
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
        v->_LNMASK = vdi_raster_line(w, points, w->mode != 3 || v->_LSTLIN,
                                    v->_LNMASK, pen);
        break;
    case 0xa004:
    case 0xa005:
        if (v->_MFILL) { regs->d0 = EINVFN; break; }
        if (instruction == 0xa004) points[3] = points[1];
        vdi_raster_rect(w, points, pen, (const uint16_t *)v->_PATPTR, v->_PATMSK);
        break;
    case 0xa006: {
        int count = v->_CONTRL[1];
        int limit = v->_PTSIN == s->ptsin ? ARRAY_SIZE(s->ptsin) / 2 : 256;
        if (count < 3 || count > limit) { regs->d0 = ERANGE; break; }
        /* Like the legacy Line-A polygon, use a single plane of pattern. */
        w->fill_pen = pen;
        vdi_raster_polygon_row(w, v->_PTSIN, count, v->_Y1,
                                (const uint16_t *)v->_PATPTR, v->_PATMSK);
        break;
    }
    case 0xa008: {
        int error = vdi_linea_glyph(w,v,linea_pen(v->_TEXTFG));
        if (error) regs->d0 = error;
        break;
    }
    case 0xa00f: {
        int error;
        if (v->_MFILL) { regs->d0 = EINVFN; break; }
        w->fill_pen = pen;
        error = vdi_raster_contour(w,v->_PTSIN[0],v->_PTSIN[1],v->_INTIN[0],
                                  (const uint16_t *)v->_PATPTR,v->_PATMSK,v->_SEEDABORT);
        if (error) regs->d0 = error;
        break;
    }
    default:
        regs->d0 = EINVFN;
    }
}
