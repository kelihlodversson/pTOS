/* Private packed raster target shared by the screen and compatibility drivers. */
#ifndef PTOS_VDI_RASTER_H
#define PTOS_VDI_RASTER_H
#include "libvdi_surface.h"

struct vdi_surface {
    unsigned char *pixels;
    unsigned long stride, bytes;
    uint32_t format;
    int16_t width, height, x, y;
};
struct vdi_palette {
    uint32_t pixels[256];
    short requested[256][3];
};

#define VDI_TEXT_BOLD       1
#define VDI_TEXT_LIGHT      2
#define VDI_TEXT_SKEW       4
#define VDI_TEXT_UNDERLINE  8
#define VDI_TEXT_OUTLINE   16
#define VDI_TEXT_STYLES    (VDI_TEXT_BOLD|VDI_TEXT_LIGHT|VDI_TEXT_SKEW|VDI_TEXT_UNDERLINE|VDI_TEXT_OUTLINE)

struct font_head;

struct screen {
    VDI_SURFACE target;
    VDI_SURFACE *surface;
    VDI_RENDER_CONTEXT *context;
    short limit[4];
    struct vdi_palette *palette;
    const struct font_head *font;
    int32_t font_em, font_width, track_offset;
    short font_top, font_skew, font_mirror;
    short *font_error;
    uint16_t font_increment;
    short font_up, text_horizontal, text_vertical, text_angle, text_effects, char_map;
    short width, height, line_pen, fill_pen, text_pen, clip[4], mode;
    short fill_style, fill_index, fill_perimeter, line_style;
    short line_width, line_start, line_end;
    short mark_pen, mark_style, mark_height, mark_scale;
    short loaded_fonts;
    unsigned char input_mode[4];
    uint16_t fill_pattern[16], line_pattern;
    unsigned char owned, locked, pair_kerning, locator_started;
};
int vdi_target_map(VDI_SURFACE *target, int fd, int16_t x, int16_t y,
                   unsigned long max_stride);
void vdi_target_unmap(const VDI_SURFACE *target);
void vdi_surface_retain(VDI_SURFACE *surface);
void vdi_context_retain(VDI_RENDER_CONTEXT *context);
VDI_SURFACE *vdi_context_snapshot(VDI_RENDER_CONTEXT *context, VDI_SURFACE *view, int16_t clip[4]);
void *vdi_screen_open(void *parent, VDIPB *pb, VDI_SURFACE *surface,
                      const int16_t clip[4], VDI_RENDER_CONTEXT *context);
int vdi_screen_draw(void *state, VDIPB *pb, const VDI_SURFACE *target,
                    const int16_t clip[4]);
int vdi_screen_call(void *state, VDIPB *pb);
int vdi_workstation_input(struct screen *w, VDIPB *pb);
int vdi_console_escape(VDIPB *pb);
int vdi_cuis_pointer(unsigned long operation, uintptr_t form);
#if defined(__m68k__)
int vdi_linea_glyph(struct screen *w, void *table, short pen);
#endif
short vdi_font_pixel_width(const struct screen *w);
int vdi_raster_blit(const struct screen *w, VDIPB *pb);
void vdi_palette_init(struct vdi_palette *palette);
void vdi_palette_set(struct vdi_palette *palette, unsigned int pen, const short rgb[3]);
void vdi_palette_get(const struct vdi_palette *palette, unsigned int pen,
                     int actual, short rgb[3]);
uint32_t vdi_raster_pen(const struct screen *w, unsigned int pen);
short vdi_raster_pixel(const struct screen *w, int x, int y);
void vdi_select_face(struct screen *w, short id);
int vdi_font_metadata(struct screen *w, VDIPB *pb);
void vdi_bitmap_font_init(struct screen *w);
void vdi_bitmap_font_close(struct screen *w);
const struct font_head *vdi_default_font(int height);
void vdi_bitmap_font_sizes(short points[4]);
int vdi_bitmap_font_attributes(struct screen *w, VDIPB *pb);
void vdi_bitmap_text(struct screen *w, int x, int y, const short *chars, short count);
void vdi_bitmap_positioned(struct screen *w, const short *points, short moves,
                            const short *chars, short count);
void vdi_bitmap_justified(struct screen *w, const short points[4],
                          const short *input, short count);
void vdi_raster_clip(struct screen *w);
void vdi_raster_plot(struct screen *w, int x, int y, uint32_t rgb, int bit);
uint32_t vdi_raster_read(const struct screen *w, int x, int y);
int vdi_raster_contour(struct screen *w, int x, int y, short pen,
                       const uint16_t *pattern, uint16_t mask, short (*abort_fill)(void));
uint16_t vdi_raster_line(struct screen *w, const short *p, int last,
                         uint16_t pattern, short pen);
void vdi_raster_polygon(struct screen *w, const short *p, int count,
                        const uint16_t *pattern, uint16_t mask);
void vdi_raster_polygon_row(struct screen *w, const short *p, int count, int y,
                            const uint16_t *pattern, uint16_t mask);
void vdi_raster_rect(struct screen *w, const short *p, short pen,
                     const uint16_t *pattern, uint16_t mask);
void vdi_raster_bar(struct screen *w, const short *p, const uint16_t *pattern, uint16_t mask);
#endif
