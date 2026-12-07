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
        ch = cp;
        if (cp < 0x20 || cp >= 0x7f) {
            const Fonthead *page;
            if (cp < 0) cp = 0xfffd;
            page = vdi_sfont_page(w->font, cp >> 8);
            if (page) {
                *font = page;
                ch = cp & 255;
            } else {
                ch = '?';
            }
        }
    } else {
        ch = next_glyph(w, chars, count, position);
    }
    if (ch < (*font)->first_ade || ch > (*font)->last_ade) ch = '?';
    ch -= (*font)->first_ade;
    *index = ch;
    return (*font)->off_table[ch + 1] - (*font)->off_table[ch];
}

static int outline(const struct screen *w) { return !!(w->text_effects & VDI_TEXT_OUTLINE); }
static int bold(const struct screen *w, const Fonthead *font)
{
    return (w->text_effects & VDI_TEXT_BOLD) ? size(w,font->thicken) : 0;
}
static int glyph_extra(const struct screen *w, const Fonthead *font)
{
    return 2 * outline(w) + ((font->flags & (F_MONOSPACE | F_SFONT_FIXED)) ? 0 : bold(w,font));
}
static int skew_width(const struct screen *w, const Fonthead *font)
{
    return (w->text_effects & VDI_TEXT_SKEW) ? size(w,font->left_offset + font->right_offset) : 0;
}
static int text_height(const struct screen *w)
{
    return top(w,w->font->top) + size(w,w->font->bottom) + 1 + 2 * outline(w);
}

static short kerning_pairs(const struct screen *w)
{
    short index = w->font->flags & F_SFONT ? vdi_sfont_find(w->font->font_id) : -1;
    return index >= 0 ? vdi_sfonts[index].kern_pairs & 0x7fff : 0;
}

static LONG font_codepoint(const struct screen *w, const short *chars, short count, short *position)
{
    if (w->char_map == MAP_ATARI) {
        unsigned short ch = chars[(*position)++];
        return ch < 256 ? vdi_atari_to_unicode(ch) : -1;
    }
    return vdi_unicode_next(w->char_map,chars,count,position);
}

/* Measure and render with the same cumulative fractional spacing. Batch
 * lookups on FreeType's stack and carry the last character between batches. */
#define KERN_BATCH 32
struct text_kerning {
    int64_t total;
    LONG previous, pair[KERN_BATCH];
    short used, count;
    BOOL tracking, pairs, started;
};

static struct text_kerning text_kerning(const struct screen *w)
{
    struct text_kerning k = {0};
    k.previous = -1;
    k.tracking = (w->font->flags & F_SFONT) && w->track_offset;
    k.pairs = w->pair_kerning && kerning_pairs(w);
    return k;
}

static int kerning_offset(struct text_kerning *k, const struct screen *w,
                          const short *chars, short count, short position)
{
    LONG before = 0;
    if (k->pairs) {
        if (k->used == k->count) {
            LONG cps[KERN_BATCH];
            k->count = k->used = 0;
            while (position < count && k->count < KERN_BATCH) {
                LONG cp = font_codepoint(w,chars,count,&position);
                cps[k->count++] = cp < 0 && w->char_map != MAP_ATARI ? 0xfffd : cp;
            }
            if (!vdi_sfont_kerning(w->font,k->previous,cps,k->count,k->pair))
                __builtin_memset(k->pair,0,k->count*sizeof(*k->pair));
            k->previous = cps[k->count - 1];
        }
        before = k->pair[k->used++];
    }
    if (k->started) k->total += (int64_t)before * 1024 + (k->tracking ? w->track_offset : 0);
    k->started = TRUE;
    return (k->total + (k->total >= 0 ? 32768 : -32767)) / 65536;
}

