/* System bitmap fonts on native userspace render targets.
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "raster.h"
#include "vdi_font_scale.h"
#include "vdi_text_geometry.h"
#include "vdi_charmap.h"
#include "portab.h"
#include "fonthdr.h"

extern const Fonthead fnt_st_6x6, fnt_st_8x8, fnt_st_8x16;
static const Fonthead *const fonts[] = { &fnt_st_6x6, &fnt_st_8x8, &fnt_st_8x16 };

#define BOLD       1
#define LIGHT       2
#define UNDERLINE   8

void vdi_bitmap_font_init(struct screen *w)
{
    w->font = w->target.pixels ? &fnt_st_8x16 : vdi_default_font(w->height);
    w->font_up = 1;
    w->char_map = MAP_ATARI;
}

const Fonthead *vdi_default_font(int height)
{
    return height < 400 ? &fnt_st_8x8 : &fnt_st_8x16;
}

void vdi_bitmap_font_sizes(short points[4])
{
    points[0] = fnt_st_6x6.max_char_width;
    points[1] = fnt_st_6x6.top;
    points[2] = fnt_st_8x16.max_char_width;
    points[3] = fnt_st_8x16.top;
}

static int size(const struct screen *w, unsigned int n)
{
    return vdi_font_scaled_size(n, w->font_increment, w->font_up);
}

static int advance(const struct screen *w, unsigned int n)
{
    return vdi_font_advance(n, w->font_increment, w->font_up);
}

static int top(const struct screen *w, unsigned int n)
{
    return size(w, n) + (w->font_increment == 0xffff);
}

static void metrics(const struct screen *w, short points[4])
{
    const Fonthead *font = w->font;
    points[0] = size(w, font->max_char_width);
    points[1] = top(w, font->top);
    points[2] = size(w, font->max_cell_width);
    points[3] = points[1] + size(w, font->bottom) + 1;
}

static int text_left(const struct screen *w, int width)
{
    return w->text_horizontal == 1 ? width / 2 : w->text_horizontal == 2 ? width : 0;
}

static int text_top(const struct screen *w)
{
    const Fonthead *font = w->font;
    int baseline = top(w, font->top);
    switch (w->text_vertical) {
    case 1: return baseline - top(w, font->half);
    case 2: return baseline - top(w, font->ascent);
    case 3: return baseline + size(w, font->bottom);
    case 4: return baseline + size(w, font->descent);
    case 5: return 0;
    default: return baseline;
    }
}

static int glyph_count(const struct screen *w, const short *chars, short count)
{
    short position = 0;
    int total = 0;
    if (w->char_map != MAP_UTF16) return count;
    while (position < count) {
        vdi_unicode_next(w->char_map, chars, count, &position);
        total++;
    }
    return total;
}

static int next_glyph(const struct screen *w, const short *chars, short count, short *position)
{
    if (w->char_map == MAP_ATARI) return (unsigned short)chars[(*position)++];
    return vdi_unicode_to_atari(vdi_unicode_next(w->char_map, chars, count, position));
}

struct justify {
    struct vdi_text_spacing word, character;
};

static void bitmap_text(struct screen *w, int x, int y, const short *chars,
                        short count, int width, struct justify *justify)
{
    static const signed char horizontal[] = {1, 0, -1, 0};
    static const signed char vertical[] = {0, -1, 0, 1};
    const Fonthead *font = w->font;
    const unsigned int cell = font->max_cell_width;
    const unsigned int turn = (w->text_angle / 900) & 3;
    const int dx = horizontal[turn], dy = vertical[turn];
    uint32_t colour = vdi_raster_pen(w, w->text_pen);
    int index, row, col, offset = 0;
    int baseline = top(w, font->top);
    int align, ascent, left, right, upper, lower;
    short position = 0;

    if (count < 1) return;
    align = text_left(w, width);
    ascent = text_top(w);
    x -= dx * align - dy * ascent;
    y -= dy * align + dx * ascent;
    /* Transform the clip once into the glyph space of the whole run. */
    left = dx * (w->clip[dx < 0 ? 2 : 0] - x) + dy * (w->clip[dy < 0 ? 3 : 1] - y);
    right = dx * (w->clip[dx < 0 ? 0 : 2] - x) + dy * (w->clip[dy < 0 ? 1 : 3] - y);
    upper = -dy * (w->clip[dy > 0 ? 2 : 0] - x) + dx * (w->clip[dx < 0 ? 3 : 1] - y);
    lower = -dy * (w->clip[dy > 0 ? 0 : 2] - x) + dx * (w->clip[dx < 0 ? 1 : 3] - y);

    for (index = 0; position < count; index++) {
        unsigned int ch = next_glyph(w, chars, count, &position), first;
        int cell_x = index * cell;
        int glyph_offset = offset;
        if (justify) {
            offset += vdi_text_justify_step(&justify->character);
            if (ch == ' ') offset += vdi_text_justify_step(&justify->word);
        }
        if (advance(w, cell_x) + glyph_offset > right) {
            /* Negative adjustments can move the next glyph back into view. */
            if (justify) continue;
            break;
        }
        if (advance(w, cell_x + cell) + glyph_offset <= left) continue;
        if (ch < font->first_ade || ch > font->last_ade) ch = '?';
        first = font->off_table[ch - font->first_ade];
        for (row = 0; row < font->form_height; row++) {
            const unsigned char *data = font->dat_table + row * font->form_width;
            int first_y = advance(w, row);
            int last_y = advance(w, row + 1);
            int previous = 0;
            if (last_y <= upper) continue;
            if (first_y > lower) break;
            for (col = 0; (unsigned int)col < cell; col++) {
                unsigned int bit = first + col;
                int set = (data[bit / 8] >> (7 - (bit & 7))) & 1;
                int ink = set || ((w->text_effects & BOLD) && previous);
                int ox, oy;
                int first_x = advance(w, cell_x + col) + glyph_offset;
                int last_x = advance(w, cell_x + col + 1) + glyph_offset;
                previous = set;
                for (oy = first_y; oy < last_y; oy++) {
                    int underline = (w->text_effects & UNDERLINE) &&
                        oy > baseline && oy <= baseline + size(w, font->ul_size);
                    for (ox = first_x; ox < last_x; ox++) {
                        int visible = !(w->text_effects & LIGHT) ||
                                      (font->lighten & (0x8000U >> ((ox + oy) & 15)));
                        vdi_raster_plot(w, x + dx * ox - dy * oy,
                                        y + dy * ox + dx * oy, colour,
                                        (ink || underline) && visible);
                    }
                }
            }
        }
    }
}

