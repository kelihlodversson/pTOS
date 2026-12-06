/* System bitmap fonts on native userspace render targets.
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "raster.h"
#include "gemerror.h"
#include "vdi_font_scale.h"
#include "vdi_text_geometry.h"
#include "vdi_charmap.h"
#include "gdos.h"

extern const Fonthead fnt_st_6x6, fnt_st_8x8, fnt_st_8x16;
static Fonthead system8, system16;
static const Fonthead *fonts[] = { &fnt_st_6x6, &fnt_st_8x8, &fnt_st_8x16 };
static BOOL system_ready;

#define BOLD       1
#define LIGHT       2
#define UNDERLINE   8

void vdi_bitmap_font_init(struct screen *w)
{
    vdi_fonts_lock();
    if (!system_ready) {
        vdi_gdos_load();
        system8 = fnt_st_8x8;
        system16 = fnt_st_8x16;
        vdi_gdos_system_fonts(&system16, &system8);
        fonts[1] = &system8;
        fonts[2] = &system16;
        system_ready = TRUE;
    }
    w->font = fonts[w->target.pixels || w->height >= 400 ? 2 : 1];
    vdi_fonts_unlock();
    w->font_up = 1;
    w->char_map = MAP_ATARI;
}

void vdi_bitmap_font_close(struct screen *w)
{
    vdi_fonts_lock();
    vdi_sfont_release(w->font);
    vdi_fonts_unlock();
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

static unsigned int glyph(const struct screen *w, const short *chars, short count,
                          short *position, const Fonthead **font, unsigned int *index)
{
    int ch;
    *font = w->font;
    if ((w->font->flags & F_SFONT) && w->char_map != MAP_ATARI) {
        int32_t cp = vdi_unicode_next(w->char_map, chars, count, position);
        const Fonthead *page = cp >= 0 ? vdi_sfont_page(w->font, cp >> 8) : 0;
        if (page) {
            *font = page;
            ch = cp & 255;
        } else {
            ch = '?';
        }
    } else {
        ch = next_glyph(w, chars, count, position);
    }
    if (ch < (*font)->first_ade || ch > (*font)->last_ade) ch = '?';
    ch -= (*font)->first_ade;
    *index = ch;
    return (*font)->off_table[ch + 1] - (*font)->off_table[ch];
}

static int text_width(const struct screen *w, const short *chars, short count)
{
    const Fonthead *font;
    unsigned int first, width = 0;
    short position = 0;
    if (!(w->font->flags & F_SFONT))
        return advance(w, glyph_count(w, chars, count) * (int)w->font->max_cell_width);
    while (position < count)
        width += glyph(w, chars, count, &position, &font, &first);
    return advance(w, width);
}

struct justify {
    struct vdi_text_spacing word, character;
};

static void paint_overhang(struct screen *w, const Fonthead *font, unsigned int glyph,
                            int cell_x, int cell, int x, int y, int dx, int dy, uint32_t colour)
{
    const unsigned short *off;
    const unsigned char *form;
    unsigned short stride;
    int part, row, col;

    if (!vdi_sfont_overhang(font, &off, &form, &stride)) return;
    for (part = 0; part < 2; part++) {
        unsigned int index = glyph * 2 + part;
        int first = off[index], length = off[index + 1] - first;
        int start = cell_x + (part ? cell : -length);
        if (!length) continue;
        for (row = 0; row < font->form_height; row++) {
            const unsigned char *data = form + row * stride;
            for (col = 0; col < length; col++) {
                int bit = first + col, ox = start + col;
                if (!(data[bit / 8] & (0x80 >> (bit & 7)))) continue;
                if (!(w->text_effects & LIGHT) || (font->lighten & (0x8000U >> ((ox + row) & 15))))
                    vdi_raster_plot(w, x + dx * ox - dy * row, y + dy * ox + dx * row, colour, 1);
            }
        }
    }
}

static void bitmap_text(struct screen *w, int x, int y, const short *chars,
                        short count, int width, struct justify *justify)
{
    static const signed char horizontal[] = {1, 0, -1, 0};
    static const signed char vertical[] = {0, -1, 0, 1};
    const Fonthead *font = w->font;
    const unsigned int turn = (w->text_angle / 900) & 3;
    const int dx = horizontal[turn], dy = vertical[turn];
    uint32_t colour = vdi_raster_pen(w, w->text_pen);
    int row, col, offset = 0, cell_x = 0;
    int baseline = top(w, font->top);
    int align, ascent, left, right, upper, lower;
    short position = 0;
    struct justify saved;
    int pass;
    int mode = w->mode;
    int overhang = (font->flags & F_SFONT) && mode != 4 &&
                   (mode != 3 || !(w->text_effects & BOLD));

    if (count < 1) return;
    if (justify) saved = *justify;
    align = text_left(w, width);
    ascent = text_top(w);
    x -= dx * align - dy * ascent;
    y -= dy * align + dx * ascent;
    /* Transform the clip once into the glyph space of the whole run. */
    left = dx * (w->clip[dx < 0 ? 2 : 0] - x) + dy * (w->clip[dy < 0 ? 3 : 1] - y);
    right = dx * (w->clip[dx < 0 ? 0 : 2] - x) + dy * (w->clip[dy < 0 ? 1 : 3] - y);
    upper = -dy * (w->clip[dy > 0 ? 2 : 0] - x) + dx * (w->clip[dx < 0 ? 3 : 1] - y);
    lower = -dy * (w->clip[dy > 0 ? 0 : 2] - x) + dx * (w->clip[dx < 0 ? 1 : 3] - y);

    for (pass = 0; pass <= overhang; pass++) {
        position = 0;
        cell_x = offset = 0;
        if (justify) *justify = saved;
        if (pass && mode == 1) w->mode = 2;
        while (position < count) {
            short next = position;
            unsigned int index, cell = glyph(w, chars, count, &position, &font, &index);
            unsigned int first = font->off_table[index];
            int start_x = cell_x;
            int glyph_offset = offset;
            cell_x += cell;
            if (justify) {
                offset += vdi_text_justify_step(&justify->character);
                if (next_glyph(w, chars, count, &next) == ' ')
                    offset += vdi_text_justify_step(&justify->word);
            }
            if (pass) {
                paint_overhang(w, font, index, start_x + glyph_offset, cell, x, y, dx, dy, colour);
                continue;
            }
            if (advance(w, start_x) + glyph_offset > right) {
                /* Negative adjustments can move the next glyph back into view. */
                if (justify) continue;
                break;
            }
            if (advance(w, cell_x) + glyph_offset <= left) continue;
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
                    int first_x = advance(w, start_x + col) + glyph_offset;
                    int last_x = advance(w, start_x + col + 1) + glyph_offset;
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
    w->mode = mode;
}

void vdi_bitmap_text(struct screen *w, int x, int y, const short *chars, short count)
{
    if (count < 1) return;
    vdi_fonts_lock();
    bitmap_text(w, x, y, chars, count, text_width(w, chars, count), 0);
    vdi_fonts_unlock();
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
    vdi_fonts_lock();
    width = text_width(w, chars, count);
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
    vdi_fonts_unlock();
}

static void select_font(struct screen *w, short requested, int point, VDIPB *pb)
{
    const Fonthead *chosen = fonts[0];
    int i, best = 0, scale = 1;
    if (w->font->flags & F_SFONT) {
        short index = vdi_sfont_find(w->font->font_id);
        LONG em = point ? vdi_sfont_size_for_points(requested) : vdi_sfont_size_for_top(index, requested);
        chosen = vdi_sfont_size(index, em, point ? 0 : requested, 0, 0, 0);
        if (chosen) {
            vdi_sfont_retain(chosen);
            vdi_sfont_release(w->font);
            w->font = chosen;
        }
        metrics(w, pb->ptsout);
        pb->control[2] = 2;
        if (point) {
            pb->intout[0] = w->font->point;
            pb->control[4] = 1;
        }
        return;
    }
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

static void select_face(struct screen *w, short id)
{
    short index = vdi_sfont_find(id);
    const Fonthead *font;
    if (index >= 0 && index < w->loaded_fonts) {
        LONG em = vdi_sfont_size_for_points(w->font->point);
        font = vdi_sfont_size(index, em, 0, 0, 0, 0);
        if (!font) return;
    } else {
        if (!(w->font->flags & F_SFONT)) return;
        font = fonts[w->target.pixels || w->height >= 400 ? 2 : 1];
    }
    vdi_sfont_retain(font);
    vdi_sfont_release(w->font);
    w->font = font;
    w->font_increment = 0;
    w->font_up = 1;
}

#define CHARIDX_DIRECT      0       /* BICS */
#define CHARIDX_ASCII       1       /* the Atari character set */
#define CHARIDX_UNICODE     2

static WORD character_index(const struct screen *w, const short *input)
{
    UWORD c = input[0];
    WORD src = input[1], dst = input[2];
    const Fonthead *font = w->font;
    WORD index = (font->flags & F_SFONT) ? vdi_sfont_find(font->font_id) : -1;
    LONG cp = -1;
    UWORD result = 0xffff;

    /* the character, in Unicode */
    switch (src) {
    case CHARIDX_DIRECT:
        cp = vdi_bics_to_unicode(c);
        break;
    case CHARIDX_ASCII:
        if (c >= 32 && c < 256)
            cp = vdi_atari_to_unicode((UBYTE)c);
        break;
    case CHARIDX_UNICODE:
        if (c < 0xd800 || c >= 0xe000)  /* a surrogate is half a character */
            cp = c;
        break;
    }

    if (cp > 0)
    {
        switch (dst) {
        case CHARIDX_DIRECT:
            {
                WORD bics = vdi_unicode_to_bics(cp);

                /* only if the font has it, as SpeedoGDOS's direct index */
                if (bics >= 0 && (index >= 0 ? vdi_sfont_char_glyph(index, cp) != 0
                                             : cp >= font->first_ade && cp <= font->last_ade))
                    result = bics;
            }
            break;
        case CHARIDX_ASCII:
            {
                WORD atari = vdi_unicode_to_atari(cp);

                if (atari >= 32)
                    result = atari;
            }
            break;
        case CHARIDX_UNICODE:
            if (cp <= 0xffffL)
                result = (UWORD)cp;
            break;
        }
    }

    return result;
}


static int font_attributes(struct screen *w, VDIPB *pb)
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
            select_face(w, in[0]);
            out[0] = w->font->font_id;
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
    case 246: /* vst_arbpt */
        if (out && p && in && c[3] == 1) select_font(w, in[0], 1, pb);
        break;
    case 116: /* vqt_extent */
        if (p && c[3] >= 0 && (in || !c[3])) {
            width = text_width(w, in, c[3]);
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
            if (font->flags & F_SFONT) {
                position = 0;
                p[0] = glyph(w, in, 1, &position, &font, &ch);
                out[0] = in[0];
            } else if (ch >= font->first_ade && ch <= font->last_ade) {
                out[0] = in[0];
                p[0] = size(w, font->max_cell_width);
            }
            c[4] = 1; c[2] = 3;
        }
        break;
    case 119: /* vst_load_fonts */
        if (out && in && c[3] == 1) {
            out[0] = 0;
            if (!w->loaded_fonts) {
                vdi_gdos_load();
                out[0] = w->loaded_fonts = vdi_sfont_count;
            }
            c[4] = 1;
        }
        break;
    case 120: /* vst_unload_fonts */
        if (w->loaded_fonts) {
            w->loaded_fonts = 0;
            select_face(w, 1);
            vdi_sfont_unloaded();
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
        if (out && in && ((c[3] == 1 && c[5] == 0) || (c[3] >= 2 && c[5] == 1))) {
            const VDI_SFONT *face = in[0] > 1 && in[0] - 2 < w->loaded_fonts ? &vdi_sfonts[in[0] - 2] : 0;
            const char *name = face ? face->name : fnt_st_6x6.name;
            out[0] = face ? face->id : fnt_st_6x6.font_id;
            for (i = 0; i < FONT_NAME_LEN - 1 && name[i]; i++) out[i + 1] = (unsigned char)name[i];
            while (i < FONT_NAME_LEN) out[++i] = 0;
            c[4] = FONT_NAME_LEN + 1;
            if (face || w->loaded_fonts || c[5] == 1) out[c[4]++] = face != 0;
            if (c[5] == 1)
                out[c[4]++] = face ? ((face->flags & SFONT_MONOSPACE) << 8) | face->format : 0x101;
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
    case 190: /* vqt_char_index */
        if (out && in && c[3] == 3) {
            out[0] = character_index(w, in);
            c[4] = 1;
        }
        break;
    case 251: /* v_flushcache */
        if (out) {
            vdi_sfont_flush();
            out[0] = 0;
            c[4] = 1;
        }
        break;
    case 255: /* vqt_cachesize */
        if (out) {
            uint32_t available = vdi_sfont_cache_free();
            out[0] = available >> 16;
            out[1] = available;
            c[4] = 2;
        }
        break;
    default:
        return EINVFN;
    }
    return E_OK;
}

int vdi_bitmap_font_attributes(struct screen *w, VDIPB *pb)
{
    int result;
    vdi_fonts_lock();
    result = font_attributes(w, pb);
    vdi_fonts_unlock();
    return result;
}