static int measure_text(const struct screen *w, const short *chars, short count,
                        int *left, int *right)
{
    const Fonthead *font;
    unsigned int first, width = 0;
    short position = 0;
    int extra = 0, kern = 0, low = 0, high = 0;
    int skew = count ? skew_width(w,w->font) : 0;
    if (!(w->font->flags & F_SFONT)) {
        int cells = glyph_count(w, chars, count);
        width = cells * w->font->max_cell_width;
        extra = cells * glyph_extra(w,w->font);
    } else {
        struct text_kerning k = text_kerning(w);
        while (position < count) {
            int start, end;
            if (k.pairs || k.tracking) kern = kerning_offset(&k,w,chars,count,position);
            start = (int)advance(w,width) + extra + kern;
            width += glyph(w, chars, count, &position, &font, &first);
            extra += glyph_extra(w,font);
            end = (int)advance(w,width) + extra + kern + skew;
            if (start < low) low = start;
            if (end > high) high = end;
        }
    }
    if (left) *left = low;
    if (right) *right = w->font->flags & F_SFONT ? high : advance(w,width) + extra + skew;
    return advance(w, width) + extra + kern + skew;
}

static int text_width(const struct screen *w, const short *chars, short count)
{
    return measure_text(w,chars,count,NULL,NULL);
}

/* Invert the font DDA for a destination pixel inside a scaled glyph.
 * The estimate differs by at most one source pixel after DDA rounding. */
static int glyph_source(const struct screen *w, int pixel)
{
    unsigned int rate, source;
    if (!w->font_increment && w->font_up) return pixel;
    if (w->font_increment == 0xffff) return pixel / 2;
    rate = w->font_increment + (w->font_up ? 65536U : 0U);
    if (!rate) return 0;
    source = ((uint64_t)pixel * 65536U + 32768U) / rate;
    while (source && advance(w,source) > pixel) --source;
    while (advance(w,source + 1) <= pixel) ++source;
    return source;
}

/* The classic skew mask shifts a row after each set bit, bottom to top. */
static int glyph_skew(const struct screen *w, const Fonthead *font, int row)
{
    unsigned int rows, shifted;
    UWORD pattern;
    if (!(w->text_effects & VDI_TEXT_SKEW)) return 0;
    rows = font->form_height - row - 1;
    pattern = (font->skew << 1) | (font->skew >> 15);
    shifted = (rows / 16) * __builtin_popcount(pattern);
    if (rows & 15) shifted += __builtin_popcount(pattern >> (16 - (rows & 15)));
    return advance(w,shifted);
}

struct styled_glyph {
    const Fonthead *font;
    int index, source_start, source_width, origin;
    int width, height, ink_width, bold;
};

static BOOL styled_ink(const struct screen *w, const struct styled_glyph *glyph, int x, int y)
{
    const unsigned char *data;
    int column, left, right, row;
    if (y < 0 || y >= glyph->height) return FALSE;
    row = glyph_source(w,y);
    x -= glyph_skew(w,glyph->font,row);
    if (x < 0 || x >= glyph->ink_width) return FALSE;
    left = x < glyph->bold ? 0 : x - glyph->bold;
    right = x < glyph->width ? x : glyph->width - 1;
    column = glyph_source(w,glyph->origin + left) - glyph->source_start;
    right = glyph_source(w,glyph->origin + right) - glyph->source_start;
    if (column < 0) column = 0;
    if (right >= glyph->source_width) right = glyph->source_width - 1;
    data = glyph->font->dat_table + row * glyph->font->form_width;
    for (; column <= right; ++column) {
        unsigned int bit = glyph->font->off_table[glyph->index] + column;
        if (data[bit / 8] & (0x80 >> (bit & 7))) return TRUE;
    }
    return FALSE;
}

/* The one-pixel legacy outline is the eight-neighbour dilation with
 * the original ink cut out. Draw each output pixel once, including XOR. */
static BOOL styled_outline(const struct screen *w, const struct styled_glyph *glyph, int x, int y)
{
    int row, col;
    if (styled_ink(w,glyph,x,y)) return FALSE;
    for (row = y - 1; row <= y + 1; ++row)
        for (col = x - 1; col <= x + 1; ++col)
            if (styled_ink(w,glyph,col,row)) return TRUE;
    return FALSE;
}

static int glyph_visible(const struct screen *w, const Fonthead *font, int col, int row)
{
    /* The original packed scalable renderer only used the light mask on underlines. */
    return (font->flags & F_SFONT) || !(w->text_effects & VDI_TEXT_LIGHT) ||
           (font->lighten & (0x8000U >> ((col + row) & 15)));
}