void vdi_bitmap_text(struct screen *w, int x, int y, const short *chars, short count)
{
    int cells;
    if (count < 1) return;
    cells = glyph_count(w, chars, count);
    bitmap_text(w, x, y, chars, count, advance(w, cells * (int)w->font->max_cell_width), 0);
}

void vdi_bitmap_justified(struct screen *w, const short points[4],
                          const short *input, short count)
{
    struct justify justify = {{0, 0}, {0, 0}};
    const short *chars = input + 2;
    short position = 0;
    int cells = 0, spaces = 0, width;

    count -= 2;
    if (!count) return;
    while (position < count) {
        if (next_glyph(w, chars, count, &position) == ' ') spaces++;
        cells++;
    }
    width = advance(w, cells * (int)w->font->max_cell_width);
    if (input[0] && spaces) {
        justify.word = vdi_text_spacing(points[2] - width, spaces);
        if (input[1]) {
            vdi_text_limit_spacing(&justify.word, w->font->max_cell_width / 2);
            width += justify.word.step * spaces + justify.word.remainder;
        }
    }
    if (input[1])
        justify.character = vdi_text_spacing(points[2] - width, cells - 1);
    bitmap_text(w, points[0], points[1], chars, count, points[2], &justify);
}

static void select_font(struct screen *w, short requested, int point, VDIPB *pb)
{
    const Fonthead *chosen = fonts[0];
    int i, best = 0, scale = 1;
    for (i = 0; i < 3; i++) {
        int value = point ? fonts[i]->point : fonts[i]->top;
        if (value <= requested && value > best) {
            chosen = fonts[i];
            best = value;
            scale = 1;
        }
        if (point && value * 2 <= requested && value * 2 > best) {
            chosen = fonts[i];
            best = value * 2;
            scale = 2;
        }
    }
    w->font = chosen;
    w->font_increment = vdi_font_increment(chosen->top,
        point ? scale * chosen->top : requested < 1 ? 1 : requested, &w->font_up);
    metrics(w, pb->ptsout);
    pb->control[2] = 2;
    if (point) {
        pb->intout[0] = chosen->point * scale;
        pb->control[4] = 1;
    }
}

