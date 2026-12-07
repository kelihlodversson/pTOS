/* Packed truecolor workstation driver. SPDX-License-Identifier: GPL-2.0-or-later */
#include "libvdi_driver.h"
#include "cdisbind.h"
#include "gemerror.h"
#include <mint/osbind.h>

#include "raster.h"
#include "portab.h"
#include "vdi_colmap.h"
#include "vdi_patterns.h"
#include "vdi_curves.h"
#include "vdi_geometry.h"
#include "vdi_line_styles.h"
#include "vdi_markers.h"
#include "vdi_stroke.h"
#include "libvdi_display.h"
#include "fonthdr.h"
#include "cuisbind.h"
#if defined(__x86_64__) || defined(__arm__) || defined(__m68k__)
#include "user_callback.h"
#endif

enum { MARK_WIDTH = 15, MARK_HEIGHT = 11, MARK_MAX_HEIGHT = 88 };
enum { VDI_STATE_OPERATION = 1 };
#define SCREEN_PENS 256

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

static void intersect_clip(short bounds[4], const short clip[4])
{
    if (clip[0] > bounds[0]) bounds[0] = clip[0];
    if (clip[1] > bounds[1]) bounds[1] = clip[1];
    if (clip[2] < bounds[2]) bounds[2] = clip[2];
    if (clip[3] < bounds[3]) bounds[3] = clip[3];
}