static void paint_style(struct screen *w, const Fonthead *font, unsigned int index,
                        int start, int end, int offset, int x, int y, int dx, int dy,
                        const int clip[4], uint32_t colour)
{
    const int border = outline(w), thickness = bold(w,font);
    const int cell_width = advance(w,end) - advance(w,start);
    const struct styled_glyph glyph = {font,index,start,end - start,(int)advance(w,start),
        cell_width,advance(w,font->form_height),
        cell_width + glyph_extra(w,font) - 2 * border,thickness};
    const int origin = glyph.origin + offset;
    int row, col;
    int first = -border, last = glyph.height + border - 1;

    if (!cell_width || !glyph.height) return;
    if (first < clip[1]) first = clip[1];
    if (last > clip[3]) last = clip[3];
    for (row = first; row <= last; ++row) {
        int upper = row - border, lower = row + border;
        int left, right;
        if (upper < 0) upper = 0;
        if (lower >= glyph.height) lower = glyph.height - 1;
        left = origin + glyph_skew(w,font,glyph_source(w,lower)) - border;
        right = origin + glyph_skew(w,font,glyph_source(w,upper)) + glyph.ink_width + border - 1;
        if (left < clip[0]) left = clip[0];
        if (right > clip[2]) right = clip[2];
        for (col = left; col <= right; ++col) {
            int u = col - origin;
            int ink = border ? styled_outline(w,&glyph,u,row) : styled_ink(w,&glyph,u,row);
            vdi_raster_plot(w,x + dx * col - dy * row,y + dy * col + dx * row,colour,
                            ink && glyph_visible(w,font,col,row));
        }
    }
}

static void text_direction(const struct screen *w, int *dx, int *dy)
{
    static const signed char horizontal[] = {1, 0, -1, 0};
    static const signed char vertical[] = {0, -1, 0, 1};
    unsigned int turn = (w->text_angle / 900) & 3;
    *dx = horizontal[turn];
    *dy = vertical[turn];
}

static void text_clip(const struct screen *w, int x, int y, int dx, int dy, int clip[4])
{
    clip[0] = dx * (w->clip[dx < 0 ? 2 : 0] - x) + dy * (w->clip[dy < 0 ? 3 : 1] - y);
    clip[2] = dx * (w->clip[dx < 0 ? 0 : 2] - x) + dy * (w->clip[dy < 0 ? 1 : 3] - y);
    clip[1] = -dy * (w->clip[dy > 0 ? 2 : 0] - x) + dx * (w->clip[dx < 0 ? 3 : 1] - y);
    clip[3] = -dy * (w->clip[dy > 0 ? 0 : 2] - x) + dx * (w->clip[dx < 0 ? 1 : 3] - y);
}

#if defined(__m68k__)
#include <mint/linea.h>

int vdi_linea_glyph(struct screen *w, void *table, short pen)
{
    __LINEA *v = table;
    Fonthead form = {0};
    unsigned short start = v->_SOURCEX;
    int clip[4], dx, dy, movement;
    if (!v->_FBASE || v->_FWIDTH <= 0 || v->_SOURCEY < 0 || v->_SOURCEX < 0 ||
        v->_DELX <= 0 || v->_DELY <= 0 || start + v->_DELX > v->_FWIDTH * 8)
        return EINVAL;
    if (w->mode < 1 || w->mode > 4) return EINVFN;
    form.flags = v->_MONO ? F_MONOSPACE : 0;
    form.off_table = &start;
    form.dat_table = (const unsigned char *)v->_FBASE + (unsigned long)v->_SOURCEY * v->_FWIDTH;
    form.form_width = v->_FWIDTH;
    form.form_height = v->_DELY;
    form.thicken = v->_WEIGHT > 0 ? v->_WEIGHT : 0;
    form.lighten = v->_LITEMASK;
    form.skew = v->_SKEWMASK;
    w->text_effects = v->_STYLE & (VDI_TEXT_STYLES & ~VDI_TEXT_UNDERLINE);
    w->text_angle = vdi_text_angle(v->_CHUP);
    w->font_increment = v->_SCALE ? v->_DDAINC : 0;
    w->font_up = !v->_SCALE || v->_SCALDIR;
    if (!w->font_up && !w->font_increment) return E_OK;
    text_direction(w,&dx,&dy);
    text_clip(w,v->_DESTX,v->_DESTY,dx,dy,clip);
    paint_style(w,&form,0,0,v->_DELX,0,v->_DESTX,v->_DESTY,dx,dy,clip,vdi_raster_pen(w,pen));
    movement = advance(w,v->_DELX) + glyph_extra(w,&form);
    v->_DESTX += dx * movement;
    v->_DESTY += dy * movement;
    return E_OK;
}
#endif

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
                if (glyph_visible(w,font,ox,row))
                    vdi_raster_plot(w, x + dx * ox - dy * row, y + dy * ox + dx * row, colour, 1);
            }
        }
    }
}