void vdi_bitmap_font_attributes(struct screen *w, VDIPB *pb)
{
    short *c = pb->control, *out = pb->intout, *p = pb->ptsout;
    const short *in = pb->intin;
    const Fonthead *font = w->font;
    int i, width, height;

    switch (c[0]) {
    case 12: /* vst_height */
        if (p && pb->ptsin && c[1] == 1)
            select_font(w, pb->ptsin[1], 0, pb);
        break;
    case 13: /* vst_rotation */
        if (out && in && c[3] == 1) {
            out[0] = w->text_angle = vdi_text_angle(in[0]);
            c[4] = 1;
        }
        break;
    case 21: /* vst_font */
        if (out && in && c[3] == 1) {
            out[0] = font->font_id;
            c[4] = 1;
        }
        break;
    case 38: /* vqt_attributes */
        if (out && p) {
            out[0] = font->font_id; out[1] = w->text_pen; out[2] = w->text_angle;
            out[3] = w->text_horizontal; out[4] = w->text_vertical; out[5] = w->mode;
            metrics(w, p);
            c[4] = 6; c[2] = 2;
        }
        break;
    case 39: /* vst_alignment */
        if (out && in && c[3] == 2) {
            out[0] = w->text_horizontal = (unsigned short)in[0] <= 2 ? in[0] : 0;
            out[1] = w->text_vertical = (unsigned short)in[1] <= 5 ? in[1] : 0;
            c[4] = 2;
        }
        break;
    case 106: /* vst_effects */
        if (out && in && c[3] == 1) {
            out[0] = w->text_effects = in[0] & (BOLD | LIGHT | UNDERLINE);
            c[4] = 1;
        }
        break;
    case 107: /* vst_point */
        if (out && p && in && c[3] == 1) select_font(w, in[0], 1, pb);
        break;
    case 116: /* vqt_extent */
        if (p && c[3] >= 0 && (w->char_map != MAP_UTF16 || in || !c[3])) {
            width = advance(w, glyph_count(w, in, c[3]) * (unsigned int)font->max_cell_width);
            if (width > INT16_MAX) break;
            height = top(w, font->top) + size(w, font->bottom) + 1;
            vdi_text_extent(w->text_angle, width, height, p);
            c[2] = 4;
        }
        break;
    case 117: /* vqt_width */
        if (out && p && in && c[3] == 1) {
            short position = 0;
            unsigned int ch = next_glyph(w, in, 1, &position);
            out[0] = -1;
            for (i = 0; i < 6; i++) p[i] = 0;
            if (ch >= font->first_ade && ch <= font->last_ade) {
                out[0] = in[0];
                p[0] = size(w, font->max_cell_width);
            }
            c[4] = 1; c[2] = 3;
        }
        break;
    case 236: /* vst_charmap and vst_map_mode */
        if (in && c[3] >= 1) {
            if (in[0] >= MAP_BICS && in[0] <= MAP_UTF16) w->char_map = in[0];
            if (out && c[3] >= 2 && in[1] == 1) {
                out[0] = w->char_map;
                c[4] = 1;
            }
        }
        break;
    case 130: /* vqt_name */
        if (out && in && c[3] == 1 && c[5] == 0) {
            out[0] = fnt_st_6x6.font_id;
            for (i = 0; i < FONT_NAME_LEN; i++) out[i+1] = fnt_st_6x6.name[i];
            c[4] = FONT_NAME_LEN + 1;
        }
        break;
    case 131: /* vqt_fontinfo */
        if (out && p) {
            out[0] = font->first_ade; out[1] = font->last_ade;
            p[0] = size(w, font->max_cell_width); p[1] = size(w, font->bottom);
            p[2] = w->text_effects & BOLD ? size(w, font->thicken) : 0;
            p[3] = size(w, font->descent); p[4] = 0; p[5] = top(w, font->half);
            p[6] = 0; p[7] = top(w, font->ascent); p[8] = 0; p[9] = top(w, font->top);
            c[4] = 2; c[2] = 5;
        }
        break;
    }
}