static void clip_surface(short clip[4], const VDI_SURFACE *target)
{
    int right = target->x + target->width - 1;
    int bottom = target->y + target->height - 1;
    if (target->x > clip[0]) clip[0] = target->x;
    if (target->y > clip[1]) clip[1] = target->y;
    if (right < clip[2]) clip[2] = right;
    if (bottom < clip[3]) clip[3] = bottom;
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

static short pixel_width(int width, int height)
{
#if defined(__x86_64__)
    /* Match the x32 GEM layout geometry during the workstation migration. */
    return vdi_st_pixel_width(width,height);
#else
    (void)width;
    (void)height;
    return 372;
#endif
}

int32_t vdi_display_metrics(VDI_DISPLAY_METRICS *metrics)
{
    CDIS_DISPLAY display;
    const Fonthead *font;
    int32_t result;
    if (!metrics) return EINVAL;
    result = cdis_call(CDIS_DISPLAY_INFO, &display, sizeof(display), 0);
    if (result) return result;
    if (!display.width || !display.height ||
        display.width > INT16_MAX || display.height > INT16_MAX) return ERANGE;
    font = vdi_default_font(display.height);
    *metrics = (VDI_DISPLAY_METRICS){display.width, display.height,
        pixel_width(display.width, display.height), 372,
        font->max_cell_width, font->form_height, SCREEN_PENS};
    return 0;
}

short vdi_font_pixel_width(const struct screen *w)
{
    return w->target.pixels && !w->surface ? 372 : pixel_width(w->width, w->height);
}

static void capabilities(const struct screen *w, VDIPB *pb, int extended)
{
    int i;
    for (i = 0; i < 45; i++) pb->intout[i] = 0;
    for (i = 0; i < 12; i++) pb->ptsout[i] = 0;
    if (extended) {
        pb->intout[2] = VDI_TEXT_STYLES;
        pb->intout[7] = 1;      /* contour fill */
        pb->intout[8] = 1;      /* character rotation */
        pb->intout[9] = 4;      /* writing modes */
        pb->intout[11] = 1;     /* text alignment */
        pb->intout[4] = 32;
        for (i = 0; i < 4; i++) pb->ptsout[i] = w->clip[i];
    } else {
        pb->intout[0] = w->width - 1;
        pb->intout[1] = w->height - 1;
        pb->intout[3] = vdi_font_pixel_width(w);
        pb->intout[4] = 372;
        pb->intout[5] = 3;      /* system bitmap font sizes */
        pb->intout[6] = 7;      /* six standard patterns and one custom */
        pb->intout[8] = 6;      /* six marker shapes */
        pb->intout[9] = 8;      /* marker scales */
        pb->intout[10] = 1;      /* one bitmap font */
        pb->intout[11] = 24;    /* fill patterns */
        pb->intout[12] = 12;    /* hatch styles */
        pb->intout[13] = SCREEN_PENS; /* selectable colour indices */
        pb->intout[14] = 9;     /* supported GDP operations */
        for (i = 0; i < 9; i++) {
            pb->intout[15 + i] = i + 1;
            pb->intout[25 + i] = i == 1 || i == 5 || i == 7 ? 0 : 3;
        }
        pb->intout[35] = 1;     /* colour display */
        pb->intout[37] = 1;     /* polygon fill */
        vdi_bitmap_font_sizes(pb->ptsout);
        pb->ptsout[4] = 1; pb->ptsout[6] = VDI_MAX_LINE_WIDTH;
        pb->ptsout[8] = MARK_WIDTH; pb->ptsout[9] = MARK_HEIGHT;
        pb->ptsout[10] = MARK_WIDTH * 8; pb->ptsout[11] = MARK_MAX_HEIGHT;
    }
    pb->control[4] = 45;
    pb->control[2] = 6;
}

static short in_range(short value, int min, int max, short fallback)
{
    return value >= min && value <= max ? value : fallback;
}

void *vdi_screen_open(void *parent, VDIPB *pb, VDI_SURFACE *surface,
                      const int16_t clip[4], VDI_RENDER_CONTEXT *context)
{
    struct screen *w, *p = parent;
    VDI_DISPLAY_METRICS display;
    int i, result;
    if (!pb->intout || !pb->ptsout || !pb->intin || pb->control[3] < 11)
        return 0;
    w = allocate(sizeof(*w) + sizeof(*w->palette));
    if (!w) return 0;
    *w = (struct screen){0};
    if (p && pb->control[5] == 1) {
        if (!bitmap(w, pb)) goto fail;
    } else if (p && !pb->control[5] && (!p->target.pixels || p->surface)) {
        w->width = p->width;
        w->height = p->height;
        surface = p->surface;
        clip = p->limit;
        context = p->context;
    } else {
        if (p || pb->control[5]) goto fail;
        result = vdi_display_metrics(&display);
        if (result == EUNDEV && surface && !surface->x && !surface->y) {
            w->width = surface->width;
            w->height = surface->height;
        } else if (result) {
            goto fail;
        } else {
            w->width = display.width;
            w->height = display.height;
        }
    }
    w->palette = (void *)(w + 1);
    vdi_palette_init(w->palette);
    vdi_bitmap_font_init(w);
    w->mode = 1;
    w->line_style = in_range(pb->intin[1], 1, 7, 1);
    w->line_width = 1;
    w->line_pattern = 0xffff;
    w->mark_style = in_range(pb->intin[3], 1, 6, 3);
    w->mark_pen = in_range(pb->intin[4], 0, 255, 1);
    w->mark_height = MARK_HEIGHT;
    w->mark_scale = 1;
    w->fill_perimeter = 1;
    /* Retain the initial solid fill for the existing packed bitmap ABI. */
    w->fill_style = w->target.pixels ? 1 : in_range(pb->intin[7], 0, 4, 0);
    w->fill_index = in_range(pb->intin[8], 1, w->fill_style == 2 ? 24 : 12, 1);
    for (i = 0; i < 16; i++) w->fill_pattern[i] = 0xffff;
    w->line_pen = (unsigned short)pb->intin[2] < 256 ? pb->intin[2] : 1;
    w->text_pen = (unsigned short)pb->intin[6] < 256 ? pb->intin[6] : 1;
    w->fill_pen = (unsigned short)pb->intin[9] < 256 ? pb->intin[9] : 1;
    vdi_raster_clip(w);
    if (surface) {
        vdi_surface_retain(surface);
        w->surface = surface;
        w->target = *surface;
        clip_surface(w->clip, surface);
        if (clip) intersect_clip(w->clip, clip);
    }
    __builtin_memcpy(w->limit,w->clip,sizeof(w->limit));
    if (context) {
        vdi_context_retain(context);
        w->context = context;
    }
    capabilities(w, pb, 0);
    return w;
fail:
    Mfree(w);
    return 0;
}

static void *screen_open(void *parent, VDIPB *pb)
{
    return vdi_screen_open(parent, pb, 0, 0, 0);
}

static void screen_close(void *state)
{
    struct screen *w = state;
    vdi_bitmap_font_close(w);
    if (w->owned) Mfree(w->target.pixels);
    vdi_surface_unmap(w->surface);
    vdi_context_release(w->context);
    Mfree(w);
}

static short coordinate(int value)
{
    if (value > INT16_MAX) return INT16_MAX;
    if (value < INT16_MIN) return INT16_MIN;
    return value;
}

static void stroke_cap(struct screen *w, int x, int y, const short *spans, int rows)
{
    int row;
    for (row = 1 - rows; row < rows; row++) {
        short extent = spans[vdi_stroke_abs(row)];
        short span[4] = {coordinate(x - extent), coordinate(y + row),
                         coordinate(x + extent), coordinate(y + row)};
        vdi_raster_rect(w, span, w->line_pen, 0, 0);
    }
}

static void wide_polyline(struct screen *w, const short *p, int count, int closed)
{
    struct screen stroke = *w;
    short spans[VDI_CIRCLE_ROWS];
    int rows = vdi_stroke_circle(spans, w->line_width, 1, 1);
    int i, x = p[0], y = p[1];
    stroke.fill_pen = w->line_pen;
    stroke.fill_perimeter = 1;
    if (closed || w->line_start == VDI_ROUND_END) stroke_cap(w, x, y, spans, rows);
    for (i = 1; i < count; i++) {
        int next_x = p[2 * i], next_y = p[2 * i + 1];
        int dx = next_x - x, dy = next_y - y;
        short offset[2], box[8];
        int ox, oy;
        if (!dx && !dy) continue;
        if (!dx) { ox = spans[0]; oy = 0; }
        else if (!dy) { ox = 0; oy = rows - 1; }
        else {
            vdi_stroke_perpendicular(spans, rows, -dy, dx, offset);
            ox = offset[0]; oy = offset[1];
        }
        box[0] = coordinate(x + ox);      box[1] = coordinate(y + oy);
        box[2] = coordinate(x - ox);      box[3] = coordinate(y - oy);
        box[4] = coordinate(next_x - ox); box[5] = coordinate(next_y - oy);
        box[6] = coordinate(next_x + ox); box[7] = coordinate(next_y + oy);
        vdi_raster_polygon(&stroke, box, 4, 0, 0);
        if (i < count - 1 || (!closed && w->line_end == VDI_ROUND_END))
            stroke_cap(w, next_x, next_y, spans, rows);
        x = next_x;
        y = next_y;
    }
}

static void arrowhead(struct screen *w, short *tip, int count, int step)
{
    int32_t head[4];
    struct screen fill = *w;
    short triangle[6], *candidate = tip;
    int i;

    for (i = 1; i < count; i++) {
        candidate += step;
        if (vdi_stroke_arrow((int32_t)tip[0] - candidate[0],
                             (int32_t)tip[1] - candidate[1], w->line_width,
                             pixel_width(w->width, w->height), 372, head)) {
            triangle[0] = coordinate(tip[0] + head[2] - head[0]);
            triangle[1] = coordinate(tip[1] + head[3] - head[1]);
            triangle[2] = coordinate(tip[0] - head[2] - head[0]);
            triangle[3] = coordinate(tip[1] - head[3] - head[1]);
            triangle[4] = tip[0];
            triangle[5] = tip[1];
            fill.fill_pen = w->line_pen;
            fill.fill_style = fill.fill_perimeter = 1;
            vdi_raster_polygon(&fill, triangle, 3, 0, 0);

            tip[0] = coordinate(tip[0] - head[0]);
            tip[1] = coordinate(tip[1] - head[1]);
            while ((candidate -= step) != tip) {
                candidate[0] = tip[0];
                candidate[1] = tip[1];
            }
            return;
        }
    }
}

static void stroke_polyline(struct screen *w, const short *p, int count, int closed)
{
    static const uint16_t styles[] = VDI_LINE_STYLES;
    uint16_t pattern = w->line_style == 7 ? w->line_pattern : styles[w->line_style - 1];
    int i;
    if (w->line_width > 1) {
        wide_polyline(w, p, count, closed);
        return;
    }
    for (i = 1; i < count; i++)
        pattern = vdi_raster_line(w, p + 2 * (i - 1),
                                  i == count - 1 && !closed, pattern, w->line_pen);
}

static int polyline(struct screen *w, const short *p, int count)
{
    short local[32], *points;
    unsigned long bytes;
    int closed;
    if (count < 2) return 0;
    closed = count > 2 && p[0] == p[2 * (count - 1)] && p[1] == p[2 * (count - 1) + 1];
    if (closed || (w->line_start != VDI_ARROW_END && w->line_end != VDI_ARROW_END)) {
        stroke_polyline(w, p, count, closed);
        return 0;
    }
    bytes = count * 2UL * sizeof(*p);
    points = bytes <= sizeof(local) ? local : allocate(bytes);
    if (!points) return ENSMEM;
    __builtin_memcpy(points, p, bytes);
    if (w->line_start == VDI_ARROW_END) arrowhead(w, points, count, 2);
    if (w->line_end == VDI_ARROW_END) arrowhead(w, points + 2 * (count - 1), count, -2);
    stroke_polyline(w, points, count, 0);
    if (points != local) Mfree(points);
    return 0;
}

static void markers(struct screen *w, const short *p, int count)
{
    int i, lines, vertices;
    for (i = 0; i < count; i++) {
        const short *shape = vdi_marker_shape[w->mark_style - 1];
        for (lines = *shape++; lines > 0; lines--) {
            short edge[4];
            vertices = *shape++;
            edge[0] = coordinate(p[2*i] + w->mark_scale * *shape++);
            edge[1] = coordinate(p[2*i+1] + w->mark_scale * *shape++);
            while (--vertices > 0) {
                edge[2] = coordinate(p[2*i] + w->mark_scale * *shape++);
                edge[3] = coordinate(p[2*i+1] + w->mark_scale * *shape++);
                vdi_raster_line(w, edge, vertices == 1, 0xffff, w->mark_pen);
                edge[0] = edge[2]; edge[1] = edge[3];
            }
        }
    }
}

static int curve(struct screen *w, const VDIPB *pb, const uint16_t *pattern, uint16_t mask)
{
    short points[2 * (128 + 2)];
    const short *p = pb->ptsin, *in = pb->intin, *c = pb->control;
    int rx, ry, steps, i, start = 0, sweep = 3600, x, y, count = 0;
    int sub = c[5];
    if (sub == 2 || sub == 3) {
        if (c[1] < 4) return EINVAL;
        rx = ry = p[6];
    } else if (sub == 4) {
        if (c[1] < 3) return EINVAL;
        rx = ry = p[4];
    } else {
        if (c[1] < 2) return EINVAL;
        rx = p[2];
        ry = p[3];
    }
    if (sub != 4 && sub != 5) {
        if (c[3] < 2 || !in) return EINVAL;
        start = in[0];
        sweep = (in[1] - start) % 3600;
        if (sweep < 0) sweep += 3600;
        if (sweep == 0 && in[1] != start) sweep = 3600;
    }
    if (rx < 0) rx = -rx;
    if (ry < 0) ry = -ry;
    if (p[0] + rx < w->clip[0] || p[0] - rx > w->clip[2] ||
        p[1] + ry < w->clip[1] || p[1] - ry > w->clip[3])
        return 0;
    steps = (rx > ry ? rx : ry) / 4;
    if (steps < 32) steps = 32;
    if (steps > 128) steps = 128;
    for (i = 0; i <= steps; i++) {
        vdi_curve_offset(start + sweep * i / steps, rx, ry, &x, &y);
        x = coordinate(x + p[0]); y = coordinate(y + p[1]);
        if (count && points[2*count-2] == x && points[2*count-1] == y)
            continue;
        points[2*count] = x; points[2*count+1] = y;
        count++;
    }
    if (sub == 2 || sub == 6) {
        return polyline(w, points, count);
    } else {
        if (sub == 3 || sub == 7) {
            points[2*count] = p[0]; points[2*count+1] = p[1];
            count++;
        } else if (count > 1 && points[2*count-2] == points[0] &&
                   points[2*count-1] == points[1]) {
            count--;
        }
        vdi_raster_polygon(w, points, count, pattern, mask);
    }
    return 0;
}

static int draw(struct screen *w, VDIPB *pb)
{
    short *c = pb->control;
    const short *p = pb->ptsin, *in = pb->intin;
    int i;
    switch (c[0]) {
    case 3: { /* v_clrwk */
        short bounds[4] = {0, 0, w->width - 1, w->height - 1};
        struct screen clear = *w;
        if (!w->target.pixels) return EACCDN;
        clear.mode = 1;
        vdi_raster_rect(&clear, bounds, 0, 0, 0);
        break;
    }
    case 6: /* v_pline */
        if (!w->target.pixels) return EACCDN;
        if (p) return polyline(w, p, c[1]);
        break;
    case 7: /* v_pmarker */
        if (!w->target.pixels) return EACCDN;
        if (p) markers(w, p, c[1]);
        break;
    case 8: /* v_gtext */
    case 241: /* v_ftext and v_ftext_offset */
        if (!w->target.pixels) return EACCDN;
        if (!p || !in || c[1] < 1 || (c[0] == 8 && c[1] != 1)) return EINVAL;
        if (c[1] == 1) vdi_bitmap_text(w, p[0], p[1], in, c[3]);
        else vdi_bitmap_positioned(w, p, c[1] - 1, in, c[3]);
        break;
    case 105: /* v_get_pixel */
        if (!p || c[1] != 1 || !pb->intout) return EINVAL;
        i = vdi_raster_pixel(w, p[0], p[1]);
        if (i < 0) return EACCDN;
        pb->intout[0] = vdi_palette_index(i);
        pb->intout[1] = i;
        c[4] = 2;
        break;
    case 109: case 110: case 121:
        return vdi_raster_blit(w, pb);
    case 9: /* v_fillarea */
    case 11: /* GDP */
    case 103: /* v_contourfill */
    case 114: { /* vr_recfl */
        uint16_t mask;
        const uint16_t *pattern = vdi_fill_pattern(w->fill_style, w->fill_index - 1,
                                                   w->fill_pattern, &mask);
        if (!w->target.pixels) return EACCDN;
        if (!p) return EINVAL;
        if (c[0] == 103) {
            if (c[1] != 1 || c[3] != 1 || !in) return EINVAL;
            return vdi_raster_contour(w, p[0], p[1], in[0], pattern, mask,NULL);
        }
        if (c[0] == 9) {
            vdi_raster_polygon(w, p, c[1], pattern, mask);
        } else if (c[0] == 11) {
            short corners[8];
            if (c[5] >= 2 && c[5] <= 7) return curve(w, pb, pattern, mask);
            if (c[1] != 2) return EINVAL;
            if (c[5] == 10) {
                if (c[3] < 2 || !in) return EINVAL;
                if (w->target.pixels) vdi_bitmap_justified(w, p, in, c[3]);
                break;
            }
            if (c[5] == 8 || c[5] == 9) {
                short box[2 * (VDI_ROUND_BOX_EDGES + 1)];
                vdi_rounded_box(p, w->width - 1, 1, 1, box);
                if (c[5] == 8) return polyline(w, box, VDI_ROUND_BOX_EDGES + 1);
                else vdi_raster_polygon(w, box, VDI_ROUND_BOX_EDGES, pattern, mask);
                break;
            }
            if (c[5] != 1) return EINVFN;
            corners[0] = corners[6] = p[0]; corners[1] = corners[3] = p[1];
            corners[2] = corners[4] = p[2]; corners[5] = corners[7] = p[3];
            vdi_raster_polygon(w, corners, 4, pattern, mask);
        } else {
            if (c[1] != 2) return EINVAL;
            vdi_raster_rect(w, p, w->fill_pen, pattern, mask);
        }
        break;
    }
    default:
        return VDI_STATE_OPERATION;
    }
    return 0;
}

static int attributes(struct screen *w, VDIPB *pb)
{
    short *c = pb->control;
    const short *p = pb->ptsin, *in = pb->intin;

    switch (c[0]) {
    case 16: /* vsl_width */
        if (p && c[1] == 1 && pb->ptsout) {
            pb->ptsout[0] = w->line_width = vdi_line_width(p[0], VDI_MAX_LINE_WIDTH);
            pb->ptsout[1] = 0;
            c[2] = 1;
        }
        break;
    case 35: /* vql_attributes */
        if (pb->intout && pb->ptsout) {
            pb->intout[0] = w->line_style;
            pb->intout[1] = w->line_pen;
            pb->intout[2] = w->mode;
            pb->ptsout[0] = w->line_width;
            pb->ptsout[1] = 0;
            c[4] = 3; c[2] = 1;
        }
        break;
    case 108: /* vsl_ends */
        if (in && c[3] == 2 && pb->intout) {
            pb->intout[0] = w->line_start = in_range(in[0], VDI_SQUARE_END, VDI_ROUND_END, VDI_SQUARE_END);
            pb->intout[1] = w->line_end = in_range(in[1], VDI_SQUARE_END, VDI_ROUND_END, VDI_SQUARE_END);
            c[4] = 2;
        }
        break;
    case 14: /* vs_color */
        if (in && c[3] == 4 && (unsigned short)in[0] < 256)
            vdi_palette_set(w->palette, in[0], in + 1);
        break;
    case 26: /* vq_color */
        if (in && c[3] == 2 && pb->intout) {
            short pen = in[0];
            pb->intout[0] = -1;
            if ((unsigned short)pen < 256) {
                pb->intout[0] = pen;
                vdi_palette_get(w->palette, pen, in[1] != 0, pb->intout + 1);
                c[4] = 4;
            } else {
                c[4] = 1;
            }
        }
        break;
    case 18: /* vsm_type */
    case 20: /* vsm_color */
        if (in && c[3] == 1 && pb->intout) {
            if (c[0] == 18)
                pb->intout[0] = w->mark_style = in_range(in[0], 1, 6, 3);
            else
                pb->intout[0] = w->mark_pen = in_range(in[0], 0, 255, 1);
            c[4] = 1;
        }
        break;
    case 19: /* vsm_height */
        if (p && c[1] == 1 && pb->ptsout) {
            w->mark_height = p[1] < MARK_HEIGHT ? MARK_HEIGHT :
                             p[1] > MARK_MAX_HEIGHT ? MARK_MAX_HEIGHT : p[1];
            w->mark_scale = (w->mark_height + MARK_HEIGHT / 2) / MARK_HEIGHT;
            pb->ptsout[0] = w->mark_scale * MARK_WIDTH;
            pb->ptsout[1] = w->mark_scale * MARK_HEIGHT;
            c[2] = 1;
        }
        break;
    case 36: /* vqm_attributes */
        if (pb->intout && pb->ptsout) {
            pb->intout[0] = w->mark_style - 1;
            pb->intout[1] = w->mark_pen;
            pb->intout[2] = w->mode;
            pb->ptsout[0] = 0; pb->ptsout[1] = w->mark_height;
            c[4] = 3; c[2] = 1;
        }
        break;
    case 37: /* vqf_attributes */
        if (pb->intout) {
            pb->intout[0] = w->fill_style;
            pb->intout[1] = w->fill_pen;
            pb->intout[2] = w->fill_index;
            pb->intout[3] = w->mode;
            pb->intout[4] = w->fill_perimeter;
            c[4] = 5;
        }
        break;
    case 33: /* vsin_mode */
    case 115: /* vqin_mode (TOS returns request=0, sample=1) */
        if (in && pb->intout && c[3] == (c[0] == 33 ? 2 : 1) &&
            in[0] >= 1 && in[0] <= 4) {
            unsigned char *mode = &w->input_mode[in[0] - 1];
            if (c[0] == 33) {
                if (in[1] < 1 || in[1] > 2) return EINVAL;
                __atomic_store_n(mode,in[1] - 1,__ATOMIC_RELAXED);
            }
            pb->intout[0] = __atomic_load_n(mode,__ATOMIC_RELAXED) + (c[0] == 33);
            c[4] = 1;
        }
        break;
    case 15: /* vsl_type */
    case 23: /* vsf_interior */
    case 24: /* vsf_style */
        if (in && c[3] == 1 && pb->intout) {
            if (c[0] == 15)
                pb->intout[0] = w->line_style = in_range(in[0], 1, 7, 1);
            else if (c[0] == 23)
                pb->intout[0] = w->fill_style = in_range(in[0], 0, 4, 0);
            else
                pb->intout[0] = w->fill_index = in_range(in[0], 1, w->fill_style == 2 ? 24 : 12, 1);
            c[4] = 1;
        }
        break;
    case 104: /* vsf_perimeter */
        if (in && c[3] == 1 && pb->intout) {
            pb->intout[0] = w->fill_perimeter = in[0] != 0;
            c[4] = 1;
        }
        break;
    case 112: /* vsf_udpat */
        if (in && c[3] == 16)
            __builtin_memcpy(w->fill_pattern, in, sizeof(w->fill_pattern));
        break;
    case 113: /* vsl_udsty */
        if (in && c[3] == 1) w->line_pattern = in[0];
        break;
    case 17: /* vsl_color */
    case 22: /* vst_color */
    case 25: /* vsf_color */
    case 32: /* vswr_mode */
        if (in && c[3] == 1 && pb->intout) {
            short *attr = c[0] == 17 ? &w->line_pen : c[0] == 25 ? &w->fill_pen :
                          c[0] == 22 ? &w->text_pen : &w->mode;
            if (c[0] == 32) *attr = in[0] >= 1 && in[0] <= 4 ? in[0] : 1;
            else *attr = (unsigned short)in[0] < 256 ? in[0] : 1;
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
            if (w->surface) intersect_clip(w->clip, w->limit);
            if (in[0]) {
                short bounds[4] = {p[0], p[1], p[2], p[3]};
                short tmp;
                if (bounds[0] > bounds[2]) { tmp = bounds[0]; bounds[0] = bounds[2]; bounds[2] = tmp; }
                if (bounds[1] > bounds[3]) { tmp = bounds[1]; bounds[1] = bounds[3]; bounds[3] = tmp; }
                intersect_clip(w->clip, bounds);
            }
        }
        break;
    default:
        return vdi_bitmap_font_attributes(w, pb);
    }
    return E_OK;
}

static int draw_target(const struct screen *w, VDIPB *pb, const VDI_SURFACE *target,
                        const int16_t clip[4])
{
    struct screen drawing = *w;
    drawing.target = *target;
    vdi_raster_clip(&drawing);
    clip_surface(drawing.clip, target);
    if (clip) intersect_clip(drawing.clip, clip);
    __builtin_memcpy(drawing.limit,drawing.clip,sizeof(drawing.limit));
    intersect_clip(drawing.clip,w->clip);
    return draw(&drawing, pb);
}

static int query_pointer(VDIPB *pb)
{
    LONG x, y, session, result;
    ULONG buttons, modifiers;
    if (!pb->intout || !pb->ptsout) return EINVAL;
    session = cuis_native_call(CUIS_SESSION_START,0,0,0,0,0,0);
    if (session < 0) return session;
    result = cuis_native_call(CUIS_INPUT_STATE,session,(uintptr_t)&x,(uintptr_t)&y,
                          (uintptr_t)&buttons,(uintptr_t)&modifiers,0);
    if (result != E_OK) return result;
    pb->intout[0] = buttons;
    pb->ptsout[0] = coordinate(x);
    pb->ptsout[1] = coordinate(y);
    pb->control[2] = pb->control[4] = 1;
    return E_OK;
}

static int update_pointer(const VDIPB *pb)
{
    ULONG operation;
    uintptr_t form = 0;
    switch (pb->control[0]) {
    case 111:
        if (!pb->intin || pb->control[3] != sizeof(MFORM)/sizeof(short)) return EINVAL;
        operation = CUIS_POINTER_FORM;
        form = (uintptr_t)pb->intin;
        break;
    case 122:
        if (!pb->intin || pb->control[3] != 1) return EINVAL;
        operation = pb->intin[0] ? CUIS_POINTER_SHOW : CUIS_POINTER_SHOW_RESET;
        break;
    default:
        operation = CUIS_POINTER_HIDE;
        break;
    }
    return vdi_cuis_pointer(operation,form);
}

#if defined(__x86_64__) || defined(__arm__) || defined(__m68k__)
static int exchange_timer(VDIPB *pb)
{
    USER_CALLBACK_TIMER_RESULT reply = {0};
    uintptr_t handler;
    short *control = pb->control;
    LONG result;

    if (!pb->intout) return EINVAL;
    __builtin_memcpy(&handler, control + 7, sizeof(handler));
    result = user_callback_call(USER_CALLBACK_TIMER_EXCHANGE,handler,(uintptr_t)&reply,0);
    pb->intout[0] = reply.tick_ms;
    __builtin_memcpy(control + 7 + sizeof(handler) / sizeof(*control), &reply.old_handler, sizeof(handler));
    if (result == E_OK) control[4] = 1;
    return result;
}

static int exchange_pointer(VDIPB *pb)
{
    uintptr_t handler;
    ULONG channel, old = 0;
    short *control = pb->control;
    LONG result;

    switch (control[0]) {
    case 125: channel = USER_POINTER_BUTTON; break;
    case 126: channel = USER_POINTER_MOTION; break;
    case 127: channel = USER_POINTER_CURSOR; break;
    default: channel = USER_POINTER_WHEEL; break;
    }
    __builtin_memcpy(&handler, control + 7, sizeof(handler));
    result = user_callback_call(USER_CALLBACK_POINTER_EXCHANGE,channel,handler,(uintptr_t)&old);
    __builtin_memcpy(control + 7 + sizeof(handler) / sizeof(*control), &old, sizeof(handler));
    return result;
}
#endif

int vdi_screen_call(void *state, VDIPB *pb)
{
    struct screen *w = state;
    VDI_SURFACE view, *surface = 0;
    int16_t clip[4];
    int result;
    if (pb->control[0] == 5) return vdi_console_escape(pb);
    if (pb->control[0] == 28 || pb->control[0] == 30 || pb->control[0] == 31)
        return vdi_workstation_input(w,pb);
#if defined(__x86_64__) || defined(__arm__) || defined(__m68k__)
    /* A timer handler may reenter this workstation at the syscall return. */
    if (pb->control[0] == 118) return exchange_timer(pb);
    if ((pb->control[0] >= 125 && pb->control[0] <= 127) || pb->control[0] == 134)
        return exchange_pointer(pb);
#endif
    if (pb->control[0] == 124) return query_pointer(pb);
    if (pb->control[0] == 111 || pb->control[0] == 122 || pb->control[0] == 123)
        return update_pointer(pb);
    if (pb->control[0] == 128) {
        LONG state;
        if (!pb->intout) return EINVAL;
        state = Kbshift(-1);
        if (state < 0) return state;
        pb->intout[0] = state & 15;
        pb->control[4] = 1;
        return E_OK;
    }
    if (w->context) surface = vdi_context_snapshot(w->context, &view, clip);
    while (__atomic_test_and_set(&w->locked, __ATOMIC_ACQUIRE)) { }
    result = surface ? draw_target(w, pb, &view, clip) : draw(w, pb);
    if (result == VDI_STATE_OPERATION) result = attributes(w, pb);
    __atomic_clear(&w->locked, __ATOMIC_RELEASE);
    vdi_surface_unmap(surface);
    return result;
}

static void screen_dispatch(void *state, VDIPB *pb) { (void)vdi_screen_call(state, pb); }

int vdi_screen_draw(void *state, VDIPB *pb, const VDI_SURFACE *target,
                    const int16_t clip[4])
{
    struct screen *w = state;
    int result;
    while (__atomic_test_and_set(&w->locked, __ATOMIC_ACQUIRE)) { }
    if (w->target.pixels) {
        __atomic_clear(&w->locked, __ATOMIC_RELEASE);
        return EINVFN;
    }
    result = draw_target(w, pb, target, clip);
    __atomic_clear(&w->locked, __ATOMIC_RELEASE);
    return result == VDI_STATE_OPERATION ? EINVFN : result;
}

const VDI_DRIVER vdi_screen_driver = {
    VDI_DRIVER_ABI, sizeof(VDI_DRIVER), screen_open, screen_dispatch, screen_close
};