static int text_alignment(const struct screen *w, int width)
{
    int align = text_left(w, width) - (w->text_horizontal ? outline(w) * w->text_horizontal : 0);
    const Fonthead *font = w->font;
    if (w->text_effects & VDI_TEXT_SKEW) {
        int left = size(w,font->left_offset), right = size(w,font->right_offset);
        switch (w->text_vertical) {
        case 1: align += font->top ? font->half * right / font->top : 0; break;
        case 2: align += font->top ? font->ascent * right / font->top : 0; break;
        case 3: break;
        case 4: align += font->bottom ? font->descent * left / font->bottom : 0; break;
        case 5: align += left + right; break;
        default: align += left; break;
        }
    }
    return align;
}

static void paint_underline(struct screen *w, int x, int y, int dx, int dy,
                            int last, const int clip[4], uint32_t colour)
{
    const Fonthead *font = w->font;
    int rows = font->ul_size, col, row;
    int first_row = top(w,font->top) + rows - outline(w);
    int first = clip[0] > 0 ? clip[0] : 0;
    uint16_t pattern = w->text_effects & VDI_TEXT_LIGHT ? font->lighten : 0xffff;

    if (font->bottom > rows) ++first_row;
    else if (w->font_increment == 0xffff) --first_row;
    if (last > clip[2]) last = clip[2];
    for (row = first_row; row < first_row + rows; ++row) {
        if (row >= clip[1] && row <= clip[3])
            for (col = first; col <= last; ++col)
                vdi_raster_plot(w, x + dx * col - dy * row, y + dy * col + dx * row,
                                colour, pattern & (0x8000U >> (col & 15)));
        pattern = (pattern >> 1) | (pattern << 15);
    }
}

static void bitmap_text(struct screen *w, int x, int y, const short *chars,
                        short count, int width, struct justify *justify)
{
    const Fonthead *font = w->font;
    int dx, dy;
    uint32_t colour = vdi_raster_pen(w, w->text_pen);
    int row, col, offset = 0, cell_x = 0;
    int last = 0;
    int align, ascent, clip[4];
    short position = 0;
    struct justify saved;
    struct text_kerning kerning = text_kerning(w);
    int pass;
    int mode = w->mode;
    BOOL kerned = kerning.pairs || kerning.tracking;
    BOOL can_overlap = kerning.pairs || (kerning.tracking && w->track_offset < 0);
    BOOL repaint = can_overlap && mode == 1;
    BOOL styled = (w->text_effects & (VDI_TEXT_BOLD | VDI_TEXT_SKEW | VDI_TEXT_OUTLINE)) != 0;
    int overhang = (font->flags & F_SFONT) && mode != 4 &&
                   !(w->text_effects & (VDI_TEXT_SKEW | VDI_TEXT_OUTLINE)) &&
                   (mode != 3 || !(w->text_effects & VDI_TEXT_BOLD));

    if (count < 1) return;
    text_direction(w,&dx,&dy);
    if (justify) saved = *justify;
    align = text_alignment(w,width);
    ascent = text_top(w);
    x -= dx * align - dy * ascent;
    y -= dy * align + dx * ascent;
    /* Transform the clip once into the glyph space of the whole run. */
    text_clip(w,x,y,dx,dy,clip);

    for (pass = 0; pass <= repaint + overhang; pass++) {
        struct text_kerning k = kerning;
        position = 0;
        cell_x = offset = 0;
        if (justify) *justify = saved;
        if (pass && mode == 1) w->mode = 2;
        while (position < count) {
            short next = position;
            int kern = kerned ? kerning_offset(&k,w,chars,count,position) : 0;
            unsigned int index, cell = glyph(w, chars, count, &position, &font, &index);
            unsigned int first = font->off_table[index];
            int start_x = cell_x;
            int glyph_offset = offset + kern;
            cell_x += cell;
            offset += glyph_extra(w,font);
            if (justify) {
                offset += vdi_text_justify_step(&justify->character);
                if (next_glyph(w, chars, count, &next) == ' ')
                    offset += vdi_text_justify_step(&justify->word);
            }
            last = (int)advance(w,cell_x) + offset + kern;
            if (pass > repaint) {
                paint_overhang(w, font, index, start_x + glyph_offset, cell, x, y, dx, dy, colour);
                continue;
            }
            if (styled) {
                paint_style(w,font,index,start_x,cell_x,glyph_offset,x,y,dx,dy,clip,colour);
                continue;
            }
            if (advance(w, start_x) + glyph_offset > clip[2]) {
                /* Negative adjustments can move the next glyph back into view. */
                if (justify || can_overlap) continue;
                break;
            }
            if (advance(w, cell_x) + glyph_offset <= clip[0]) continue;
            for (row = 0; row < font->form_height; row++) {
                const unsigned char *data = font->dat_table + row * font->form_width;
                int first_y = advance(w, row);
                int last_y = advance(w, row + 1);
                if (last_y <= clip[1]) continue;
                if (first_y > clip[3]) break;
                for (col = 0; (unsigned int)col < cell; col++) {
                    unsigned int bit = first + col;
                    int set = (data[bit / 8] >> (7 - (bit & 7))) & 1;
                    int ink = set;
                    int ox, oy;
                    int first_x = advance(w, start_x + col) + glyph_offset;
                    int last_x = advance(w, start_x + col + 1) + glyph_offset;
                    for (oy = first_y; oy < last_y; oy++) {
                        for (ox = first_x; ox < last_x; ox++) {
                            vdi_raster_plot(w, x + dx * ox - dy * oy,
                                            y + dy * ox + dx * oy, colour,
                                            ink && glyph_visible(w,font,ox,oy));
                        }
                    }
                }
            }
        }
    }
    w->mode = mode;
    if (w->text_effects & VDI_TEXT_UNDERLINE)
        paint_underline(w,x,y,dx,dy,last,clip,colour);
}

void vdi_bitmap_text(struct screen *w, int x, int y, const short *chars, short count)
{
    if (count < 1) return;
    vdi_fonts_lock();
    bitmap_text(w, x, y, chars, count, text_width(w, chars, count), 0);
    vdi_sfont_trim();
    vdi_fonts_unlock();
}

/* fVDI offset words give a move from the previous character's origin.
 * A UTF-16 low surrogate belongs to its preceding character's move. */
void vdi_bitmap_positioned(struct screen *w, const short *points, short moves,
                            const short *chars, short count)
{
    struct screen drawing = *w;
    short position, next;
    int x, y, dx, dy, width = 0, pass;
    if (count > moves) count = moves;
    if (count < 1) return;
    drawing.text_horizontal = 0;
    drawing.text_effects &= ~VDI_TEXT_UNDERLINE;
    text_direction(w,&dx,&dy);
    vdi_fonts_lock();
    for (position = 0; position < count; position = next) {
        next = position;
        next_glyph(w,chars,count,&next);
        if (position) width += dx * points[2 + 2 * position] + dy * points[3 + 2 * position];
        if (next == count) width += text_width(w,chars + position,next - position);
    }
    width = text_left(w,width);

    /* Replace paints a glyph's background. Redraw the foreground in a
     * transparent pass when positioning can overlap preceding glyphs. */
    for (pass = 0; pass <= (w->mode == 1); ++pass) {
        x = points[0] - dx * width;
        y = points[1] - dy * width;
        if (pass) drawing.mode = 2;
        for (position = 0; position < count; position = next) {
            next = position;
            next_glyph(w,chars,count,&next);
            x += points[2 + 2 * position];
            y += points[3 + 2 * position];
            bitmap_text(&drawing,x,y,chars + position,next - position,0,NULL);
        }
    }
    if (w->text_effects & VDI_TEXT_UNDERLINE) {
        int ascent = text_top(w), align = text_alignment(&drawing,0);
        uint32_t colour = vdi_raster_pen(w,w->text_pen);
        x = points[0] - dx * (width + align) + dy * ascent;
        y = points[1] - dy * (width + align) - dx * ascent;
        for (position = 0; position < count; position = next) {
            int clip[4], last;
            next = position;
            next_glyph(w,chars,count,&next);
            x += points[2 + 2 * position];
            y += points[3 + 2 * position];
            last = text_width(w,chars + position,next - position) - skew_width(w,w->font);
            if (next < count && points[2 + 2 * next] == dx * last &&
                points[3 + 2 * next] == dy * last) --last;
            text_clip(w,x,y,dx,dy,clip);
            paint_underline(w,x,y,dx,dy,last,clip,colour);
        }
    }
    vdi_sfont_trim();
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
    vdi_sfont_trim();
    vdi_fonts_unlock();
}

static BOOL select_scalable(struct screen *w, short index, LONG em, short top_height,
                            LONG width, short skew, short mirror)
{
    const Fonthead *font = vdi_sfont_size(index, em, top_height, width, skew, mirror);
    if (!font) {
        if (w->font_error) *w->font_error = SPEEDO_CACHE_FULL;
        return FALSE;
    }
    vdi_sfont_retain(font);
    vdi_sfont_release(w->font);
    w->font = font;
    w->font_em = em;
    w->font_top = top_height;
    w->font_width = width;
    w->font_skew = skew;
    w->font_mirror = mirror;
    w->font_increment = 0;
    w->font_up = 1;
    vdi_sfont_trim();
    return TRUE;
}

static void select_font(struct screen *w, short requested, int point, VDIPB *pb)
{
    const Fonthead *chosen = fonts[0];
    int i, best = 0, scale = 1;
    if (w->font->flags & F_SFONT) {
        short index = vdi_sfont_find(w->font->font_id);
        LONG em = point ? vdi_sfont_size_for_points(requested * 65536L, 372) :
                          vdi_sfont_size_for_top(index, requested);
        select_scalable(w,index,em,point ? 0 : requested,0,w->font_skew,0);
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

void vdi_select_face(struct screen *w, short id)
{
    short index = vdi_sfont_find(id);
    const Fonthead *font;
    if (index >= 0 && index < w->loaded_fonts) {
        LONG em;
        short height = 0;
        if (w->font->flags & F_SFONT) {
            if (w->font->font_id == id) return;
            height = w->font_top;
            em = height ? vdi_sfont_size_for_top(index,height) : w->font_em;
        } else {
            em = vdi_sfont_size_for_points(w->font->point * 65536L, 372);
        }
        select_scalable(w,index,em,height,w->font_width,w->font_skew,w->font_mirror);
        return;
    }
    if (!(w->font->flags & F_SFONT)) return;
    font = fonts[w->target.pixels || w->height >= 400 ? 2 : 1];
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


/* Speedo uses native longs for its 16.16 variants, in adjacent WORDs. */
static void font_fixed_size(struct screen *w, VDIPB *pb, BOOL set_width)
{
    const BOOL fixed = pb->control[3] >= 2;
    const short micron = set_width ? vdi_font_pixel_width(w) : 372;
    LONG points, magnitude;
    BOOL mirrored;
    if (fixed) __builtin_memcpy(&points,pb->intin,sizeof(points));
    else points = pb->intin[0] * 65536L;
    mirrored = points < 0;
    if (points < -(3000L << 16)) points = -(3000L << 16);
    if (points > (3000L << 16)) points = 3000L << 16;
    magnitude = mirrored ? -points : points;

    if (w->font->flags & F_SFONT) {
        short index = vdi_sfont_find(w->font->font_id);
        LONG requested = vdi_sfont_size_for_points(magnitude,micron);
        if (set_width)
            select_scalable(w,index,w->font_em,w->font_top,requested,w->font_skew,
                            (w->font_mirror & ~SF_MIRROR_Y) | (mirrored ? SF_MIRROR_Y : 0));
        else
            select_scalable(w,index,requested,0,0,w->font_skew,mirrored ? SF_MIRROR_X : 0);
        points = vdi_sfont_points_for_size(set_width ? vdi_sfont_em_width(w->font) :
                                          vdi_sfont_em(w->font),micron);
        if (w->font_mirror & (set_width ? SF_MIRROR_Y : SF_MIRROR_X)) points = -points;
    } else {
        if (!set_width) select_font(w,(magnitude + 0x8000) >> 16,TRUE,pb);
        points = w->font->point * 65536L;
    }
    metrics(w,pb->ptsout);
    pb->control[2] = 2;
    if (fixed) __builtin_memcpy(pb->intout,&points,sizeof(points));
    else pb->intout[0] = (points + 0x8000) >> 16;
    pb->control[4] = fixed ? 2 : 1;
}

static void font_advance_vector(const struct screen *w, short c, LONG motion[2])
{
    unsigned int cell, glyph_index;
    const Fonthead *font;
    short position = 0;
    int dx, dy;
    text_direction(w,&dx,&dy);

    if (w->char_map != MAP_ATARI &&
        font_codepoint(w,&c,1,&position) < 0) {
        motion[0] = motion[1] = 0;
        return;
    }
    position = 0;
    cell = glyph(w,&c,1,&position,&font,&glyph_index);
    cell = advance(w,cell);
    cell += glyph_extra(w,font);
    motion[0] = dx * (LONG)cell * 65536L;
    motion[1] = dy * (LONG)cell * 65536L;
}

static void kerning_vector(const struct screen *w, LONG amount, short *out)
{
    LONG motion[2];
    int dx, dy;
    text_direction(w,&dx,&dy);
    if (amount == INT32_MIN && (dx < 0 || dy < 0)) amount++;
    motion[0] = amount * dx;
    motion[1] = amount * dy;
    __builtin_memcpy(out,motion,sizeof(motion));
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
            vdi_select_face(w, in[0]);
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
            out[0] = w->text_effects = in[0] & VDI_TEXT_STYLES;
            c[4] = 1;
        }
        break;
    case 107: /* vst_point */
        if (out && p && in && c[3] == 1) select_font(w, in[0], 1, pb);
        break;
    case 116: /* vqt_extent */
    case 240: /* vqt_f_extent or vqt_real_extent */
        if (p && c[3] >= 0 && (in || !c[3])) {
            int ink_left, ink_right;
            width = measure_text(w,in,c[3],&ink_left,&ink_right);
            if (c[0] == 240 && c[5] != 4200 && c[3]) width -= skew_width(w,font);
            if (width < INT16_MIN || width > INT16_MAX) break;
            height = text_height(w);
            if (c[0] == 240 && c[5] == 4200) {
                int dx, dy, left, top_row, x, y;
                int corners_x[4], corners_y[4];
                if (!pb->ptsin || c[1] != 1) return EINVAL;
                text_direction(w,&dx,&dy);
                x = pb->ptsin[0]; y = pb->ptsin[1];
                left = -text_alignment(w,width) - outline(w);
                top_row = -text_top(w) - outline(w);
                corners_x[0] = corners_x[3] = left + ink_left;
                corners_x[1] = corners_x[2] = left + ink_right;
                corners_y[0] = corners_y[1] = top_row + height - 1;
                corners_y[2] = corners_y[3] = top_row;
                for (i = 0; i < 4; ++i) {
                    int px = x + dx * corners_x[i] - dy * corners_y[i];
                    int py = y + dy * corners_x[i] + dx * corners_y[i];
                    if (px < INT16_MIN || px > INT16_MAX || py < INT16_MIN || py > INT16_MAX)
                        return ERANGE;
                }
                for (i = 0; i < 4; ++i) {
                    p[i * 2] = x + dx * corners_x[i] - dy * corners_y[i];
                    p[i * 2 + 1] = y + dy * corners_x[i] + dx * corners_y[i];
                }
            } else vdi_text_extent(w->text_angle, width, height, p);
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
                LONG cp;
                position = 0;
                cp = font_codepoint(w,in,1,&position);
                if (w->char_map == MAP_ATARI ||
                    (cp >= 0 && vdi_sfont_char_glyph(vdi_sfont_find(font->font_id),cp))) {
                    position = 0;
                    p[0] = glyph(w,in,1,&position,&font,&ch);
                    out[0] = in[0];
                }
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
            /* Keep the selected form until vst_font or workstation close. */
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
    case 131: /* vqt_fontinfo */
        if (out && p) {
            out[0] = font->first_ade; out[1] = font->last_ade;
            p[0] = size(w, font->max_cell_width); p[1] = size(w, font->bottom);
            p[2] = w->text_effects & VDI_TEXT_BOLD ? size(w, font->thicken) : 0;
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
    case 231: /* vst_width */
        if (p && pb->ptsin && c[1] == 1) {
            if ((font->flags & F_SFONT) && pb->ptsin[0] > 0)
                select_scalable(w,vdi_sfont_find(font->font_id),w->font_em,w->font_top,
                                pb->ptsin[0] * 64L,w->font_skew,w->font_mirror);
            metrics(w,p); c[2] = 2;
        }
        break;
    case 237: /* vst_kern and vst_track_offset */
        if (out && in && c[3] >= 2) {
            w->track_offset = 0;
            if (in[0] == 255 && c[3] >= 4)
                __builtin_memcpy(&w->track_offset,in+2,sizeof(w->track_offset));
            w->pair_kerning = in[1] != 0;
            out[0] = 0; out[1] = kerning_pairs(w); c[4] = 2;
        }
        break;
    case 234: /* vqt_trackkern */
        if (out) {
            kerning_vector(w,w->track_offset,out); c[4] = 4;
        }
        break;
    case 235: /* vqt_pairkern */
        if (out && in && c[3] == 2) {
            LONG cps[2], kern[2] = {0, 0};
            for (i = 0; i < 2; ++i) {
                short position = 0;
                cps[i] = font_codepoint(w,in+i,1,&position);
            }
            if (kerning_pairs(w) && !vdi_sfont_kerning(font,-1,cps,2,kern)) kern[1] = 0;
            kerning_vector(w,kern[1] * 1024,out); c[4] = 4;
        }
        break;
    case 239: /* v_getbitmap_info reports advance; glyphs are held in shared forms. */
    case 247: /* vqt_advance and vqt_advance32 */
        if (in && c[3] == 1 && (c[0] == 239 ? !!out : !!p)) {
            LONG motion[2];
            font_advance_vector(w,in[0],motion);
            if (c[0] == 239) {
                for (i = 0; i < 12; i++) out[i] = 0;
                __builtin_memcpy(out + 2,motion,sizeof(motion));
                c[4] = 12;
            } else {
                p[0] = motion[0] / 65536L; p[1] = motion[1] / 65536L;
                p[2] = p[3] = 0;
                __builtin_memcpy(p + 4,motion,sizeof(motion));
                c[2] = 4;
            }
        }
        break;
    case 245: /* vst_error */
        if (in && c[3] == 3) {
            __builtin_memcpy(&w->font_error,in + 1,sizeof(w->font_error));
            if (w->font_error) *w->font_error = 0;
        }
        break;
    case 246: /* vst_arbpt */
    case 252: /* vst_setsize */
        if (out && p && in && (c[3] == 1 || c[3] == 2))
            font_fixed_size(w,pb,c[0] == 252);
        break;
    case 253: /* vst_skew */
        if (out && in && c[3] == 1) {
            short skew = in[0] > 800 ? 800 : in[0] < -800 ? -800 : in[0];
            if (font->flags & F_SFONT)
                select_scalable(w,vdi_sfont_find(font->font_id),w->font_em,w->font_top,
                                w->font_width,skew,w->font_mirror);
            else w->font_skew = skew;
            out[0] = w->font_skew; c[4] = 1;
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
        if (out && in && c[3] == 1) {
            uint32_t bytes = in[0] == 2 ? vdi_ft_used() : vdi_sfont_cache_free();
            __builtin_memcpy(out,&bytes,sizeof(bytes));
            c[4] = 2;
        }
        break;
    default:
        return vdi_font_metadata(w,pb);
    }
    return E_OK;
}

int vdi_bitmap_font_attributes(struct screen *w, VDIPB *pb)
{
    int result;
    vdi_fonts_lock();
    result = font_attributes(w, pb);
    vdi_sfont_trim();
    vdi_fonts_unlock();
    return result;
}
